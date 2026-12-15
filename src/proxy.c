/*
 * D3D11 proxy (d3d11.dll) - resolution fix for Batman (Raw Thrills, v1.38).
 *
 * The game, its HUD code and the Iggy UI keep running at the 1360x768 they were
 * authored for. This proxy makes the swap chain and every screen-sized render
 * target physically larger, and scales viewports, scissor rects and copy
 * regions to match, so the picture is rendered at the real output
 * resolution while the layout stays untouched.
 *
 * Personal, non-commercial use.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <stddef.h>
#include <math.h>
#include <d3d11.h>
#include <dxgi.h>
#include "stubs.h"
#include "dxbc.h"

/* ------------------------------------------------------------------ config */

static struct {
    int enabled;
    int width, height;      /* 0 = monitor resolution */
    int borderless;
    int maxDivisor;
    int aniso;
    int scaleAll;
    int fixShaders;
    int native;
    int uiW, uiH;
    int fixUIConst;
    int fixLayer;
    int layerCount;
    UINT layerW[8], layerH[8];
    int extraCount;
    UINT extraW[8], extraH[8];
    wchar_t chainDll[MAX_PATH];
} cfg;

static wchar_t g_dir[MAX_PATH];

static void load_config(void)
{
    wchar_t ini[MAX_PATH], buf[512];
    swprintf(ini, MAX_PATH, L"%ls\\resolution-fixes.ini", g_dir);
    cfg.enabled    = GetPrivateProfileIntW(L"d3d11", L"Enabled", 1, ini);
    cfg.width      = GetPrivateProfileIntW(L"d3d11", L"Width", 0, ini);
    cfg.height     = GetPrivateProfileIntW(L"d3d11", L"Height", 0, ini);
    cfg.borderless = GetPrivateProfileIntW(L"d3d11", L"Borderless", 1, ini);
    cfg.maxDivisor = GetPrivateProfileIntW(L"d3d11", L"MaxDivisor", 16, ini);
    cfg.aniso      = GetPrivateProfileIntW(L"d3d11", L"Anisotropy", 16, ini);
    cfg.scaleAll   = GetPrivateProfileIntW(L"d3d11", L"ScaleAll", 1, ini);
    cfg.fixShaders = GetPrivateProfileIntW(L"d3d11", L"FixShaders", 1, ini);
    cfg.native     = GetPrivateProfileIntW(L"d3d11", L"NativeMode", 1, ini);
    cfg.uiW        = GetPrivateProfileIntW(L"d3d11", L"UIWidth", 1360, ini);
    cfg.uiH        = GetPrivateProfileIntW(L"d3d11", L"UIHeight", 768, ini);
    cfg.fixUIConst = GetPrivateProfileIntW(L"d3d11", L"FixUIConstants", 0, ini);
    cfg.fixLayer   = GetPrivateProfileIntW(L"d3d11", L"Stretch2DLayer", 1, ini);
    {
        wchar_t lb[256], *q;
        wcscpy(lb, L"1024x640,2048x1024");   /* fixed list: 1024x640 videos (jeep, Gordon) + 2048x1024 loading image */
        q = lb;
        while (*q && cfg.layerCount < 8) {
            unsigned w = 0, h = 0;
            if (swscanf(q, L"%ux%u", &w, &h) == 2 && w && h) { cfg.layerW[cfg.layerCount] = w; cfg.layerH[cfg.layerCount] = h; cfg.layerCount++; }
            while (*q && *q != L',' && *q != L';') q++;
            if (*q) q++;
        }
    }
    if (cfg.uiW < 320 || cfg.uiH < 200 || cfg.uiW > 1920 || cfg.uiH > 1080) {
        cfg.uiW = 1360; cfg.uiH = 768;   /* the game's 2D layer is authored at 1360x768 */
    }
    GetPrivateProfileStringW(L"d3d11", L"ChainDll", L"", cfg.chainDll, MAX_PATH, ini);
    GetPrivateProfileStringW(L"d3d11", L"ExtraSizes", L"", buf, 512, ini);
    /* "1360x760,1024x576" */
    wchar_t *p = buf;
    while (*p && cfg.extraCount < 8) {
        unsigned w = 0, h = 0;
        if (swscanf(p, L"%ux%u", &w, &h) == 2 && w && h) {
            cfg.extraW[cfg.extraCount] = w;
            cfg.extraH[cfg.extraCount] = h;
            cfg.extraCount++;
        }
        while (*p && *p != L',' && *p != L';') p++;
        if (*p) p++;
    }

}

/* ----------------------------------------------------- real d3d11 / stubs */

static HMODULE g_real;
typedef HRESULT (WINAPI *PFN_CreateDevice)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
static PFN_CreateDevice real_CreateDevice;

#define X(n) void *p_##n;
STUB_LIST
#undef X
#define X(n) __asm__(".globl _Stub_" #n "\n_Stub_" #n ":\n\tjmp *_p_" #n "\n");
STUB_LIST
#undef X

static void load_real(void)
{
    wchar_t path[MAX_PATH];
    if (cfg.chainDll[0]) {
        swprintf(path, MAX_PATH, L"%ls\\%ls", g_dir, cfg.chainDll);
        g_real = LoadLibraryW(path);

    }
    if (!g_real) {
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat(path, L"\\d3d11.dll");
        g_real = LoadLibraryW(path);

    }
    if (!g_real) return;
    real_CreateDevice = (PFN_CreateDevice)GetProcAddress(g_real, "D3D11CreateDevice");
#define X(n) p_##n = (void*)GetProcAddress(g_real, #n);
    STUB_LIST
#undef X
}

/* --------------------------------------------------------- vtable hooking */

typedef struct { void **vt; void *orig; } VEnt;
typedef struct { VEnt e[8]; volatile LONG n; } Slot;
static CRITICAL_SECTION g_hookCs;

static void *slot_orig(Slot *s, void *obj)
{
    void **vt = *(void ***)obj;
    for (LONG i = 0; i < s->n; i++)
        if (s->e[i].vt == vt) return s->e[i].orig;
    return s->n ? s->e[0].orig : NULL;
}

