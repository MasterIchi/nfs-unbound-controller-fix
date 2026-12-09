# NFS Unbound Controller Fix

A small Windows app by cynexc. When Need for Speed Unbound starts, it automatically "replugs" your controller, so you don't have to unplug and replug it yourself when the game mis-maps it or doesn't detect it.

## Use
1. Run `NFS-Controller-Fix.exe` and accept the admin prompt. Admin rights are needed to disable and re-enable the controller.
2. Launch the game. After the delay you set (40 s by default), the controller is replugged and a popup confirms it.
3. Closing the window keeps the app running in the tray. To stop it, use **Quit** in the window or right-click the tray icon.

Turn on **Start with Windows** to have it start silently at sign-in.

## Build
Run `build.bat`. It needs Visual Studio or Build Tools with the C++ workload. See [HANDOFF.md](HANDOFF.md) for details.
