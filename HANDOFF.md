# NFS Unbound Controller Fix — handoff (by cynexc)

Native Windows app (C++ / Win32, no browser) that auto-replugs the game controller when Need for Speed Unbound starts. It works around the PC bug where the controller is mis-mapped or not detected until you unplug and replug it in-game.

v2 is a C++ rewrite of the original Go version, which used a local web server and an Edge `--app` window for its UI. That UI is now a native window, and the web server is gone.

## Files
- `src/ui.cpp`: the app window and entry point (`wWinMain`).
  - Dark UI drawn with GDI+ in the cynexc style. Since v2.5 the cards, top to bottom, are:
    - header: animated mark, title, version badge, small Quit button
    - Status, with the Fix button
    - Controller picker
    - Auto-fix: the on/off toggle and the delay slider
    - Alerts: sound (Voice/Chime/Off) and in-game popups
    - General: Start with Windows and Advanced
    - Activity
    - footer: "Developed by cynexc"
  - cynexc loading screen when the window first opens: spinning mark, wordmark with a blinking x, sliding bar. It shows for at least 0.9 s and until the first device scan finishes (3 s at most), then fades out over 0.4 s.
  - Space Grotesk (Regular/Medium/SemiBold) is embedded as RCDATA (`src/fonts`, SIL OFL) and loaded with `PrivateFontCollection` and `AddFontMemResourceEx`. The log uses Consolas.
  - The app icon is `src/app.ico`, drawn by `tools/make_icon.cpp`. It's used for the exe, the window and the tray.
  - Two native EDIT controls for the Advanced fields.
  - Tray icon. Closing the window hides it to the tray; **Quit** stops the app.
  - Single instance through a named mutex. Launching the exe again shows the running copy's window.
  - Asks for admin rights itself (runas) only when it actually starts the watcher.