static void slot_install(Slot *s, void *obj, size_t idx, void *fn)
{
    void **vt = *(void ***)obj;
    EnterCriticalSection(&g_hookCs);
    for (LONG i = 0; i < s->n; i++)
        if (s->e[i].vt == vt) { LeaveCriticalSection(&g_hookCs); return; }
    if (vt[idx] != fn && s->n < 8) {
        DWORD old;
        if (VirtualProtect(&vt[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
            s->e[s->n].vt = vt;
            s->e[s->n].orig = vt[idx];
            vt[idx] = fn;
            VirtualProtect(&vt[idx], sizeof(void*), old, &old);
            InterlockedIncrement(&s->n);
        }
    }
    LeaveCriticalSection(&g_hookCs);
}

#define VIDX(Vtbl, m) (offsetof(Vtbl, m) / sizeof(void*))

/* If someone replaced our vtable entry after us, chain to them and re-hook. */
static void slot_recheck(Slot *s, void *obj, size_t idx, void *fn, const char *name)
{
    if (!obj) return;
    void **vt = *(void ***)obj;
    if (vt[idx] == fn) return;

    EnterCriticalSection(&g_hookCs);
    int found = 0;
    for (LONG i = 0; i < s->n; i++) if (s->e[i].vt == vt) { s->e[i].orig = vt[idx]; found = 1; }
    if (!found && s->n < 8) { s->e[s->n].vt = vt; s->e[s->n].orig = vt[idx]; InterlockedIncrement(&s->n); }
    DWORD old;
    if (VirtualProtect(&vt[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        vt[idx] = fn;
        VirtualProtect(&vt[idx], sizeof(void*), old, &old);
    }
    LeaveCriticalSection(&g_hookCs);
}
#define ORIG(slot, type, obj) ((type)slot_orig(&slot, obj))

/* ------------------------------------------------------------ scale state */

/* {6E1F6C0B-4C5B-4E7A-9A51-BA7AB0D11338} */
static const GUID TAG_GUID = { 0x6e1f6c0b, 0x4c5b, 0x4e7a, { 0x9a, 0x51, 0xba, 0x7a, 0xb0, 0xd1, 0x13, 0x38 } };
typedef struct { UINT logW, logH; float sx, sy; } ScaleTag;

static volatile int g_active;     /* a swap chain has been scaled */
static HWND g_hwnd;               /* swap-chain output window */
static UINT g_gameW, g_gameH;      /* size the game asked for (native mode) */
/* native mode: engine renders at full res itself; only Iggy UI is stretched */
static UINT g_bbW, g_bbH;           /* real back buffer size */
static UINT g_iggyW, g_iggyH;       /* Iggy display (movie) size */
static volatile LONG g_inIggy;
static volatile UINT g_igRtW, g_igRtH;   /* last target bound during an Iggy draw */
static ID3D11DeviceContext *g_imm;
/* {6E1F6C0C-4C5B-4E7A-9A51-BA7AB0D11338} marks the swap-chain back buffer */
/* {6E1F6C0D-4C5B-4E7A-9A51-BA7AB0D11338} marks textures the game decodes video frames into */
static const GUID GDRAW_GUID = { 0x3b9d2a41, 0x77c0, 0x4f19, { 0x8e, 0x2d, 0x51, 0x0c, 0x6a, 0x94, 0xd7, 0x22 } };
static int is_gdraw_tex(ID3D11Resource *r)
{
    DWORD v = 0; UINT z = sizeof(v);
    return r && SUCCEEDED(ID3D11Resource_GetPrivateData(r, &GDRAW_GUID, &z, &v)) && v == 1;
}
static const GUID VIDEO_GUID = { 0x6e1f6c0d, 0x4c5b, 0x4e7a, { 0x9a, 0x51, 0xba, 0x7a, 0xb0, 0xd1, 0x13, 0x38 } };
static const GUID BB_GUID = { 0x6e1f6c0c, 0x4c5b, 0x4e7a, { 0x9a, 0x51, 0xba, 0x7a, 0xb0, 0xd1, 0x13, 0x38 } };
static UINT g_baseW, g_baseH;     /* logical (game) swap-chain size */
static UINT g_physW, g_physH;     /* real swap-chain size */
static float g_sx = 1.f, g_sy = 1.f;

static int get_tag(ID3D11Resource *r, ScaleTag *t)
{
    UINT sz = sizeof(*t);
    if (!r) return 0;
    return SUCCEEDED(ID3D11Resource_GetPrivateData(r, &TAG_GUID, &sz, t)) && sz == sizeof(*t);
}

static UINT sc(UINT v, float s) { UINT r = (UINT)(v * s + 0.5f); return r ? r : 1; }

static int size_matches(UINT w, UINT h)
{
    if (!g_baseW) return 0;
    for (UINT k = 1; k <= (UINT)cfg.maxDivisor; k *= 2) {
        /* screen size / k, allowing rounding and a guard band of up to +25 %
         * (the game's main 3D buffer is 1456x864 = 1360x768 + 48 px each side) */
        UINT ww = w * k, hh = h * k;
        if (ww + k >= g_baseW && ww <= g_baseW + g_baseW / 4 &&
            hh + k >= g_baseH && hh <= g_baseH + g_baseH / 4) return 1;
    }
    for (int i = 0; i < cfg.extraCount; i++)
        if (w == cfg.extraW[i] && h == cfg.extraH[i]) return 1;
    return 0;
}

/* per-context viewport / scissor shadow state */
typedef struct {
    ID3D11DeviceContext *ctx;
    UINT nvp, nsc;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    D3D11_RECT rc[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    float sx, sy;
    UINT rtW, rtH;
    ID3D11PixelShader *ps;   /* shader the game bound (original) */
    int psPatchedBound;
    int isBB;
    int layerOn;
    UINT srcW, srcH;      /* texture in pixel-shader slot 0 */
    UINT srcFmt; int srcVideo; int srcIsRT; int srcNone;
    int rtGd;   /* current target is an Iggy effect surface */
} CtxState;
static CtxState g_ctx[64];

static CtxState *ctx_state(ID3D11DeviceContext *c)
{
    for (int i = 0; i < 64; i++) if (g_ctx[i].ctx == c) return &g_ctx[i];
    EnterCriticalSection(&g_hookCs);
    for (int i = 0; i < 64; i++) {
        if (g_ctx[i].ctx == c) { LeaveCriticalSection(&g_hookCs); return &g_ctx[i]; }
        if (!g_ctx[i].ctx) {
            g_ctx[i].sx = g_ctx[i].sy = 1.f;
            g_ctx[i].ctx = c;
            LeaveCriticalSection(&g_hookCs);
            return &g_ctx[i];
        }
    }
    LeaveCriticalSection(&g_hookCs);
    return &g_ctx[63];
}

/* ------------------------------------------------------------ hook slots */

static Slot s_CreateTexture2D, s_TexGetDesc, s_CreateSampler, s_CreatePS;
static Slot s_PSSet, s_PSGet;
static Slot s_CreateDeferred, s_ExecCL;
static Slot s_Map, s_Unmap, s_UpdSub, s_PSSRV, s_Draw, s_DrawIdx, s_DrawInst, s_DrawIdxInst;
static Slot s_ClearDSV;
static Slot s_OMSetRT, s_OMSetRTUAV, s_RSSetVP, s_RSSetSC, s_RSGetVP, s_RSGetSC, s_CopySub, s_ClearState;
static Slot s_SCPresent, s_SCGetBuffer, s_SCGetDesc, s_SCResizeBuffers, s_SCResizeTarget;
static Slot s_FacCreateSwapChain;

typedef void (STDMETHODCALLTYPE *PFN_TexGetDesc)(ID3D11Texture2D*, D3D11_TEXTURE2D_DESC*);
static void STDMETHODCALLTYPE H_TexGetDesc(ID3D11Texture2D *This, D3D11_TEXTURE2D_DESC *d)
{
    ORIG(s_TexGetDesc, PFN_TexGetDesc, This)(This, d);
    ScaleTag t;
    if (d && get_tag((ID3D11Resource*)This, &t)) { d->Width = t.logW; d->Height = t.logH; }
}

static void tag_texture(ID3D11Texture2D *tex, UINT logW, UINT logH, UINT physW, UINT physH)
{
    ScaleTag t = { logW, logH, (float)physW / logW, (float)physH / logH };
    ID3D11Texture2D_SetPrivateData(tex, &TAG_GUID, sizeof(t), &t);
    slot_install(&s_TexGetDesc, tex, VIDX(ID3D11Texture2DVtbl, GetDesc), (void*)H_TexGetDesc);
}

/* ---- device */

typedef HRESULT (STDMETHODCALLTYPE *PFN_CreateTexture2D)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*,
    const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
static HRESULT STDMETHODCALLTYPE H_CreateTexture2D(ID3D11Device *This, const D3D11_TEXTURE2D_DESC *d,
    const D3D11_SUBRESOURCE_DATA *init, ID3D11Texture2D **out)
{
    PFN_CreateTexture2D orig = ORIG(s_CreateTexture2D, PFN_CreateTexture2D, This);
    const UINT rtBits = D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS;
    if (g_active && d && !init && (d->BindFlags & rtBits)) {
        int match = size_matches(d->Width, d->Height);
        /* ScaleAll: every render target / depth buffer of 64x64 or more, so the
         * 3D view is upscaled whatever buffer the engine draws it into
         * (e.g. a 1360x768 view inside a 2048x1024 power-of-two buffer). */
        if (!match && cfg.scaleAll && d->Width >= 64 && d->Height >= 64 &&
            !(d->MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) &&
            d->Width * g_sx <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
            d->Height * g_sy <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) match = 1;

        if (match) {
            D3D11_TEXTURE2D_DESC nd = *d;
            nd.Width = sc(d->Width, g_sx);
            nd.Height = sc(d->Height, g_sy);
            HRESULT hr = orig(This, &nd, NULL, out);
            if (SUCCEEDED(hr)) {
                if (out && *out) tag_texture(*out, d->Width, d->Height, nd.Width, nd.Height);
                return hr;
            }

        }
    }
    HRESULT hr0 = orig(This, d, init, out);
    if (SUCCEEDED(hr0) && g_inIggy && d && (d->BindFlags & D3D11_BIND_RENDER_TARGET) && out && *out) {
        DWORD one = 1;
        ID3D11Texture2D_SetPrivateData(*out, &GDRAW_GUID, sizeof(one), &one);
    }
    return hr0;
}

/* ---- context */

static void scale_of_rtv(ID3D11RenderTargetView *rtv, ID3D11DepthStencilView *dsv, float *sx, float *sy, UINT *w, UINT *h)
{
    ID3D11Resource *r = NULL;
    ScaleTag t;
    D3D11_TEXTURE2D_DESC d;
    *sx = *sy = 1.f;
    *w = *h = 0;
    if (rtv) ID3D11RenderTargetView_GetResource(rtv, &r);
    else if (dsv) ID3D11DepthStencilView_GetResource(dsv, &r);
    if (r) {
        D3D11_RESOURCE_DIMENSION dim;
        ID3D11Resource_GetType(r, &dim);
        if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
            ID3D11Texture2D_GetDesc((ID3D11Texture2D*)r, &d);   /* hooked: logical size */
            *w = d.Width; *h = d.Height;
        }
        if (get_tag(r, &t)) { *sx = t.sx; *sy = t.sy; }
        ID3D11Resource_Release(r);
    }
}

typedef void (STDMETHODCALLTYPE *PFN_RSSetVP)(ID3D11DeviceContext*, UINT, const D3D11_VIEWPORT*);
typedef void (STDMETHODCALLTYPE *PFN_RSSetSC)(ID3D11DeviceContext*, UINT, const D3D11_RECT*);

static void apply_vp(ID3D11DeviceContext *c, CtxState *s)
{
    D3D11_VIEWPORT v[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    for (UINT i = 0; i < s->nvp; i++) {
        v[i] = s->vp[i];
        v[i].TopLeftX *= s->sx; v[i].Width  *= s->sx;
        v[i].TopLeftY *= s->sy; v[i].Height *= s->sy;
    }
    ORIG(s_RSSetVP, PFN_RSSetVP, c)(c, s->nvp, s->nvp ? v : NULL);
}

static void apply_sc(ID3D11DeviceContext *c, CtxState *s)
{
    D3D11_RECT r[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    for (UINT i = 0; i < s->nsc; i++) {
        r[i].left   = (LONG)floorf(s->rc[i].left   * s->sx + 0.5f);
        r[i].right  = (LONG)floorf(s->rc[i].right  * s->sx + 0.5f);
        r[i].top    = (LONG)floorf(s->rc[i].top    * s->sy + 0.5f);
        r[i].bottom = (LONG)floorf(s->rc[i].bottom * s->sy + 0.5f);
    }
    ORIG(s_RSSetSC, PFN_RSSetSC, c)(c, s->nsc, s->nsc ? r : NULL);
}

/* The swap chain is sometimes a few pixels shorter than the monitor (3840x2147,
 * the window's size at start-up) while the game's overlay is 3840x2160: treat
 * both as screen-sized. */
static int screen_sized(UINT w, UINT h)
{
    return g_bbW && w == g_bbW && h + 32 >= g_bbH && h <= g_bbH + 32;
}

/* Native mode: the engine renders at full resolution but draws its 2D layer
 * (Bink videos, Iggy menus, HUD) with a 1360x768 viewport in the top-left
 * corner. Any draw into a full-screen-sized target whose viewport is exactly
 * the UI box is stretched to the whole target. */
static void native_scale(CtxState *s, float *sx, float *sy)
{
    *sx = *sy = 1.f;
    if (s->rtGd) return;                 /* Iggy effect surfaces: never stretched */
    if (!s->rtW || !s->rtH || !s->nvp) return;
    if (s->rtW <= (UINT)cfg.uiW && s->rtH <= (UINT)cfg.uiH) return;
    if (g_bbW && !screen_sized(s->rtW, s->rtH)) return;     /* only screen-sized targets */
    const D3D11_VIEWPORT *v = &s->vp[0];
    if (v->TopLeftX == 0 && v->TopLeftY == 0 && (int)v->Width == cfg.uiW && (int)v->Height == cfg.uiH) {
        *sx = (float)s->rtW / cfg.uiW; *sy = (float)s->rtH / cfg.uiH;
        /* Outside Iggy the game positions this layer with its own full-resolution
         * pixel->screen transform (2/3840), so it needs the ratio twice. */
    }
}

static void rebind_ps(ID3D11DeviceContext *c, CtxState *s);
static void layer_state(ID3D11DeviceContext *c);
static void on_targets(ID3D11DeviceContext *c, ID3D11RenderTargetView *rtv, ID3D11DepthStencilView *dsv)
{
    CtxState *s = ctx_state(c);
    float sx, sy;
    scale_of_rtv(rtv, dsv, &sx, &sy, &s->rtW, &s->rtH);
    if (g_inIggy && s->rtW) { g_igRtW = s->rtW; g_igRtH = s->rtH; }
    int gd = 0;
    if (cfg.native && rtv) {
        ID3D11Resource *gr = NULL; ID3D11RenderTargetView_GetResource(rtv, &gr);
        if (gr) { gd = is_gdraw_tex(gr); ID3D11Resource_Release(gr); }
    }
    s->rtGd = gd;
    if (cfg.native && !gd) native_scale(s, &sx, &sy);
    s->isBB = 0;
    if (cfg.native && rtv) {
        ID3D11Resource *br = NULL; DWORD bv = 0; UINT bz = sizeof(bv);
        ID3D11RenderTargetView_GetResource(rtv, &br);
        if (br) { s->isBB = SUCCEEDED(ID3D11Resource_GetPrivateData(br, &BB_GUID, &bz, &bv)) && bv == 1; ID3D11Resource_Release(br); }
    }
    if (cfg.native && rtv && s->srcFmt == DXGI_FORMAT_R8_UNORM && s->srcW == s->rtW && s->srcH == s->rtH &&
        !(g_bbW && s->rtW == g_bbW && s->rtH == g_bbH)) {
        ID3D11Resource *vr = NULL;
        ID3D11RenderTargetView_GetResource(rtv, &vr);
        if (vr) {
            DWORD one = 1, vv = 0; UINT vz = sizeof(vv);
            if (FAILED(ID3D11Resource_GetPrivateData(vr, &VIDEO_GUID, &vz, &vv))) {
                ID3D11Resource_SetPrivateData(vr, &VIDEO_GUID, sizeof(one), &one);

            }
            ID3D11Resource_Release(vr);
        }
    }

    if (sx != s->sx || sy != s->sy) {
        s->sx = sx; s->sy = sy;
        if (s->nvp) apply_vp(c, s);
        if (s->nsc) apply_sc(c, s);
        rebind_ps(c, s);
    }
    layer_state(c);
}

typedef void (STDMETHODCALLTYPE *PFN_OMSetRT)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView *const*, ID3D11DepthStencilView*);
/* ---- depth buffer size fix (native mode)
 * The game pairs its 1360x768 menu surfaces with one of its own depth/stencil
 * buffers. At 1360x768 they are the same size. At 4K the depth buffer is
 * screen-sized, and Direct3D 11 refuses a render target + depth buffer of
 * different sizes: the whole OMSetRenderTargets call is dropped and that
 * menu movie is never drawn. We hand D3D11 a depth buffer of the target's
 * size instead, and clear it whenever the game clears the original. */
static void tex_desc_real(ID3D11Texture2D *t, D3D11_TEXTURE2D_DESC *d)
{
    void (STDMETHODCALLTYPE *f)(ID3D11Texture2D*, D3D11_TEXTURE2D_DESC*) =
        (void (STDMETHODCALLTYPE*)(ID3D11Texture2D*, D3D11_TEXTURE2D_DESC*))slot_orig(&s_TexGetDesc, t);
    if (f) f(t, d); else ID3D11Texture2D_GetDesc(t, d);
}

typedef struct { ID3D11DepthStencilView *orig; ID3D11DepthStencilView *sub; UINT w, h; } DsvSub;
static DsvSub g_dsvSub[32];
static int g_dsvSubN;
static CRITICAL_SECTION g_dsvCs; static volatile LONG g_dsvCsInit;

static int view_size_rtv(ID3D11RenderTargetView *v, UINT *w, UINT *h, UINT *samples)
{
    ID3D11Resource *r = NULL; int ok = 0;
    ID3D11RenderTargetView_GetResource(v, &r);
    if (r) {
        D3D11_RESOURCE_DIMENSION dim; ID3D11Resource_GetType(r, &dim);
        if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
            D3D11_TEXTURE2D_DESC d; tex_desc_real((ID3D11Texture2D*)r, &d);
            D3D11_RENDER_TARGET_VIEW_DESC vd; ID3D11RenderTargetView_GetDesc(v, &vd);
            UINT mip = (vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D || vd.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2DARRAY) ? vd.Texture2D.MipSlice : 0;
            *w = d.Width >> mip; *h = d.Height >> mip; if (!*w) *w = 1; if (!*h) *h = 1;
            *samples = d.SampleDesc.Count; ok = 1;
        }
        ID3D11Resource_Release(r);
    }
    return ok;
}

static ID3D11DepthStencilView *dsv_fit(ID3D11DeviceContext *c, ID3D11RenderTargetView *rtv, ID3D11DepthStencilView *dsv)
{
    /* Only for a screen-sized target whose depth buffer is a few pixels shorter or
     * taller: the 3840x2160 overlay paired with the 3840x2147 depth buffer of a
     * swap chain created at the window's start-up size (briefing progress bar).
     * Other size pairs are left alone (substituting those hid FREE PLAY). */
    if (!cfg.native || !rtv || !dsv || c != g_imm) return dsv;
    UINT rw, rh, rs;
    if (!view_size_rtv(rtv, &rw, &rh, &rs)) return dsv;
    ID3D11Resource *r = NULL; ID3D11DepthStencilView_GetResource(dsv, &r);
    if (!r) return dsv;
    D3D11_RESOURCE_DIMENSION dim; ID3D11Resource_GetType(r, &dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) { ID3D11Resource_Release(r); return dsv; }
    D3D11_TEXTURE2D_DESC dd; tex_desc_real((ID3D11Texture2D*)r, &dd);
    ID3D11Resource_Release(r);
    D3D11_DEPTH_STENCIL_VIEW_DESC vd; ID3D11DepthStencilView_GetDesc(dsv, &vd);
    UINT mip = (vd.ViewDimension == D3D11_DSV_DIMENSION_TEXTURE2D) ? vd.Texture2D.MipSlice : 0;
    UINT dw = dd.Width >> mip, dh = dd.Height >> mip;
    if (dw == rw && dh == rh) return dsv;              /* sizes match: D3D11 accepts it */
    if (!g_bbW || rw != g_bbW || dw != rw || dh + 32 < rh || dh > rh + 32) return dsv;
    if (dd.SampleDesc.Count != rs) return dsv;
    if (!g_dsvCsInit) { InitializeCriticalSection(&g_dsvCs); g_dsvCsInit = 1; }
    ID3D11DepthStencilView *out = dsv;
    EnterCriticalSection(&g_dsvCs);
    int i;
    for (i = 0; i < g_dsvSubN; i++)
        if (g_dsvSub[i].orig == dsv && g_dsvSub[i].w == rw && g_dsvSub[i].h == rh) { out = g_dsvSub[i].sub; break; }
    if (i == g_dsvSubN && g_dsvSubN < (int)(sizeof(g_dsvSub) / sizeof(g_dsvSub[0]))) {
        ID3D11Device *dev = NULL; ID3D11DeviceContext_GetDevice(c, &dev);
        if (dev) {
            D3D11_TEXTURE2D_DESC nd = dd;
            nd.Width = rw; nd.Height = rh; nd.MipLevels = 1; nd.ArraySize = 1;
            nd.BindFlags = D3D11_BIND_DEPTH_STENCIL; nd.CPUAccessFlags = 0; nd.MiscFlags = 0;
            nd.Usage = D3D11_USAGE_DEFAULT;
            nd.Format = vd.Format;                       /* typed depth format of the view */
            ID3D11Texture2D *t = NULL; ID3D11DepthStencilView *nv = NULL;
            HRESULT hr = ORIG(s_CreateTexture2D, HRESULT (STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**), dev)(dev, &nd, NULL, &t);
            if (SUCCEEDED(hr) && t) {
                D3D11_DEPTH_STENCIL_VIEW_DESC nvd; memset(&nvd, 0, sizeof(nvd));
                nvd.Format = vd.Format; nvd.Flags = 0;
                nvd.ViewDimension = (rs > 1) ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
                hr = ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource*)t, &nvd, &nv);
                ID3D11Texture2D_Release(t);
            }
            if (SUCCEEDED(hr) && nv) {
                float one = 1.0f;
                ORIG(s_ClearDSV, void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8), c)
                    (c, nv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, one, 0);
                ID3D11DepthStencilView_AddRef(dsv);
                g_dsvSub[g_dsvSubN].orig = dsv; g_dsvSub[g_dsvSubN].sub = nv;
                g_dsvSub[g_dsvSubN].w = rw; g_dsvSub[g_dsvSubN].h = rh; g_dsvSubN++;
                out = nv;

            }
            ID3D11Device_Release(dev);
        }
    }
    LeaveCriticalSection(&g_dsvCs);
    return out;
}

typedef void (STDMETHODCALLTYPE *PFN_ClearDSV)(ID3D11DeviceContext*, ID3D11DepthStencilView*, UINT, FLOAT, UINT8);
static void STDMETHODCALLTYPE H_ClearDSV(ID3D11DeviceContext *This, ID3D11DepthStencilView *v, UINT f, FLOAT d, UINT8 st)
{
    PFN_ClearDSV o = ORIG(s_ClearDSV, PFN_ClearDSV, This);
    o(This, v, f, d, st);
    if (g_dsvSubN && g_dsvCsInit) {
        EnterCriticalSection(&g_dsvCs);
        for (int i = 0; i < g_dsvSubN; i++) if (g_dsvSub[i].orig == v) o(This, g_dsvSub[i].sub, f, d, st);
        LeaveCriticalSection(&g_dsvCs);
    }
}

static void STDMETHODCALLTYPE H_OMSetRT(ID3D11DeviceContext *This, UINT n,
    ID3D11RenderTargetView *const *rtv, ID3D11DepthStencilView *dsv)
{
    dsv = dsv_fit(This, (n && rtv) ? rtv[0] : NULL, dsv);
    ORIG(s_OMSetRT, PFN_OMSetRT, This)(This, n, rtv, dsv);
    on_targets(This, (n && rtv) ? rtv[0] : NULL, dsv);
}

typedef void (STDMETHODCALLTYPE *PFN_OMSetRTUAV)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView *const*,
    ID3D11DepthStencilView*, UINT, UINT, ID3D11UnorderedAccessView *const*, const UINT*);
