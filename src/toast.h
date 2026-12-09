#pragma once
#include <string>

enum ToastKind { ToastInfo, ToastOK, ToastFail, ToastWait };

// Shows an in-game popup (queued, one at a time, ~4.5 s each) when popups are on,
// and, when `speech` is given, plays a sound alert per the sound setting.
// Popups only show over Borderless/Windowed games; sound works in any mode,
// including exclusive fullscreen. Strings are UTF-8.
void Toast(const std::string& title, const std::string& body, ToastKind kind, const std::string& speech = "");

// Sound alert only (sound.cpp): speaks `speech` (voice), plays a chime (chime) or
// nothing (off), per the sound setting. Queued; never blocks the caller.
void PlayAlert(ToastKind kind, const std::string& speech);

// Same as PlayAlert but with an explicit mode ("voice" | "chime"), for the Test link.
void PlayAlertAs(const std::string& mode, ToastKind kind, const std::string& speech);

// sound.cpp helpers for the window.
bool CustomClipsPresent();  // any of fixed/failed/detected.wav in %APPDATA%\cynexc\sounds
void OpenSoundsFolder();    // creates and opens that folder

// Defined in core.cpp.
bool PopupsEnabled();
std::string SoundMode();
