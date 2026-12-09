# NFS Unbound Controller Fix: controller not working in Need for Speed Unbound

<img src="docs/icon.png" width="72" align="right" alt="NFS Unbound Controller Fix icon">

**Free Windows app that fixes the controller not working, not detected, or not responding in Need for Speed Unbound (PC).** When the game starts, it automatically "replugs" your gamepad, so you don't have to unplug the USB cable and plug it back in every time.

**[⬇ Download NFS-Controller-Fix.exe (latest release)](https://github.com/MasterIchi/nfs-unbound-controller-fix/releases/latest)**

<img src="docs/screenshot.png" width="420" alt="NFS Unbound Controller Fix app window">

## Does this fix my problem?
It's made for these common NFS Unbound controller issues on PC:
- The **controller doesn't work in NFS Unbound** until you unplug and replug it.
- The **gamepad isn't detected** in the main menu or in races.
- Buttons are **mapped wrong**, or the game only reacts to keyboard and mouse.
- An **Xbox 360, Xbox One / Series, wired or wireless controller, DualSense or DualShock (via DS4Windows / Steam Input) or generic XInput gamepad** stops responding after launching the game.

## How it works
1. Run `NFS-Controller-Fix.exe` and accept the admin prompt. Admin rights are needed to reset the controller, just like Device Manager.
2. Start Need for Speed Unbound (Steam, EA app or Epic). The app waits until the game reaches the main menu (40 s by default), then resets the controller:
   - first by power-cycling its USB port, which works even while the game has the controller open
   - then by falling back to disabling and re-enabling the device
3. A voice says **"Controller fixed successfully"**, even in exclusive fullscreen. In borderless or windowed mode, a small popup appears too.

Closing the window keeps the app running in the system tray. Turn on **Start with Windows** and you never have to think about it again. There's also a **Fix controller now** button for when the controller drops out mid-session.

## Features
- **Automatic fix** when `NeedForSpeedUnbound.exe` starts, with an adjustable delay.
- **Pick your controller** from the list Device Manager shows, or fix all detected controllers.
- Works without PowerShell or WMI.
- Voice, chime or silent alerts. You can use your own sound clips.
- **Single small exe**, no installer, no internet connection, no telemetry.
- Open source C++ (Win32): read the code and build it yourself.

## FAQ
**Is it safe? Will it get me banned?** It doesn't touch the game's files or memory. It only resets the USB device through the same Windows APIs Device Manager uses.

**Windows SmartScreen warns about the exe.** The exe isn't code-signed, so SmartScreen may show a warning. Click *More info → Run anyway*, or build it yourself from source.

**It said the fix failed.** Check the Activity log in the app. Try a different USB port (not a hub), or pick your exact controller in the Controller list.

**Does it work for other games?** Yes. Change the game process under *Advanced*, for example `NeedForSpeedHeat.exe`.

## Build from source
Run `build.bat`. It needs Visual Studio or Build Tools with the C++ workload. See [HANDOFF.md](HANDOFF.md) for details.

---
Unofficial fan-made tool by **cynexc**. Not affiliated with or endorsed by Electronic Arts or Criterion Games. Need for Speed is a trademark of Electronic Arts Inc.