static void STDMETHODCALLTYPE H_OMSetRTUAV(ID3D11DeviceContext *This, UINT n, ID3D11RenderTargetView *const *rtv,
    ID3D11DepthStencilView *dsv, UINT us, UINT un, ID3D11UnorderedAccessView *const *uav, const UINT *cnt)
{
    if (n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) dsv = dsv_fit(This, (n && rtv) ? rtv[0] : NULL, dsv);
    ORIG(s_OMSetRTUAV, PFN_OMSetRTUAV, This)(This, n, rtv, dsv, us, un, uav, cnt);
    if (n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL)
        on_targets(This, (n && rtv) ? rtv[0] : NULL, dsv);
}

static void STDMETHODCALLTYPE H_RSSetVP(ID3D11DeviceContext *This, UINT n, const D3D11_VIEWPORT *v)
{
    CtxState *s = ctx_state(This);
    if (n > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) n = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    s->nvp = v ? n : 0;
    if (v) memcpy(s->vp, v, n * sizeof(*v));
    if (cfg.native) {
        float nx, ny; native_scale(s, &nx, &ny);
        if (nx != s->sx || ny != s->sy) {
            s->sx = nx; s->sy = ny;
            if (s->nsc) apply_sc(This, s);
        }
    }
    if (s->sx == 1.f && s->sy == 1.f) ORIG(s_RSSetVP, PFN_RSSetVP, This)(This, n, v);
    else apply_vp(This, s);
    layer_state(This);
}

static void STDMETHODCALLTYPE H_RSSetSC(ID3D11DeviceContext *This, UINT n, const D3D11_RECT *r)
{
    CtxState *s = ctx_state(This);
    if (n > D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE) n = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    s->nsc = r ? n : 0;
    if (r) memcpy(s->rc, r, n * sizeof(*r));
    if (s->sx == 1.f && s->sy == 1.f) ORIG(s_RSSetSC, PFN_RSSetSC, This)(This, n, r);
    else apply_sc(This, s);
}

typedef void (STDMETHODCALLTYPE *PFN_RSGetVP)(ID3D11DeviceContext*, UINT*, D3D11_VIEWPORT*);
static void STDMETHODCALLTYPE H_RSGetVP(ID3D11DeviceContext *This, UINT *n, D3D11_VIEWPORT *v)
{
    CtxState *s = ctx_state(This);
    if (!n) return;
    if (!v) { *n = s->nvp; return; }
    UINT c = *n < s->nvp ? *n : s->nvp;
    memcpy(v, s->vp, c * sizeof(*v));
    *n = c;
}

typedef void (STDMETHODCALLTYPE *PFN_RSGetSC)(ID3D11DeviceContext*, UINT*, D3D11_RECT*);
static void STDMETHODCALLTYPE H_RSGetSC(ID3D11DeviceContext *This, UINT *n, D3D11_RECT *r)
{
    CtxState *s = ctx_state(This);
    if (!n) return;
    if (!r) { *n = s->nsc; return; }
    UINT c = *n < s->nsc ? *n : s->nsc;
    memcpy(r, s->rc, c * sizeof(*r));
    *n = c;
}

typedef void (STDMETHODCALLTYPE *PFN_ClearState)(ID3D11DeviceContext*);
static void STDMETHODCALLTYPE H_ClearState(ID3D11DeviceContext *This)
{
    CtxState *s = ctx_state(This);
    ORIG(s_ClearState, PFN_ClearState, This)(This);
    s->nvp = s->nsc = 0;
    s->sx = s->sy = 1.f;
    s->ps = NULL; s->psPatchedBound = 0;
}

typedef void (STDMETHODCALLTYPE *PFN_CopySub)(ID3D11DeviceContext*, ID3D11Resource*, UINT, UINT, UINT, UINT,
    ID3D11Resource*, UINT, const D3D11_BOX*);
static int native_copy(ID3D11DeviceContext *c, ID3D11Resource *dst, ID3D11Resource *src,
    UINT dx, UINT dy, const D3D11_BOX *box, const char *how);

static void STDMETHODCALLTYPE H_CopySub(ID3D11DeviceContext *This, ID3D11Resource *dst, UINT dsub,
    UINT dx, UINT dy, UINT dz, ID3D11Resource *src, UINT ssub, const D3D11_BOX *box)
{
    if (cfg.native && dsub == 0 && ssub == 0 && native_copy(This, dst, src, dx, dy, box, "CopySubresourceRegion")) return;
    ScaleTag t;
    D3D11_BOX nb;
    if (get_tag(dst, &t)) { dx = (UINT)(dx * t.sx + 0.5f); dy = (UINT)(dy * t.sy + 0.5f); }
    if (box && get_tag(src, &t)) {
        nb = *box;
        nb.left  = (UINT)(box->left  * t.sx + 0.5f);
        nb.right = (UINT)(box->right * t.sx + 0.5f);
        nb.top    = (UINT)(box->top    * t.sy + 0.5f);
        nb.bottom = (UINT)(box->bottom * t.sy + 0.5f);
        box = &nb;
    }
    ORIG(s_CopySub, PFN_CopySub, This)(This, dst, dsub, dx, dy, dz, src, ssub, box);
}

typedef HRESULT (STDMETHODCALLTYPE *PFN_CreateSampler)(ID3D11Device*, const D3D11_SAMPLER_DESC*, ID3D11SamplerState**);
static HRESULT STDMETHODCALLTYPE H_CreateSampler(ID3D11Device *This, const D3D11_SAMPLER_DESC *d, ID3D11SamplerState **out)
{
    PFN_CreateSampler orig = ORIG(s_CreateSampler, PFN_CreateSampler, This);
    /* force anisotropic filtering on ordinary mip-mapped texture samplers
     * (leave point samplers, shadow-compare samplers and non-mipped lookups alone) */
    if (d && cfg.aniso > 1 && (d->Filter == D3D11_FILTER_MIN_MAG_MIP_LINEAR ||
        d->Filter == D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT || d->Filter == D3D11_FILTER_ANISOTROPIC)) {
        D3D11_SAMPLER_DESC nd = *d;
        nd.Filter = D3D11_FILTER_ANISOTROPIC;
        nd.MaxAnisotropy = cfg.aniso > 16 ? 16 : cfg.aniso;
        HRESULT hr = orig(This, &nd, out);
        if (SUCCEEDED(hr)) return hr;
    }
    return orig(This, d, out);
}

/* ---- pixel shaders that read SV_Position: scaled variants */

/* {0B5E2C3A-71D4-4F0B-9C2E-5A1D8E3F6B70} patched variant stored on the original */
static const GUID PS_PATCHED_GUID = { 0x0b5e2c3a, 0x71d4, 0x4f0b, { 0x9c, 0x2e, 0x5a, 0x1d, 0x8e, 0x3f, 0x6b, 0x70 } };
/* {0B5E2C3B-71D4-4F0B-9C2E-5A1D8E3F6B70} original stored on the patched variant */
static const GUID PS_ORIG_GUID = { 0x0b5e2c3b, 0x71d4, 0x4f0b, { 0x9c, 0x2e, 0x5a, 0x1d, 0x8e, 0x3f, 0x6b, 0x70 } };
static volatile LONG g_psSeen, g_psPatched;

static ID3D11PixelShader *ps_link(ID3D11PixelShader *ps, const GUID *g)
{
    ID3D11PixelShader *o = NULL; UINT sz = sizeof(o);
    if (ps && SUCCEEDED(ID3D11PixelShader_GetPrivateData(ps, g, &sz, &o)) && sz == sizeof(o)) return o;
    return NULL;
}