- `src/core.cpp`:
  - settings
  - game watcher (Toolhelp32 snapshot every 3 s)
  - controller list and replug through SetupAPI (`DIF_PROPERTYCHANGE` disable/enable), the same API Device Manager uses. It needs no PowerShell or WMI, so it works when the "Windows Management Instrumentation" service is disabled (v1's `Get-PnpDevice` failed there). "All" skips devices whose parent is also in the list (e.g. the HID child of an Xbox 360 pad).
  - Task Scheduler autostart (at logon, highest privileges, no battery/time limits)
- `src/toast.cpp`: the in-game popup. A topmost, click-through, no-activate layered GDI window. It shows in Borderless mode but not exclusive Fullscreen.
- `src/json.h`: a minimal JSON reader/writer, used for the settings file.
- `src/app.manifest`, `src/app.rc`: manifest (PerMonitorV2 DPI, asInvoker, common controls v6) and version info.
- `build.bat`, `CMakeLists.txt`: build scripts.

## Build
You need Visual Studio 2019/2022 or Build Tools with the "Desktop development with C++" workload. The app uses only the Windows SDK and links the C runtime statically, so the output is a single exe.

```
build.bat
```

To redraw the icon (from a VS developer prompt):

```
cl /EHsc /O2 tools\make_icon.cpp /Fe:build\make_icon.exe && build\make_icon.exe src\app.ico
```

Or with CMake:

```
cmake -B build -A x64 && cmake --build build --config Release
```

## How the replug works (core.cpp `ReplugOne`)
The app tries four methods in order, and the first one that brings the device back running wins:
1. **USB port power-cycle**: `IOCTL_USB_HUB_CYCLE_PORT` on the parent hub, using the port from `CM_DRP_ADDRESS`. This is an electrical unplug/replug, so it works while the game has the controller open.
2. **Installer disable/enable**: `DIF_PROPERTYCHANGE`, the same path as Device Manager's Disable button.
3. **Direct PnP disable/enable**: `CM_Disable_DevNode` / `CM_Enable_DevNode`.
4. **Software unplug + parent rescan**: `CM_Query_And_Remove_SubTree` + `CM_Reenumerate_DevNode`.

Methods 2–4 are refused while a program has the device open. On the dev PC, with NFS Unbound running, they failed with:
- method 2: `ERROR_INVALID_DATA`
- method 3: `CR_REMOVE_VETOED`
- method 4: veto type 5, `PNP_VetoOutstandingOpen`

That's why method 1 is first. After each method, the app checks that the device is running again.

## Sound alerts (work in exclusive fullscreen)
Popups can't draw over exclusive fullscreen, so the app also plays a sound for game detected, fixed and failed. The setting is **Voice / Chime / Off**.
- **Voice** plays AI voice clips compiled into the exe:
  - `src/sounds/detected.wav`: "Need for Speed detected. Fixing your controller shortly."
  - `src/sounds/fixed.wav`: "Controller fixed successfully."
  - `src/sounds/failed.wav`: "Controller fix failed. Please check the app."
  - They're embedded as RCDATA 101–103 (`src/resource.h`, `src/app.rc`).
  - They were recorded with `tools/make_voice.py`, which uses edge-tts (Microsoft's online neural voice en-US-AriaNeural) and miniaudio, and writes 22 kHz mono WAV. To re-record or change the wording: `pip install edge-tts miniaudio`, edit the script, run `python tools/make_voice.py`, then rebuild.
  - Microsoft's neural voice is fine for personal use. Check its terms before distributing the exe publicly.
- **Custom clips override:** `fixed.wav`, `failed.wav` or `detected.wav` in `%APPDATA%\cynexc\sounds` (the "Clips" link opens that folder) replace the built-in clip for that event.
- **Chime** plays tones synthesized in code (`sound.cpp`), with no dependency on Windows sound files.
- The app needs no Windows speech voice, which matters because this PC has none installed.

## Versioning
- `src/version.h` is the only place the version is set (currently **2.1.0**). Bump it for every build you hand out.
- The version shows in:
  - the window title
  - the header badge
  - the footer, which also shows the build time
  - the tray tooltip
  - the first activity-log line
  - the exe's Properties > Details tab
- Starting a different version replaces the running copy:
  - The new copy asks 2.1+ copies to quit (registered message `cynexc-nfsfix-quit`) and terminates any other `NFS-Controller-Fix*.exe` process, which covers 2.0 and the Go build.
  - It then deletes old `NFS-Controller-Fix*.exe` files in its own folder. Exe files in other folders are closed but never deleted.
- Starting the same version just shows the running window.
- `build.bat` deletes old exe files. If the exe is locked by a running copy, it renames it to `NFS-Controller-Fix.old-*.exe` first.

## Features
- Detects the game, waits N seconds (default 40, adjustable 5–120), then replugs the controller.
- Controller dropdown: "All detected controllers" or one device (PnP InstanceId). Each entry shows the Device Manager name and its Device Manager category (from `SetupDiGetClassDescription`). A saved device that isn't connected shows as "not connected".
- Test-only compile flags: `NFSFIX_NO_ELEVATE` runs the UI without admin rights, with its own instance name and settings file (`nfs-controller-fix.test.json`). `NFSFIX_FAKE_DEVICES` adds two fake controllers to the dropdown.
- In-game popups for detected (amber), fixed (green) and failed (red), plus a Test link.
- Start with Windows toggle: Task Scheduler task `cynexc\NFS Controller Fix`, run with `--background`, which starts hidden in the tray.
- Tray menu: Open / Fix controller now / Quit.
- Settings are saved in `%APPDATA%\cynexc\nfs-controller-fix.json`. The format is the same as v1, so existing settings carry over.

## Changes vs. the Go version
- No HTTP server on 127.0.0.1:47820 and no Edge window.
- No PowerShell: devices are read and replugged directly through SetupAPI, which is faster and works without WMI.
- The exe path in the scheduled-task XML is XML-escaped.

## Status / TODO
- Built and smoke-tested on Windows 11 without admin rights, using a test build compiled with `/DNFSFIX_NO_ELEVATE`. Checked:
  - the window draws correctly
  - Advanced fields and scrolling
  - the popup Test
  - close-to-tray
  - relaunch shows the running copy
  - the settings file is written
- **Not yet tested:** an actual replug with a controller plugged in while the game runs, and the Start with Windows toggle. Both need admin rights.
- Unsigned, so SmartScreen warns. The real fix is Azure Trusted Signing or an OV certificate.
- Ideas:
  - an exe icon for Explorer (`.ico` in `app.rc`); today the window and tray icons are drawn at runtime
  - embed the Space Grotesk font (the UI currently uses Segoe UI)
