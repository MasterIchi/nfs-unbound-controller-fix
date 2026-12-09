# NFS Unbound Controller Fix — handoff (by cynexc)

Windows tray-less background app that auto-replugs the game controller when Need for Speed Unbound starts (works around the PC bug where the controller is mis-mapped / not detected until you unplug and replug it in-game).

## Files
- `main.go` — admin self-elevation, single instance (127.0.0.1:47820), game watcher (Toolhelp32 snapshot for NeedForSpeedUnbound.exe), PowerShell Disable/Enable-PnpDevice replug (hidden), Task Scheduler autostart (logon, highest privileges, no battery/time limits), HTTP API, Edge `--app` UI window.
- `toast.go` — in-game popup: topmost, click-through, no-activate layered Win32/GDI window (works in Borderless, not exclusive Fullscreen).
- `ui/index.html` — embedded UI with cynexc branding (loader, footer, Space Grotesk).
- `go.mod` — module `nfsfix`, Go 1.24, stdlib only.

## Build (from any OS)
```
GOOS=windows GOARCH=amd64 go build -trimpath -ldflags "-s -w -H windowsgui" -o NFS-Controller-Fix.exe .
```

## Features
- Auto-detect game → wait N s (default 40, 5–120) → replug
- Controller picker (scrollable radio list; "All detected" or one InstanceId)
- In-game popups: detected (amber), fixed (green), failed (red); Test button
- Start with Windows toggle (Task Scheduler `cynexc\NFS Controller Fix`, `--background`)
- Settings in `%APPDATA%\cynexc\nfs-controller-fix.json`
- API POSTs require header `X-CX: 1`

## Status / TODO
- Compiled but **not yet tested on Windows**.
- Unsigned → SmartScreen warns (user can Unblock zip). Real fix: Azure Trusted Signing / OV cert.
- Ideas: exe icon (.syso), tray icon, embed Space Grotesk font offline.