typedef HRESULT (STDMETHODCALLTYPE *PFN_CreatePS)(ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);
static HRESULT STDMETHODCALLTYPE H_CreatePS(ID3D11Device *This, const void *code, SIZE_T len,
    ID3D11ClassLinkage *link, ID3D11PixelShader **out)
{
    PFN_CreatePS orig = ORIG(s_CreatePS, PFN_CreatePS, This);
    HRESULT hr = orig(This, code, len, link, out);
    if (FAILED(hr) || !out || !*out || !g_active || !cfg.fixShaders || !code) return hr;
    InterlockedIncrement(&g_psSeen);
    uint32_t nsize = 0; int reads = 0;
    uint8_t *nb = dxbc_patch_svpos((const uint8_t*)code, (uint32_t)len, 1.f / g_sx, 1.f / g_sy, &nsize, &reads);
    if (!nb) return hr;
    ID3D11PixelShader *p = NULL;
    HRESULT h2 = orig(This, nb, nsize, link, &p);
    free(nb);
    if (SUCCEEDED(h2) && p) {
        ID3D11PixelShader_SetPrivateData(*out, &PS_PATCHED_GUID, sizeof(p), &p);   /* p kept alive */
        ID3D11PixelShader_SetPrivateData(p, &PS_ORIG_GUID, sizeof(*out), out);
        InterlockedIncrement(&g_psPatched);
    }
    return hr;
}

typedef void (STDMETHODCALLTYPE *PFN_PSSet)(ID3D11DeviceContext*, ID3D11PixelShader*, ID3D11ClassInstance *const*, UINT);
static void rebind_ps(ID3D11DeviceContext *c, CtxState *s)
{
    ID3D11PixelShader *p = ps_link(s->ps, &PS_PATCHED_GUID);
    int want = p && (s->sx != 1.f || s->sy != 1.f);
    if (!p || want == s->psPatchedBound) return;
    ORIG(s_PSSet, PFN_PSSet, c)(c, want ? p : s->ps, NULL, 0);
    s->psPatchedBound = want;
}

static void STDMETHODCALLTYPE H_PSSet(ID3D11DeviceContext *This, ID3D11PixelShader *ps,
    ID3D11ClassInstance *const *ci, UINT n)
{
    CtxState *s = ctx_state(This);
    s->ps = ps;
    s->psPatchedBound = 0;
    ID3D11PixelShader *p = n ? NULL : ps_link(ps, &PS_PATCHED_GUID);
    if (p && (s->sx != 1.f || s->sy != 1.f)) { s->psPatchedBound = 1; ps = p; }
    ORIG(s_PSSet, PFN_PSSet, This)(This, ps, ci, n);
}

typedef void (STDMETHODCALLTYPE *PFN_PSGet)(ID3D11DeviceContext*, ID3D11PixelShader**, ID3D11ClassInstance**, UINT*);
static void STDMETHODCALLTYPE H_PSGet(ID3D11DeviceContext *This, ID3D11PixelShader **pp, ID3D11ClassInstance **ci, UINT *n)
{
    ORIG(s_PSGet, PFN_PSGet, This)(This, pp, ci, n);
    if (pp && *pp) {   /* never hand the game our variant */
        ID3D11PixelShader *o = ps_link(*pp, &PS_ORIG_GUID);
        if (o) { ID3D11PixelShader_AddRef(o); ID3D11PixelShader_Release(*pp); *pp = o; }
    }
}

/* ---- native mode: 2D draws whose pixel->screen transform uses the real
 * resolution (2/3840, 2/2160) while their coordinates are in 1360x768 space.
 * Those land in the top-left corner; rewrite the scale to 2/1360, 2/768. */

static volatile LONG g_cbFixes;
static int nearf(float a, float b) { float d = a - b; if (d < 0) d = -d; float m = b < 0 ? -b : b; return d <= m * 2e-4f; }

static volatile int g_cb2D;
static volatile int g_layerSeen;   /* a 1360x768 layer has been drawn on screen (past start-up) */
static volatile int g_ovlFrame;   /* the 4K overlay was drawn earlier in this frame */   /* last per-draw CB had the 2D pixel->screen scale (2/screenW) */
static void scan_cb(float *f, UINT n, const char *how)
{
    if (cfg.native && g_bbW && n >= 64 && n <= 256) {
        float sx2 = 2.f / g_bbW, d = f[56] - sx2; if (d < 0) d = -d;
        g_cb2D = d < sx2 * 0.01f;
    }
    if (!cfg.native || !g_bbW || !g_bbH || (int)g_bbW == cfg.uiW) return;
    float sx = 2.f / g_bbW, sy = 2.f / g_bbH;
    int hit = 0;   /* FixUIConstants: 1 = every match, 2 = only the 1st matrix in the buffer, 3 = only the 2nd */
    for (UINT i = 0; i < n; i++) {
        float a = f[i];
        if (!(nearf(a, sx) || nearf(a, -sx))) continue;
        /* the matching height scale within the same 4x4 block */
        UINT base = i & ~15u, end = base + 16 < n ? base + 16 : n;
        for (UINT j = base; j < end; j++) {
            float fy = f[j] < 0 ? -f[j] : f[j];
            if (j == i || fy < sy * 0.97f || fy > sy * 1.03f) continue;
            hit++;
            if (cfg.fixUIConst == 1 || (cfg.fixUIConst == 2 && hit == 1) || (cfg.fixUIConst == 3 && hit == 2)) {
                f[i] *= (float)g_bbW / cfg.uiW;
                f[j] *= (float)g_bbH / cfg.uiH;
                InterlockedIncrement(&g_cbFixes);
            }
            break;
        }
    }
}

