# Ninecraft-Macos (work in progress)

Runs Minecraft PE 0.6.1 (x86 APK) on Apple Silicon Macs by emulating the game's 32-bit library with Unicorn,
following the approach of [MCPI-Revival/Ninecraft](https://github.com/MCPI-Revival/Ninecraft).

**Not playable yet.** On Linux the menus work and world generation starts; the 3D world has not been seen.
Keyboard, sound and multiplayer are missing.

No game files are included. You supply your own APK.

## Get the app
Actions tab > latest "Build macOS app" run > download `Ninecraft-macos-arm64`. Unzip it (twice).

The app is not notarized. The first time, macOS blocks it: open System Settings > Privacy & Security and choose
"Open Anyway". Then pick your APK when asked.

Log: `~/Library/Logs/Ninecraft.log`. Files and saves: `~/Library/Application Support/Ninecraft`.

See NOTES.md for technical notes and the roadmap.
