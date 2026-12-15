# Batman (Raw Thrills) Resolution Fixes

These are resolution fixes for Batman, the arcade game made by Raw Thrills in 2013.

These fixes work with version 1.38, running through TeknoParrot. I believe it is the only version that works with TeknoParrot but if there are any other versions, please let me know.

## Small backstory of how this came to be

I just played the game and noticed that it was always rendering at 1360x768 and how it felt like I was playing it with thick glasses on. I later found out that I could adjust the resolution through `ZeusConfig.txt`, by adjusting the `Vid.ResX` and `Vid.ResY` fields. However, that introduced broken layouts and it just wasn't ideal for me. So it was either play the game at 1360x768 or play it with broken layouts. I chose neither and here we are. Please take a look at the youtube video below to see the resolution issues and afterwards, the resolution fixes at work.

<p align="center">
  <a href="https://youtu.be/p8A9wp4UaWk">
    <img src="https://i.imgur.com/5iU6p9R.png" width="720">
  </a>
</p>

## AI disclaimer

I work a full-time job and I don't have the time to do this manually. I just wanted the game to look a certain way and again, didn't have the time to do it myself. This is an older game so the chances that someone was going to do it were slim. So, I walked Claude through how to do it. I tested it, both on the lower end of things with 1360x768 and on the higher end at 3840x2160 and have not found any issues.

That said, I'm open sourcing it so that others may enjoy this game with these fixes. If you're against AI for whatever reason, then it is what it is. I can't, nor will I try to convince you. Stand your ground and please, don't use this project.

However, if you're someone that just likes games and wants to play this how it was intended at a higher resolution and without bugs, then enjoy!

## How to install?

If you download from Releases, the zip will include two files, `d3d11.dll` and `resolution-fixes.ini`. Simply drop both of these files into the root of your game (same folder `sdaemon.exe` is located in). Set up your game through TeknoParrot like you normally would, adjust your resolution in `ZeusConfig.txt` through `Vid.ResX` and `Vid.ResY`, save the file and that's it!

If you're like me and are a little paranoid about everything, then please review the code. Run it through your own AI or review it yourself, line by line and then figure out what works for you or doesn't.

Once you get to the part where you feel comfortable wanting to compile it, use the build.sh (it needs the i686-w64-mingw32-gcc cross-compiler from mingw-w64). You can run it on Linux or in Windows through WSL or MSYS2. 

When it does compile, it'll have two files, `d3d11.dll` and `resolution-fixes.ini` in the `dist` folder. Place both in the root of your game (same folder `sdaemon.exe` is located in), set up your game through TeknoParrot, adjust your resolution in `ZeusConfig.txt` through `Vid.ResX` and `Vid.ResY`, save the file and that's it, enjoy!

## License

This project is licensed under the GNU General Public License v3.0. See the [LICENSE](LICENSE) file for details.