static int is_cbuffer(ID3D11Resource *r, UINT *bytes)
{
    D3D11_RESOURCE_DIMENSION dim;
    ID3D11Resource_GetType(r, &dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return 0;
    D3D11_BUFFER_DESC bd;
    ID3D11Buffer_GetDesc((ID3D11Buffer*)r, &bd);
    if (!(bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return 0;
    *bytes = bd.ByteWidth;
    return 1;
}

static struct { ID3D11Resource *r; void *p; UINT bytes; } g_maps[16];

typedef HRESULT (STDMETHODCALLTYPE *PFN_Map)(ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
static HRESULT STDMETHODCALLTYPE H_Map(ID3D11DeviceContext *This, ID3D11Resource *r, UINT sub, D3D11_MAP t, UINT fl, D3D11_MAPPED_SUBRESOURCE *m)
{
    HRESULT hr = ORIG(s_Map, PFN_Map, This)(This, r, sub, t, fl, m);
    UINT bytes;
    if (SUCCEEDED(hr) && m && m->pData && cfg.native && t != D3D11_MAP_READ && is_cbuffer(r, &bytes)) {
        for (int i = 0; i < 16; i++) if (!g_maps[i].r) { g_maps[i].r = r; g_maps[i].p = m->pData; g_maps[i].bytes = bytes; break; }
    }
    return hr;
}

typedef void (STDMETHODCALLTYPE *PFN_Unmap)(ID3D11DeviceContext*, ID3D11Resource*, UINT);
static void STDMETHODCALLTYPE H_Unmap(ID3D11DeviceContext *This, ID3D11Resource *r, UINT sub)
{
    for (int i = 0; i < 16; i++) if (g_maps[i].r == r) {
        scan_cb((float*)g_maps[i].p, g_maps[i].bytes / 4, "Map");
        g_maps[i].r = NULL;
        ORIG(s_Unmap, PFN_Unmap, This)(This, r, sub);
        layer_state(This);
        return;
    }
    ORIG(s_Unmap, PFN_Unmap, This)(This, r, sub);
}

typedef void (STDMETHODCALLTYPE *PFN_UpdSub)(ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
static void STDMETHODCALLTYPE H_UpdSub(ID3D11DeviceContext *This, ID3D11Resource *r, UINT sub, const D3D11_BOX *box,
    const void *src, UINT rp, UINT dp)
{
    UINT bytes;
    if (cfg.native && src && !box && is_cbuffer(r, &bytes) && bytes <= 65536) {
        float tmp[16384];
        memcpy(tmp, src, bytes);
        scan_cb(tmp, bytes / 4, "UpdateSubresource");
        ORIG(s_UpdSub, PFN_UpdSub, This)(This, r, sub, box, tmp, rp, dp);
        return;
    }
    ORIG(s_UpdSub, PFN_UpdSub, This)(This, r, sub, box, src, rp, dp);
}

/* ---- native mode: the game renders videos / loading screens / attract text
 * into a 1360x768 layer and then copies it 1:1 onto the full-size screen
 * (top-left corner). Enlarge just that draw so the layer fills the screen. */

typedef void (STDMETHODCALLTYPE *PFN_PSSRV)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView *const*);
static void STDMETHODCALLTYPE H_PSSRV(ID3D11DeviceContext *This, UINT start, UINT n, ID3D11ShaderResourceView *const *v)
{
    ORIG(s_PSSRV, PFN_PSSRV, This)(This, start, n, v);
    if (!cfg.native || start != 0 || !n) return;
    CtxState *s = ctx_state(This);
    s->srcW = s->srcH = 0; s->srcFmt = 0; s->srcVideo = 0; s->srcIsRT = 0;
    s->srcNone = !(v && v[0]);
    if (v && v[0]) {
        ID3D11Resource *r = NULL;
        ID3D11ShaderResourceView_GetResource(v[0], &r);
        if (r) {
            D3D11_RESOURCE_DIMENSION dim; ID3D11Resource_GetType(r, &dim);
            if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D && is_gdraw_tex(r)) {

            } else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
                D3D11_TEXTURE2D_DESC d; ID3D11Texture2D_GetDesc((ID3D11Texture2D*)r, &d);
                s->srcW = d.Width; s->srcH = d.Height; s->srcFmt = d.Format;
                s->srcIsRT = (d.BindFlags & D3D11_BIND_RENDER_TARGET) != 0;
                { DWORD vv = 0; UINT vz = sizeof(vv);
                  s->srcVideo = SUCCEEDED(ID3D11Resource_GetPrivateData(r, &VIDEO_GUID, &vz, &vv)) && vv == 1; }

            }
            ID3D11Resource_Release(r);
        }
    }
    layer_state(This);
}

/* State-based: while the screen is the target, the viewport covers the whole
 * screen and a 1360x768 picture is bound to slot 0, the game is drawing its
 * 1360x768 layer / loading image at 1:1 pixels (top-left corner). Enlarge the
 * viewport so that picture covers the screen; restore it when the state changes. */
static void layer_state(ID3D11DeviceContext *c)
{
    if (!cfg.native || !cfg.fixLayer) return;
    if (g_inIggy) { CtxState *si = ctx_state(c); if (si->layerOn) { if (si->nvp) apply_vp(c, si); si->layerOn = 0; } return; }
    CtxState *s = ctx_state(c);
    int on = 0;
    /* exact 1360x768 pictures (title, menus, attract) as in v22, plus the
     * extra sizes from the ini (default: the 1024x640 loading-screen video),
     * the latter only while the game is in its 2D drawing mode */
    /* 1360x768 videos / pictures always; the menu-system (Iggy) layer only on
     * screens without the 4K overlay (title/attract). With the overlay
     * (briefing, race) that layer is already full-screen. */
    int pic = g_cb2D &&   /* only pictures placed in the game's 2D layout (not full-screen NDC draws) */
              (s->srcW == (UINT)cfg.uiW && s->srcH == (UINT)cfg.uiH) &&
              (s->srcVideo || !s->srcIsRT || !g_ovlFrame);
    /* plain coloured rectangles in the 2D layout (no texture bound), e.g. the
     * white flash when the intro movie ends: laid out at 1360x768 like the rest,
     * so at 4K it covered only a 1360x768 box in the top-left corner. Only once
     * the game's 1360x768 screens have started: the start-up loading screen
     * (text and blue progress bar) is drawn at the real resolution. */
    if (!pic && g_cb2D && s->srcNone && g_layerSeen) pic = 1;
    for (int i = 0; !pic && g_cb2D && i < cfg.layerCount; i++)
        pic = s->srcW == cfg.layerW[i] && s->srcH == cfg.layerH[i];
    /* the game's 4K 2D overlay buffer (not the swap chain): every 2D element drawn
     * into it (progress bar, message boxes) is laid out for 1360x768 */
    int overlay = 0;   /* v29 rule disabled (had no effect) */
    /* the game's full-screen 4K overlay (progress bar, message boxes) is drawn
     * in 2D mode with a quad sized for the 1360x768 layout -> squeezed into the corner */
    if (!pic && g_cb2D && screen_sized(s->srcW, s->srcH)) {
        pic = 1;
        g_ovlFrame = 1;
    }
    if (g_bbW && s->rtW == g_bbW && s->rtH == g_bbH && s->nvp && s->sx == 1.f && (pic || overlay)) {
        const D3D11_VIEWPORT *v = &s->vp[0];
        on = v->TopLeftX == 0 && v->TopLeftY == 0 && (UINT)v->Width == s->rtW && (UINT)v->Height == s->rtH;
    }
    if (on && s->srcW == (UINT)cfg.uiW && s->srcH == (UINT)cfg.uiH) g_layerSeen = 1;
    if (on) {
        D3D11_VIEWPORT nv = s->vp[0];
        nv.Width  = nv.Width  * nv.Width  / cfg.uiW;
        nv.Height = nv.Height * nv.Height / cfg.uiH;
        ORIG(s_RSSetVP, PFN_RSSetVP, c)(c, 1, &nv);
        if (!s->layerOn && overlay && !pic) {
        }

    } else if (s->layerOn) {
        if (s->nvp) apply_vp(c, s); else ORIG(s_RSSetVP, PFN_RSSetVP, c)(c, 0, NULL);

    }
    s->layerOn = on;
}

/* returns 1 and sets a stretched viewport if this draw is the layer copy */
static int layer_begin(ID3D11DeviceContext *c)
{
    (void)c; return 0;   /* replaced by state-based layer_state(): d3d11 swaps its Draw entries itself */
    if (!cfg.native || !cfg.fixLayer || g_inIggy) return 0;
    CtxState *s = ctx_state(c);
    if (!g_bbW || s->rtW != g_bbW || s->rtH != g_bbH || !s->nvp || s->sx != 1.f) return 0;
    if (s->srcW != (UINT)cfg.uiW || s->srcH != (UINT)cfg.uiH) return 0;
    const D3D11_VIEWPORT *v = &s->vp[0];
    if (v->TopLeftX != 0 || v->TopLeftY != 0 || (UINT)v->Width != s->rtW || (UINT)v->Height != s->rtH) return 0;
    D3D11_VIEWPORT nv = *v;
    nv.Width  = v->Width  * v->Width  / cfg.uiW;
    nv.Height = v->Height * v->Height / cfg.uiH;
    if (nv.Width > 16384.f || nv.Height > 16384.f) return 0;
    ORIG(s_RSSetVP, PFN_RSSetVP, c)(c, 1, &nv);
    return 1;
}
static void layer_end(ID3D11DeviceContext *c)
{
    CtxState *s = ctx_state(c);
    ORIG(s_RSSetVP, PFN_RSSetVP, c)(c, s->nvp, s->vp);
}

typedef void (STDMETHODCALLTYPE *PFN_Draw)(ID3D11DeviceContext*, UINT, UINT);
typedef void (STDMETHODCALLTYPE *PFN_DrawIdx)(ID3D11DeviceContext*, UINT, UINT, INT);
typedef void (STDMETHODCALLTYPE *PFN_DrawInst)(ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
typedef void (STDMETHODCALLTYPE *PFN_DrawIdxInst)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);

/* read back a few vertices (first 8 floats each) of the draw */

static void STDMETHODCALLTYPE H_Draw(ID3D11DeviceContext *This, UINT a, UINT b)
{ int l = layer_begin(This); ORIG(s_Draw, PFN_Draw, This)(This, a, b); if (l) layer_end(This); }
static void STDMETHODCALLTYPE H_DrawIdx(ID3D11DeviceContext *This, UINT a, UINT b, INT c)
{ int l = layer_begin(This); ORIG(s_DrawIdx, PFN_DrawIdx, This)(This, a, b, c); if (l) layer_end(This); }
static void STDMETHODCALLTYPE H_DrawInst(ID3D11DeviceContext *This, UINT a, UINT b, UINT c, UINT d)
{ int l = layer_begin(This); ORIG(s_DrawInst, PFN_DrawInst, This)(This, a, b, c, d); if (l) layer_end(This); }
static void STDMETHODCALLTYPE H_DrawIdxInst(ID3D11DeviceContext *This, UINT a, UINT b, UINT c, INT d, UINT e)
{ int l = layer_begin(This); ORIG(s_DrawIdxInst, PFN_DrawIdxInst, This)(This, a, b, c, d, e); if (l) layer_end(This); }

/* ---- native mode: stretched copy of a 1360x768 picture onto the screen */

#include <d3dcompiler.h>
typedef HRESULT (WINAPI *PFN_D3DCompile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*,
    LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
static ID3D11VertexShader *g_blitVS;
static ID3D11PixelShader *g_blitPS;
static ID3D11SamplerState *g_blitSamp;
static ID3D11Buffer *g_blitCB;
static ID3D11RasterizerState *g_blitRS;
static ID3D11BlendState *g_blitBS;
static ID3D11DepthStencilState *g_blitDS;
static int g_blitState;   /* 0 = not tried, 1 = ready, -1 = failed */

static const char *k_blit =
    "cbuffer C : register(b0) { float4 uvRect; };\n"
    "Texture2D T : register(t0); SamplerState S : register(s0);\n"
    "void vs(uint id : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD0) {\n"
    "  float2 t = float2((id << 1) & 2, id & 2); uv = t;\n"
    "  pos = float4(t * float2(2, -2) + float2(-1, 1), 0, 1); }\n"
    "float4 ps(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {\n"
    "  return T.Sample(S, uvRect.xy + uv * uvRect.zw); }\n";

static int blit_init(ID3D11Device *dev)
{
    if (g_blitState) return g_blitState > 0;
    g_blitState = -1;
    HMODULE m = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!m) m = LoadLibraryW(L"d3dcompiler_43.dll");
    PFN_D3DCompile comp = m ? (PFN_D3DCompile)GetProcAddress(m, "D3DCompile") : NULL;
    if (!comp) {  return 0; }
    ID3DBlob *vb = NULL, *pb = NULL, *err = NULL;
    if (FAILED(comp(k_blit, strlen(k_blit), "blit", NULL, NULL, "vs", "vs_4_0", 0, 0, &vb, &err)) ||
        FAILED(comp(k_blit, strlen(k_blit), "blit", NULL, NULL, "ps", "ps_4_0", 0, 0, &pb, &err))) {

        return 0;
    }
    ID3D11Device_CreateVertexShader(dev, ID3D10Blob_GetBufferPointer(vb), ID3D10Blob_GetBufferSize(vb), NULL, &g_blitVS);
    /* use the original (unhooked) creation so our PS is never patched */
    ORIG(s_CreatePS, PFN_CreatePS, dev)(dev, ID3D10Blob_GetBufferPointer(pb), ID3D10Blob_GetBufferSize(pb), NULL, &g_blitPS);
    D3D11_SAMPLER_DESC sd = {0};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ORIG(s_CreateSampler, PFN_CreateSampler, dev)(dev, &sd, &g_blitSamp);
    D3D11_BUFFER_DESC bd = { 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    ID3D11Device_CreateBuffer(dev, &bd, NULL, &g_blitCB);
    D3D11_RASTERIZER_DESC rd = {0}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11Device_CreateRasterizerState(dev, &rd, &g_blitRS);
    D3D11_BLEND_DESC bld = {0}; bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11Device_CreateBlendState(dev, &bld, &g_blitBS);
    D3D11_DEPTH_STENCIL_DESC dd = {0};
    ID3D11Device_CreateDepthStencilState(dev, &dd, &g_blitDS);
    if (!g_blitVS || !g_blitPS || !g_blitSamp || !g_blitCB || !g_blitRS || !g_blitBS || !g_blitDS) {  return 0; }
    g_blitState = 1;

    return 1;
}

/* Stretch src (box) onto the whole of dst. Saves and restores everything it touches. */
static int blit_stretch(ID3D11DeviceContext *c, ID3D11Resource *dst, ID3D11Resource *src,
    UINT sx0, UINT sy0, UINT sw, UINT sh, UINT srcW, UINT srcH, UINT dw, UINT dh)
{
    ID3D11Device *dev = NULL; ID3D11DeviceContext_GetDevice(c, &dev);
    int ok = blit_init(dev);
    ID3D11RenderTargetView *rtv = NULL; ID3D11ShaderResourceView *srv = NULL;
    if (ok && FAILED(ID3D11Device_CreateRenderTargetView(dev, dst, NULL, &rtv))) ok = 0;
    if (ok && FAILED(ID3D11Device_CreateShaderResourceView(dev, src, NULL, &srv))) ok = 0;
    ID3D11Device_Release(dev);
    if (!ok) { if (rtv) ID3D11RenderTargetView_Release(rtv); if (srv) ID3D11ShaderResourceView_Release(srv); return 0; }

    /* save state */
    ID3D11RenderTargetView *oRTV[8] = {0}; ID3D11DepthStencilView *oDSV = NULL;
    ID3D11DeviceContext_OMGetRenderTargets(c, 8, oRTV, &oDSV);
    ID3D11BlendState *oBS; FLOAT oBF[4]; UINT oSM; ID3D11DeviceContext_OMGetBlendState(c, &oBS, oBF, &oSM);
    ID3D11DepthStencilState *oDS; UINT oSR; ID3D11DeviceContext_OMGetDepthStencilState(c, &oDS, &oSR);
    ID3D11RasterizerState *oRS; ID3D11DeviceContext_RSGetState(c, &oRS);
    CtxState *st = ctx_state(c);
    UINT oNVP = st->nvp; D3D11_VIEWPORT oVP[16]; memcpy(oVP, st->vp, sizeof(oVP)); float osx = st->sx, osy = st->sy;
    ID3D11VertexShader *oVS; ID3D11ClassInstance *ci[1]; UINT nci = 0;
    ID3D11DeviceContext_VSGetShader(c, &oVS, NULL, &nci);
    ID3D11PixelShader *oPS = st->ps;
    ID3D11InputLayout *oIL; ID3D11DeviceContext_IAGetInputLayout(c, &oIL);
    D3D11_PRIMITIVE_TOPOLOGY oTopo; ID3D11DeviceContext_IAGetPrimitiveTopology(c, &oTopo);
    ID3D11ShaderResourceView *oSRV; ID3D11DeviceContext_PSGetShaderResources(c, 0, 1, &oSRV);
    ID3D11SamplerState *oSamp; ID3D11DeviceContext_PSGetSamplers(c, 0, 1, &oSamp);
    ID3D11Buffer *oCB; ID3D11DeviceContext_PSGetConstantBuffers(c, 0, 1, &oCB);
    (void)ci;

    /* draw */
    float uv[4] = { (float)sx0 / srcW, (float)sy0 / srcH, (float)sw / srcW, (float)sh / srcH };
    ORIG(s_UpdSub, PFN_UpdSub, c)(c, (ID3D11Resource*)g_blitCB, 0, NULL, uv, 0, 0);
    ORIG(s_OMSetRT, PFN_OMSetRT, c)(c, 1, &rtv, NULL);
    D3D11_VIEWPORT vp = { 0, 0, (float)dw, (float)dh, 0, 1 };
    ORIG(s_RSSetVP, PFN_RSSetVP, c)(c, 1, &vp);
    ID3D11DeviceContext_RSSetState(c, g_blitRS);
    ID3D11DeviceContext_OMSetBlendState(c, g_blitBS, NULL, 0xffffffff);
    ID3D11DeviceContext_OMSetDepthStencilState(c, g_blitDS, 0);
    ID3D11DeviceContext_IASetInputLayout(c, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(c, g_blitVS, NULL, 0);
    ORIG(s_PSSet, PFN_PSSet, c)(c, g_blitPS, NULL, 0);
    ORIG(s_PSSRV, PFN_PSSRV, c)(c, 0, 1, &srv);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &g_blitSamp);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &g_blitCB);
    ORIG(s_Draw, PFN_Draw, c)(c, 3, 0);

    /* restore */
    ID3D11ShaderResourceView *nul = NULL;
    ORIG(s_PSSRV, PFN_PSSRV, c)(c, 0, 1, oSRV ? &oSRV : &nul);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &oSamp);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &oCB);
    ORIG(s_PSSet, PFN_PSSet, c)(c, oPS, NULL, 0);
    ID3D11DeviceContext_VSSetShader(c, oVS, NULL, 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, oTopo);
    ID3D11DeviceContext_IASetInputLayout(c, oIL);
    ID3D11DeviceContext_OMSetDepthStencilState(c, oDS, oSR);
    ID3D11DeviceContext_OMSetBlendState(c, oBS, oBF, oSM);
    ID3D11DeviceContext_RSSetState(c, oRS);
    UINT n = 0; while (n < 8 && oRTV[n]) n++;
    ORIG(s_OMSetRT, PFN_OMSetRT, c)(c, n, oRTV, oDSV);
    st->nvp = oNVP; memcpy(st->vp, oVP, sizeof(oVP)); st->sx = osx; st->sy = osy;
    if (oNVP) apply_vp(c, st);
    for (UINT i = 0; i < 8; i++) if (oRTV[i]) ID3D11RenderTargetView_Release(oRTV[i]);
    if (oDSV) ID3D11DepthStencilView_Release(oDSV);
    if (oBS) ID3D11BlendState_Release(oBS);
    if (oDS) ID3D11DepthStencilState_Release(oDS);
    if (oRS) ID3D11RasterizerState_Release(oRS);
    if (oVS) ID3D11VertexShader_Release(oVS);
    if (oIL) ID3D11InputLayout_Release(oIL);
    if (oSRV) ID3D11ShaderResourceView_Release(oSRV);
    if (oSamp) ID3D11SamplerState_Release(oSamp);
    if (oCB) ID3D11Buffer_Release(oCB);
    ID3D11RenderTargetView_Release(rtv);
    ID3D11ShaderResourceView_Release(srv);
    return 1;
}

static int tex_size(ID3D11Resource *r, UINT *w, UINT *h, UINT *bind)
{
    D3D11_RESOURCE_DIMENSION dim;
    if (!r) return 0;
    ID3D11Resource_GetType(r, &dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) return 0;
    D3D11_TEXTURE2D_DESC d; ID3D11Texture2D_GetDesc((ID3D11Texture2D*)r, &d);
    *w = d.Width; *h = d.Height; *bind = d.BindFlags;
    return d.SampleDesc.Count == 1;
}

static int native_copy(ID3D11DeviceContext *c, ID3D11Resource *dst, ID3D11Resource *src,
    UINT dx, UINT dy, const D3D11_BOX *box, const char *how)
{
    UINT dw, dh, db, sw, sh, sb;
    if (!tex_size(dst, &dw, &dh, &db) || !tex_size(src, &sw, &sh, &sb)) return 0;
    UINT bx = box ? box->left : 0, by = box ? box->top : 0;
    UINT bw = box ? box->right - box->left : sw, bh = box ? box->bottom - box->top : sh;
    int toScreen = g_bbW && dw == g_bbW && dh == g_bbH;
    if (!toScreen || !cfg.fixLayer) return 0;
    if (dx != 0 || dy != 0 || bw > (UINT)cfg.uiW + 8 || bh > (UINT)cfg.uiH + 8 || bw < (UINT)cfg.uiW / 2) return 0;
    if (!(sb & D3D11_BIND_SHADER_RESOURCE) || !(db & D3D11_BIND_RENDER_TARGET)) return 0;
    if (!blit_stretch(c, dst, src, bx, by, bw, bh, sw, sh, dw, dh)) return 0;
    return 1;
}

static void hook_device(ID3D11Device *dev, ID3D11DeviceContext *ctx);

/* The game records most of its rendering on deferred contexts (own vtable). */
typedef HRESULT (STDMETHODCALLTYPE *PFN_CreateDeferred)(ID3D11Device*, UINT, ID3D11DeviceContext**);
static HRESULT STDMETHODCALLTYPE H_CreateDeferred(ID3D11Device *This, UINT fl, ID3D11DeviceContext **out)
{
    HRESULT hr = ORIG(s_CreateDeferred, PFN_CreateDeferred, This)(This, fl, out);
    if (SUCCEEDED(hr) && out && *out) {
        hook_device(NULL, *out);
    }
    return hr;
}

typedef void (STDMETHODCALLTYPE *PFN_ExecCL)(ID3D11DeviceContext*, ID3D11CommandList*, BOOL);
static void STDMETHODCALLTYPE H_ExecCL(ID3D11DeviceContext *This, ID3D11CommandList *cl, BOOL restore)
{

    ORIG(s_ExecCL, PFN_ExecCL, This)(This, cl, restore);
}

static void hook_device(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
    if (!cfg.enabled) return;
    if (dev) slot_install(&s_CreateDeferred, dev, VIDX(ID3D11DeviceVtbl, CreateDeferredContext), (void*)H_CreateDeferred);
    if (ctx) slot_install(&s_ExecCL, ctx, VIDX(ID3D11DeviceContextVtbl, ExecuteCommandList), (void*)H_ExecCL);
    if (dev && ctx && !g_imm) g_imm = ctx;
    if (dev) slot_install(&s_CreateSampler, dev, VIDX(ID3D11DeviceVtbl, CreateSamplerState), (void*)H_CreateSampler);
    if (dev) slot_install(&s_CreatePS, dev, VIDX(ID3D11DeviceVtbl, CreatePixelShader), (void*)H_CreatePS);
    if (ctx) {
        slot_install(&s_PSSet, ctx, VIDX(ID3D11DeviceContextVtbl, PSSetShader), (void*)H_PSSet);
        slot_install(&s_PSGet, ctx, VIDX(ID3D11DeviceContextVtbl, PSGetShader), (void*)H_PSGet);
    }
    if (dev) slot_install(&s_CreateTexture2D, dev, VIDX(ID3D11DeviceVtbl, CreateTexture2D), (void*)H_CreateTexture2D);
    if (ctx) {
        slot_install(&s_OMSetRT,    ctx, VIDX(ID3D11DeviceContextVtbl, OMSetRenderTargets), (void*)H_OMSetRT);
        slot_install(&s_OMSetRTUAV, ctx, VIDX(ID3D11DeviceContextVtbl, OMSetRenderTargetsAndUnorderedAccessViews), (void*)H_OMSetRTUAV);
        slot_install(&s_RSSetVP,    ctx, VIDX(ID3D11DeviceContextVtbl, RSSetViewports), (void*)H_RSSetVP);
        slot_install(&s_RSSetSC,    ctx, VIDX(ID3D11DeviceContextVtbl, RSSetScissorRects), (void*)H_RSSetSC);
        slot_install(&s_RSGetVP,    ctx, VIDX(ID3D11DeviceContextVtbl, RSGetViewports), (void*)H_RSGetVP);
        slot_install(&s_RSGetSC,    ctx, VIDX(ID3D11DeviceContextVtbl, RSGetScissorRects), (void*)H_RSGetSC);
        slot_install(&s_CopySub,    ctx, VIDX(ID3D11DeviceContextVtbl, CopySubresourceRegion), (void*)H_CopySub);
        slot_install(&s_Map,        ctx, VIDX(ID3D11DeviceContextVtbl, Map), (void*)H_Map);
        slot_install(&s_PSSRV,      ctx, VIDX(ID3D11DeviceContextVtbl, PSSetShaderResources), (void*)H_PSSRV);
        slot_install(&s_Draw,       ctx, VIDX(ID3D11DeviceContextVtbl, Draw), (void*)H_Draw);
        slot_install(&s_DrawIdx,    ctx, VIDX(ID3D11DeviceContextVtbl, DrawIndexed), (void*)H_DrawIdx);
        slot_install(&s_DrawInst,   ctx, VIDX(ID3D11DeviceContextVtbl, DrawInstanced), (void*)H_DrawInst);
        slot_install(&s_DrawIdxInst, ctx, VIDX(ID3D11DeviceContextVtbl, DrawIndexedInstanced), (void*)H_DrawIdxInst);
        slot_install(&s_Unmap,      ctx, VIDX(ID3D11DeviceContextVtbl, Unmap), (void*)H_Unmap);
        slot_install(&s_UpdSub,     ctx, VIDX(ID3D11DeviceContextVtbl, UpdateSubresource), (void*)H_UpdSub);
        slot_install(&s_ClearDSV,   ctx, VIDX(ID3D11DeviceContextVtbl, ClearDepthStencilView), (void*)H_ClearDSV);
        slot_install(&s_ClearState, ctx, VIDX(ID3D11DeviceContextVtbl, ClearState), (void*)H_ClearState);
    }
}

/* ---- swap chain */

typedef HRESULT (STDMETHODCALLTYPE *PFN_SCGetBuffer)(IDXGISwapChain*, UINT, REFIID, void**);
static HRESULT STDMETHODCALLTYPE H_SCGetBuffer(IDXGISwapChain *This, UINT i, REFIID riid, void **pp)
{
    HRESULT hr = ORIG(s_SCGetBuffer, PFN_SCGetBuffer, This)(This, i, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && cfg.native) {
        ID3D11Texture2D *tex = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface((IUnknown*)*pp, &IID_ID3D11Texture2D, (void**)&tex)) && tex) {
            D3D11_TEXTURE2D_DESC d; ID3D11Texture2D_GetDesc(tex, &d);
            g_bbW = d.Width; g_bbH = d.Height;
            DWORD one = 1; ID3D11Texture2D_SetPrivateData(tex, &BB_GUID, sizeof(one), &one);
            ID3D11Texture2D_Release(tex);
        }
    }
    if (SUCCEEDED(hr) && pp && *pp && g_active) {
        ID3D11Texture2D *tex = NULL;
        if (SUCCEEDED(IUnknown_QueryInterface((IUnknown*)*pp, &IID_ID3D11Texture2D, (void**)&tex)) && tex) {
            ScaleTag t;
            if (!get_tag((ID3D11Resource*)tex, &t)) {
                tag_texture(tex, g_baseW, g_baseH, g_physW, g_physH);

            }
            ID3D11Texture2D_Release(tex);
        }
    }
    return hr;
}

typedef HRESULT (STDMETHODCALLTYPE *PFN_SCGetDesc)(IDXGISwapChain*, DXGI_SWAP_CHAIN_DESC*);
static HRESULT STDMETHODCALLTYPE H_SCGetDesc(IDXGISwapChain *This, DXGI_SWAP_CHAIN_DESC *d)
{
    HRESULT hr = ORIG(s_SCGetDesc, PFN_SCGetDesc, This)(This, d);
    if (SUCCEEDED(hr) && d && g_active) { d->BufferDesc.Width = g_baseW; d->BufferDesc.Height = g_baseH; }
    return hr;
}

typedef HRESULT (STDMETHODCALLTYPE *PFN_SCResizeBuffers)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
static void make_borderless(HWND hwnd);
static void keep_borderless(IDXGISwapChain *sc_)
{
    BOOL fs = FALSE;
    if (!cfg.borderless || !g_hwnd) return;
    IDXGISwapChain_GetFullscreenState(sc_, &fs, NULL);
    if (!fs) make_borderless(g_hwnd);
}

static HRESULT STDMETHODCALLTYPE H_SCResizeBuffers(IDXGISwapChain *This, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl)
{
    if (g_active) {
        /* 0x0 or the real size: the game means "same as before" */
        if (w && h && !(w == g_physW && h == g_physH)) {
            g_baseW = w; g_baseH = h;
            g_physW = sc(w, g_sx); g_physH = sc(h, g_sy);
        }

        w = g_physW; h = g_physH;
    }
    return ORIG(s_SCResizeBuffers, PFN_SCResizeBuffers, This)(This, n, w, h, f, fl);
}

typedef HRESULT (STDMETHODCALLTYPE *PFN_SCResizeTarget)(IDXGISwapChain*, const DXGI_MODE_DESC*);
static HRESULT STDMETHODCALLTYPE H_SCResizeTarget(IDXGISwapChain *This, const DXGI_MODE_DESC *m)
{
    DXGI_MODE_DESC nm;
    if (g_active && m && m->Width && m->Height) {
        nm = *m;
        nm.Width = g_physW; nm.Height = g_physH;

        m = &nm;
    }
    HRESULT hr = ORIG(s_SCResizeTarget, PFN_SCResizeTarget, This)(This, m);
    if (g_active || cfg.native) keep_borderless(This);
    return hr;
}

typedef HRESULT (STDMETHODCALLTYPE *PFN_SCPresent)(IDXGISwapChain*, UINT, UINT);
static HRESULT STDMETHODCALLTYPE H_SCPresent(IDXGISwapChain *This, UINT sync, UINT flags)
{
    static int frame;
    frame++;
    g_ovlFrame = 0;
    if (cfg.native && (frame < 10 || (frame % 300) == 0)) {
        ID3D11Texture2D *pb = NULL;
        if (SUCCEEDED(ORIG(s_SCGetBuffer, PFN_SCGetBuffer, This)(This, 0, &IID_ID3D11Texture2D, (void**)&pb)) && pb) {
            DWORD one = 1; D3D11_TEXTURE2D_DESC pd;
            ID3D11Texture2D_SetPrivateData(pb, &BB_GUID, sizeof(one), &one);
            ID3D11Texture2D_GetDesc(pb, &pd);
            if (pd.Width != g_bbW || pd.Height != g_bbH) { g_bbW = pd.Width; g_bbH = pd.Height;  }
            ID3D11Texture2D_Release(pb);
        }
    }
    if (g_imm && (frame < 600 || (frame % 60) == 0)) {
        #define RC(slot, m, fn) slot_recheck(&slot, g_imm, VIDX(ID3D11DeviceContextVtbl, m), (void*)fn, #m)
        RC(s_RSSetVP, RSSetViewports, H_RSSetVP); RC(s_OMSetRT, OMSetRenderTargets, H_OMSetRT);
        RC(s_PSSRV, PSSetShaderResources, H_PSSRV); RC(s_PSSet, PSSetShader, H_PSSet);
        RC(s_Map, Map, H_Map); RC(s_Unmap, Unmap, H_Unmap);
        RC(s_ClearDSV, ClearDepthStencilView, H_ClearDSV);
        #undef RC
    }
    return ORIG(s_SCPresent, PFN_SCPresent, This)(This, sync, flags);
}

static void hook_swapchain(IDXGISwapChain *sc_)
{
    slot_install(&s_SCPresent,       sc_, VIDX(IDXGISwapChainVtbl, Present), (void*)H_SCPresent);
    slot_install(&s_SCGetBuffer,     sc_, VIDX(IDXGISwapChainVtbl, GetBuffer), (void*)H_SCGetBuffer);
    slot_install(&s_SCGetDesc,       sc_, VIDX(IDXGISwapChainVtbl, GetDesc), (void*)H_SCGetDesc);
    slot_install(&s_SCResizeBuffers, sc_, VIDX(IDXGISwapChainVtbl, ResizeBuffers), (void*)H_SCResizeBuffers);
    slot_install(&s_SCResizeTarget,  sc_, VIDX(IDXGISwapChainVtbl, ResizeTarget), (void*)H_SCResizeTarget);
}

/* Borderless full-monitor window, enforced: the game / TeknoParrot resize the
 * window after we set it (to 640x480 or 1360x768), so the window procedure is
 * subclassed and every later move/resize/style change is overridden. */
static WNDPROC g_oldProc;
static RECT g_monRect;

static LRESULT CALLBACK BorderlessProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_WINDOWPOSCHANGING && l) {
        WINDOWPOS *wp = (WINDOWPOS*)l;
        if (!IsIconic(h)) {
            int cx = g_monRect.right - g_monRect.left, cy = g_monRect.bottom - g_monRect.top;
            if (((wp->flags & SWP_NOSIZE) == 0 && (wp->cx != cx || wp->cy != cy)) ||
                ((wp->flags & SWP_NOMOVE) == 0 && (wp->x != g_monRect.left || wp->y != g_monRect.top))) {
            }
            wp->x = g_monRect.left; wp->y = g_monRect.top; wp->cx = cx; wp->cy = cy;
            wp->flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
        }
    } else if (m == WM_STYLECHANGING && l) {
        STYLESTRUCT *ss = (STYLESTRUCT*)l;
        if (w == (WPARAM)GWL_STYLE)
            ss->styleNew = (ss->styleNew & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX |
                            WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME)) | WS_POPUP;
        else if (w == (WPARAM)GWL_EXSTYLE)
            ss->styleNew &= ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE);
    } else if (m == WM_NCCALCSIZE && w) {
        return 0;   /* whole window is client area: no frame, ever */
    }
    return IsWindowUnicode(h) ? CallWindowProcW(g_oldProc, h, m, w, l) : CallWindowProcA(g_oldProc, h, m, w, l);
}

static void make_borderless(HWND hwnd)
{
    static volatile LONG busy;
    if (!hwnd || InterlockedExchange(&busy, 1)) return;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    g_monRect = mi.rcMonitor;
    if (!g_oldProc) {
        g_oldProc = IsWindowUnicode(hwnd)
            ? (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)BorderlessProc)
            : (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)BorderlessProc);

    }
    SetWindowLongW(hwnd, GWL_STYLE, (GetWindowLongW(hwnd, GWL_STYLE) & ~(WS_CAPTION | WS_THICKFRAME |
        WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_BORDER | WS_DLGFRAME)) | WS_POPUP | WS_VISIBLE);
    SetWindowLongW(hwnd, GWL_EXSTYLE, GetWindowLongW(hwnd, GWL_EXSTYLE) &
        ~(WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE));
    SetWindowPos(hwnd, HWND_TOP, g_monRect.left, g_monRect.top,
        g_monRect.right - g_monRect.left, g_monRect.bottom - g_monRect.top,
        SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    busy = 0;
}

/* ---- factory */

typedef HRESULT (STDMETHODCALLTYPE *PFN_FacCreateSwapChain)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
static HRESULT STDMETHODCALLTYPE H_FacCreateSwapChain(IDXGIFactory *This, IUnknown *dev,
    DXGI_SWAP_CHAIN_DESC *d, IDXGISwapChain **out)
{
    PFN_FacCreateSwapChain orig = ORIG(s_FacCreateSwapChain, PFN_FacCreateSwapChain, This);
    if (!cfg.enabled || !d) return orig(This, dev, d, out);

    DXGI_SWAP_CHAIN_DESC nd = *d;
    UINT lw = d->BufferDesc.Width, lh = d->BufferDesc.Height;
    if (!lw || !lh) {
        RECT rc; GetClientRect(d->OutputWindow, &rc);
        lw = rc.right - rc.left; lh = rc.bottom - rc.top;
    }
    UINT tw = cfg.width, th = cfg.height;
    if (!tw || !th) {
        MONITORINFO mi = { sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(d->OutputWindow, MONITOR_DEFAULTTOPRIMARY), &mi);
        tw = mi.rcMonitor.right - mi.rcMonitor.left;
        th = mi.rcMonitor.bottom - mi.rcMonitor.top;
    }

    if (cfg.native) {
        HRESULT hn = orig(This, dev, d, out);
        if (SUCCEEDED(hn)) {
            g_hwnd = d->OutputWindow;
            g_bbW = lw; g_bbH = lh;
            g_gameW = lw; g_gameH = lh;
            if (out && *out) hook_swapchain(*out);
            if (cfg.borderless && d->Windowed) make_borderless(d->OutputWindow);
        }
        return hn;
    }
    if (!lw || !lh || (tw == lw && th == lh)) return orig(This, dev, d, out);

    g_baseW = lw; g_baseH = lh;
    g_physW = tw; g_physH = th;
    g_sx = (float)tw / lw; g_sy = (float)th / lh;
    nd.BufferDesc.Width = tw; nd.BufferDesc.Height = th;

    HRESULT hr = orig(This, dev, &nd, out);
    if (FAILED(hr)) {

        return orig(This, dev, d, out);
    }
    g_hwnd = d->OutputWindow;
    g_active = 1;

    if (out && *out) hook_swapchain(*out);
    if (cfg.borderless && d->Windowed) make_borderless(d->OutputWindow);
    return hr;
}

static void hook_factory(IUnknown *fac)
{
    if (cfg.enabled && fac)
        slot_install(&s_FacCreateSwapChain, fac, VIDX(IDXGIFactoryVtbl, CreateSwapChain), (void*)H_FacCreateSwapChain);
}

static IDXGIFactory *factory_of(ID3D11Device *dev)
{
    IDXGIDevice *dd = NULL; IDXGIAdapter *ad = NULL; IDXGIFactory *f = NULL;
    if (SUCCEEDED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void**)&dd))) {
        if (SUCCEEDED(IDXGIDevice_GetAdapter(dd, &ad))) {
            IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory, (void**)&f);
            IDXGIAdapter_Release(ad);
        }
        IDXGIDevice_Release(dd);
    }
    return f;
}

/* ------------------------------------------------------- exported entries */

HRESULT WINAPI Proxy_D3D11CreateDevice(IDXGIAdapter *ad, D3D_DRIVER_TYPE dt, HMODULE sw, UINT fl,
    const D3D_FEATURE_LEVEL *fls, UINT nfl, UINT sdk, ID3D11Device **ppDev, D3D_FEATURE_LEVEL *pFl,
    ID3D11DeviceContext **ppCtx)
{
    if (!real_CreateDevice) return E_FAIL;
    HRESULT hr = real_CreateDevice(ad, dt, sw, fl, fls, nfl, sdk, ppDev, pFl, ppCtx);
    if (SUCCEEDED(hr) && ppDev && *ppDev) {
        ID3D11DeviceContext *c = NULL;
        ID3D11Device_GetImmediateContext(*ppDev, &c);
        hook_device(*ppDev, c);
        if (c) ID3D11DeviceContext_Release(c);
    }
    return hr;
}

HRESULT WINAPI Proxy_D3D11CreateDeviceAndSwapChain(IDXGIAdapter *ad, D3D_DRIVER_TYPE dt, HMODULE sw, UINT fl,
    const D3D_FEATURE_LEVEL *fls, UINT nfl, UINT sdk, const DXGI_SWAP_CHAIN_DESC *scd,
    IDXGISwapChain **ppSC, ID3D11Device **ppDev, D3D_FEATURE_LEVEL *pFl, ID3D11DeviceContext **ppCtx)
{
    ID3D11Device *dev = NULL;
    ID3D11DeviceContext *ctx = NULL;
    if (ppSC) *ppSC = NULL;
    if (ppDev) *ppDev = NULL;
    if (ppCtx) *ppCtx = NULL;

    HRESULT hr = Proxy_D3D11CreateDevice(ad, dt, sw, fl, fls, nfl, sdk, &dev, pFl, &ctx);

    if (FAILED(hr)) return hr;

    if (scd && ppSC) {
        IDXGIFactory *f = factory_of(dev);
        if (!f) { hr = E_FAIL; goto fail; }
        hook_factory((IUnknown*)f);
        DXGI_SWAP_CHAIN_DESC d = *scd;
        hr = IDXGIFactory_CreateSwapChain(f, (IUnknown*)dev, &d, ppSC);
        IDXGIFactory_Release(f);
        if (FAILED(hr)) {  goto fail; }
    }
    if (ppDev) *ppDev = dev; else ID3D11Device_Release(dev);
    if (ppCtx) *ppCtx = ctx; else ID3D11DeviceContext_Release(ctx);
    return hr;
fail:
    if (ctx) ID3D11DeviceContext_Release(ctx);
    if (dev) ID3D11Device_Release(dev);
    return hr;
}

/* ------------------------------------- IAT hook for the game's own factory */

typedef HRESULT (WINAPI *PFN_CreateFactory)(REFIID, void**);
static PFN_CreateFactory real_CreateDXGIFactory, real_CreateDXGIFactory1;

static HRESULT WINAPI H_CreateDXGIFactory(REFIID r, void **pp)
{
    HRESULT hr = real_CreateDXGIFactory(r, pp);
    if (SUCCEEDED(hr) && pp) hook_factory((IUnknown*)*pp);
    return hr;
}
static HRESULT WINAPI H_CreateDXGIFactory1(REFIID r, void **pp)
{
    HRESULT hr = real_CreateDXGIFactory1(r, pp);
    if (SUCCEEDED(hr) && pp) hook_factory((IUnknown*)*pp);
    return hr;
}

/* ------------------------- window / screen size lies for the game module */

/* If the game sees the real (scaled) size, give it the logical one. */
static void unscale_size(LONG *w, LONG *h)
{
    if (!g_active) return;
    if ((UINT)*w == g_physW && (UINT)*h == g_physH) { *w = g_baseW; *h = g_baseH; }
}

typedef BOOL (WINAPI *PFN_GetRect)(HWND, LPRECT);
static PFN_GetRect real_GetClientRect, real_GetWindowRect;

/* Native mode at the game's stock resolution (1360x768): the window is kept
 * borderless at monitor size, but the game sizes some surfaces from the window
 * (the Gordon/briefing overlay became 3840x2160 while drawn in a 1360x768
 * layout). Report the game's own size, exactly as with a stock window. */
static int stock_res_mode(HWND hwnd)
{
    return cfg.native && hwnd && hwnd == g_hwnd && g_gameW && g_gameH &&
           g_gameW <= (UINT)cfg.uiW && g_gameH <= (UINT)cfg.uiH;
}

static BOOL WINAPI H_GetClientRect(HWND hwnd, LPRECT r)
{
    BOOL ok = real_GetClientRect(hwnd, r);
    if (ok && r && stock_res_mode(hwnd)) {
        r->left = r->top = 0; r->right = g_gameW; r->bottom = g_gameH;
        return ok;
    }
    if (ok && r && g_active && hwnd == g_hwnd) {
        LONG w = r->right - r->left, h = r->bottom - r->top;
        unscale_size(&w, &h);
        r->right = r->left + w; r->bottom = r->top + h;
    }
    return ok;
}

static BOOL WINAPI H_GetWindowRect(HWND hwnd, LPRECT r)
{
    BOOL ok = real_GetWindowRect(hwnd, r);
    if (ok && r && stock_res_mode(hwnd)) { r->right = r->left + g_gameW; r->bottom = r->top + g_gameH; return ok; }
    if (ok && r && g_active && (hwnd == g_hwnd || hwnd == GetDesktopWindow())) {
        LONG w = r->right - r->left, h = r->bottom - r->top;
        unscale_size(&w, &h);
        r->right = r->left + w; r->bottom = r->top + h;
    }
    return ok;
}

typedef int (WINAPI *PFN_GetSystemMetrics)(int);
static PFN_GetSystemMetrics real_GetSystemMetrics;
static int WINAPI H_GetSystemMetrics(int i)
{
    int v = real_GetSystemMetrics(i);
    if (g_active) {
        if ((i == SM_CXSCREEN || i == SM_CXFULLSCREEN || i == SM_CXVIRTUALSCREEN || i == SM_CXMAXIMIZED) && (UINT)v == g_physW) v = g_baseW;
        if ((i == SM_CYSCREEN || i == SM_CYVIRTUALSCREEN) && (UINT)v == g_physH) v = g_baseH;
    }
    return v;
}

typedef BOOL (WINAPI *PFN_GetMonitorInfoW)(HMONITOR, LPMONITORINFO);
static PFN_GetMonitorInfoW real_GetMonitorInfoW;
static BOOL WINAPI H_GetMonitorInfoW(HMONITOR m, LPMONITORINFO mi)
{
    BOOL ok = real_GetMonitorInfoW(m, mi);
    if (ok && mi && g_active) {
        LONG w = mi->rcMonitor.right - mi->rcMonitor.left, h = mi->rcMonitor.bottom - mi->rcMonitor.top;
        unscale_size(&w, &h);
        mi->rcMonitor.right = mi->rcMonitor.left + w; mi->rcMonitor.bottom = mi->rcMonitor.top + h;
        w = mi->rcWork.right - mi->rcWork.left; h = mi->rcWork.bottom - mi->rcWork.top;
        unscale_size(&w, &h);
        mi->rcWork.right = mi->rcWork.left + w; mi->rcWork.bottom = mi->rcWork.top + h;
    }
    return ok;
}

typedef int (WINAPI *PFN_GetDeviceCaps)(HDC, int);
static PFN_GetDeviceCaps real_GetDeviceCaps;
static int WINAPI H_GetDeviceCaps(HDC dc, int i)
{
    int v = real_GetDeviceCaps(dc, i);
    if (g_active) {
        if (i == HORZRES && (UINT)v == g_physW) v = g_baseW;
        if (i == VERTRES && (UINT)v == g_physH) v = g_baseH;
    }
    return v;
}

/* ---- native mode: Iggy UI stretch + command line */


typedef void (__stdcall *PFN_IggySetSize)(void*, int, int);
typedef void (__stdcall *PFN_IggyDraw)(void*);
static PFN_IggySetSize real_IggySetSize;
static PFN_IggyDraw real_IggyDraw;
/* Per Iggy player: the size the game asked for, the size currently set, and
 * whether its last draw went to a screen-sized target. Players that draw straight
 * onto the screen get the real screen size, so Iggy lays them out natively at 4K. */
static struct { void *pl; int reqW, reqH, curW, curH, toScreen; } g_ig[64];

static int ig_find(void *pl)
{
    int freeI = -1;
    for (int i = 0; i < 64; i++) { if (g_ig[i].pl == pl) return i; if (!g_ig[i].pl && freeI < 0) freeI = i; }
    if (freeI >= 0) { g_ig[freeI].pl = pl; g_ig[freeI].reqW = g_ig[freeI].reqH = g_ig[freeI].curW = g_ig[freeI].curH = 0; g_ig[freeI].toScreen = 0; }
    return freeI;
}

static void __stdcall H_IggySetSize(void *pl, int w, int h)
{
    int i = ig_find(pl);
    if (i >= 0) { g_ig[i].reqW = w; g_ig[i].reqH = h; g_ig[i].curW = w; g_ig[i].curH = h; }
    if (w > 0 && h > 0 && ((UINT)w != g_iggyW || (UINT)h != g_iggyH)) {

        if ((UINT)w * h >= g_iggyW * g_iggyH) { g_iggyW = w; g_iggyH = h; }
    }
    real_IggySetSize(pl, w, h);
}

static void __stdcall H_IggyDraw(void *pl)
{
    if (!cfg.native) { real_IggyDraw(pl); return; }
    int i = ig_find(pl);
    if (0 && i >= 0 && g_bbW && g_ig[i].reqW == cfg.uiW && g_ig[i].reqH == cfg.uiH) {   /* v30 idea, disabled */
        int wantW = g_ig[i].toScreen ? (int)g_bbW : g_ig[i].reqW;
        int wantH = g_ig[i].toScreen ? (int)g_bbH : g_ig[i].reqH;
        if (wantW != g_ig[i].curW || wantH != g_ig[i].curH) {
            real_IggySetSize(pl, wantW, wantH);
            g_ig[i].curW = wantW; g_ig[i].curH = wantH;
        }
    }
    g_igRtW = g_igRtH = 0;
    InterlockedIncrement(&g_inIggy);

    real_IggyDraw(pl);
    InterlockedDecrement(&g_inIggy);
    if (g_imm) { CtxState *cs = ctx_state(g_imm); cs->srcW = cs->srcH = 0; cs->srcFmt = 0; cs->srcVideo = 0; cs->srcIsRT = 0; cs->srcNone = 0; }

    if (i >= 0 && g_igRtW) g_ig[i].toScreen = (g_igRtW == g_bbW && g_igRtH == g_bbH);
}

/* The game passes values to Iggy movies (ActionScript) through
 * IggyPlayerCallFunctionRS(player, result, name, numargs, args). In native mode
 * screen-size numbers (3840 / 2160 / 2147) would make the 1360x768 movies place
 * things off-stage (e.g. "PRESS GAS TO START"): give them the 1360x768 values. */
typedef int (__stdcall *PFN_IggyCall)(void*, void*, int, int, void*);
static PFN_IggyCall real_IggyCall;
static int __stdcall H_IggyCall(void *pl, void *res, int name, int nargs, void *args)
{
    if (0 && cfg.native && args && nargs > 0 && nargs < 64 && g_bbW && g_bbH) {
        /* IggyDataValue entries hold numbers as doubles; scan the argument block */
        double *d = (double*)args;
        int n = nargs * 4;                       /* generous: up to 32 bytes per value */
        for (int k = 0; k < n; k++) {
            double v = d[k], nv = v;
            if (v == (double)g_bbW || v == 3840.0) nv = cfg.uiW;
            else if (v == (double)g_bbH || v == 2160.0 || v == 2147.0) nv = cfg.uiH;
            if (nv != v) {
                d[k] = nv;
            }
        }
    }
    return real_IggyCall(pl, res, name, nargs, args);
}

static char g_cmdA[8192];
static wchar_t g_cmdW[8192];
static LPSTR (WINAPI *real_GetCommandLineA)(void);
static LPWSTR (WINAPI *real_GetCommandLineW)(void);
static LPSTR WINAPI H_GetCommandLineA(void) { return g_cmdA[0] ? g_cmdA : real_GetCommandLineA(); }
static LPWSTR WINAPI H_GetCommandLineW(void) { return g_cmdW[0] ? g_cmdW : real_GetCommandLineW(); }

static void build_cmdline(void)
{
    /* disabled: the resolution comes from ZeusConfig.txt, and an extra -res on the
     * command line made parts of the UI (subtitles, video boxes) use the wrong size */
    return;
    if (!cfg.native) return;
    UINT w = cfg.width, h = cfg.height;
    if (!w || !h) { w = GetSystemMetrics(SM_CXSCREEN); h = GetSystemMetrics(SM_CYSCREEN); }
    const char *a = GetCommandLineA();
    const wchar_t *wl = GetCommandLineW();
    if (strstr(a, "-res ") || strstr(a, "-VidRes ") || strstr(a, "-r ")) {  return; }
    snprintf(g_cmdA, sizeof(g_cmdA), "%s -res %ux%u", a, w, h);
    swprintf(g_cmdW, 8192, L"%ls -res %ux%u", wl, w, h);

}

typedef struct { const char *dll, *fn; void *hook; void **real; } ImpHook;
static ImpHook g_imp[] = {
    { "dxgi.dll",   "CreateDXGIFactory1", (void*)H_CreateDXGIFactory1, (void**)&real_CreateDXGIFactory1 },
    { "kernel32.dll", "GetCommandLineA",  (void*)H_GetCommandLineA,    (void**)&real_GetCommandLineA },
    { "kernel32.dll", "GetCommandLineW",  (void*)H_GetCommandLineW,    (void**)&real_GetCommandLineW },
    { "iggy_w32.dll", "_IggyPlayerSetDisplaySize@12", (void*)H_IggySetSize, (void**)&real_IggySetSize },
    { "iggy_w32.dll", "_IggyPlayerDraw@4", (void*)H_IggyDraw,       (void**)&real_IggyDraw },
    { "iggy_w32.dll", "_IggyPlayerCallFunctionRS@20", (void*)H_IggyCall, (void**)&real_IggyCall },
    { "dxgi.dll",   "CreateDXGIFactory",  (void*)H_CreateDXGIFactory,  (void**)&real_CreateDXGIFactory },
    { "user32.dll", "GetClientRect",      (void*)H_GetClientRect,      (void**)&real_GetClientRect },
    { "user32.dll", "GetWindowRect",      (void*)H_GetWindowRect,      (void**)&real_GetWindowRect },
    { "user32.dll", "GetSystemMetrics",   (void*)H_GetSystemMetrics,   (void**)&real_GetSystemMetrics },
    { "user32.dll", "GetMonitorInfoW",    (void*)H_GetMonitorInfoW,    (void**)&real_GetMonitorInfoW },
    { "gdi32.dll",  "GetDeviceCaps",      (void*)H_GetDeviceCaps,      (void**)&real_GetDeviceCaps },
};

/* The game's import table has no name list (OriginalFirstThunk == 0), so
 * after loading it only holds addresses: match on the resolved address. */
static int patch_module(HMODULE mod)
{
    BYTE *base = (BYTE*)mod;
    int count = 0;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    for (size_t k = 0; k < sizeof(g_imp) / sizeof(g_imp[0]); k++) {
        HMODULE m = GetModuleHandleA(g_imp[k].dll);
        void *target = m ? (void*)GetProcAddress(m, g_imp[k].fn) : NULL;
        if (!target) {  continue; }
        for (IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++) {
            if (lstrcmpiA((char*)(base + imp->Name), g_imp[k].dll)) continue;
            for (IMAGE_THUNK_DATA *iat = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk); iat->u1.Function; iat++) {
                if ((void*)iat->u1.Function != target) continue;
                if (!*g_imp[k].real) *g_imp[k].real = target;
                DWORD old;
                if (VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) {
                    iat->u1.Function = (ULONG_PTR)g_imp[k].hook;
                    VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
                    count++;
                }
            }
        }

    }
    return count;
}

/* ---- GDraw render-target budget
 * The game gives Iggy's renderer (GDraw) 25 MB for its offscreen surfaces,
 * which it needs for text/graphics with glow, shadow or blur effects.
 * Each surface is screen-sized: 4 MB at 1360x768, 33 MB at 3840x2160, so at
 * 4K not even one fits and every effect-styled menu element is skipped
 * ("PRESS GAS TO START"). Raise the budget to 320 MB. */
static void patch_bytes(void *addr, const void *expect, const void *repl, size_t n, const char *what)
{
    if (memcmp(addr, expect, n) != 0) {  return; }
    DWORD old;
    if (VirtualProtect(addr, n, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(addr, repl, n);
        VirtualProtect(addr, n, old, &old);
        FlushInstructionCache(GetCurrentProcess(), addr, n);

    }
}
/* GDraw's "view size" (Iggy -> gdraw SetViewSizeAndWorldScale) is the screen
 * size. At stock that is 1360x768 and every effect pass (glow/blur of
 * "PRESS GAS TO START") works in 1360x768 space. At 4K it becomes 3840x2147,
 * and the effect passes no longer line up with the 1360x768 menu layer.
 * Hand gdraw the stock 1360x768 view, exactly as at stock. */
typedef void (__stdcall *PFN_GdView)(int, int, float, float);
static PFN_GdView real_GdView = (PFN_GdView)0x15E4E60;
static void __stdcall H_GdView(int w, int h, float sx, float sy)
{
    int nw = w, nh = h;
    if (cfg.native && (w > cfg.uiW || h > cfg.uiH)) { nw = cfg.uiW; nh = cfg.uiH; }
    real_GdView(nw, nh, sx, sy);
}
static void gdraw_budget_patch(void)
{
    {   /* mov dword ptr [0x1BB2584], 0x15E4E60  ->  ..., H_GdView */
        BYTE e[10] = { 0xC7, 0x05, 0x84, 0x25, 0xBB, 0x01, 0x60, 0x4E, 0x5E, 0x01 };
        BYTE r[10]; memcpy(r, e, 6); DWORD a = (DWORD)(UINT_PTR)H_GdView; memcpy(r + 6, &a, 4);
        (void)r; (void)e;   /* v41 view-size hook removed: it zoomed the 2048x1024 menus */
    }
    const DWORD budget = 0x14000000;                    /* 320 MB */
    BYTE e1[5] = { 0xBB, 0x00, 0x00, 0x90, 0x01 };      /* mov ebx, 0x1900000 (25 MB) */
    BYTE r1[5] = { 0xBB }; memcpy(r1 + 1, &budget, 4);
    patch_bytes((void*)0x143369C, e1, r1, 5, "render target budget (game setting) 25 MB -> 320 MB");
    DWORD e2 = 0x1000000;                               /* built-in default 16 MB */
    patch_bytes((void*)0x1A5F804, &e2, &budget, 4, "render target budget (default) 16 MB -> 320 MB");
}

static void patch_iat(void)
{
    wchar_t name[MAX_PATH];
    HMODULE exe = GetModuleHandleW(NULL);
    GetModuleFileNameW(exe, name, MAX_PATH);

    HMODULE game = GetModuleHandleW(L"sdaemon.exe");
    if (!game) game = exe;
    int n = patch_module(game);
    if (game != exe) n += patch_module(exe);

    if (cfg.native && game == (HMODULE)0x12D0000) gdraw_budget_patch();
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_hookCs);
        GetModuleFileNameW(inst, g_dir, MAX_PATH);
        wchar_t *s = wcsrchr(g_dir, L'\\');
        if (s) *s = 0;
        load_config();
        load_real();
        if (cfg.enabled) { build_cmdline(); patch_iat(); }
    }
    return TRUE;
}
