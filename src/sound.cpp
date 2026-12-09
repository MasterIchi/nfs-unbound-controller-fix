// Sound alerts that work even over exclusive-fullscreen games.
//   voice: your own clip from %APPDATA%\cynexc\sounds\<event>.wav if present, otherwise
//          the AI-voice clips compiled into the exe (src/sounds, tools/make_voice.py).
//   chime: built-in tones synthesized here, so nothing depends on Windows sound files.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "app.h"
#include "resource.h"
#include "toast.h"

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

struct Alert {
    std::string mode;  // voice | chime
    ToastKind kind;
    std::wstring text;
};

std::mutex mu;
std::condition_variable cv;
std::deque<Alert> queue;
std::once_flag started;

// ---------- built-in tones ----------
struct Note {
    double freq, start, len;  // Hz, seconds, seconds
};

std::vector<char> Synth(const std::vector<Note>& notes, double total, bool buzzy) {
    const int rate = 22050;
    const size_t n = size_t(total * rate);
    std::vector<double> mix(n, 0.0);
    const double pi = 3.14159265358979;
    for (const Note& nt : notes) {
        size_t s0 = size_t(nt.start * rate), len = size_t(nt.len * rate);
        for (size_t i = 0; i < len && s0 + i < n; ++i) {
            double t = double(i) / rate;
            double env = std::min(1.0, t / 0.006) * std::exp(-t * (buzzy ? 5.0 : 7.0));  // quick attack, bell decay
            double w = std::sin(2 * pi * nt.freq * t) + 0.35 * std::sin(4 * pi * nt.freq * t);
            if (buzzy) w += 0.25 * std::sin(6 * pi * nt.freq * t);
            mix[s0 + i] += w * env;
        }
    }
    double peak = 1e-9;
    for (double v : mix) peak = std::max(peak, std::fabs(v));
    std::vector<char> wav(44 + n * 2);
    auto put32 = [&](size_t o, uint32_t v) { memcpy(&wav[o], &v, 4); };
    auto put16 = [&](size_t o, uint16_t v) { memcpy(&wav[o], &v, 2); };
    memcpy(&wav[0], "RIFF", 4);
    put32(4, uint32_t(36 + n * 2));
    memcpy(&wav[8], "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);  // PCM
    put16(22, 1);  // mono
    put32(24, rate);
    put32(28, rate * 2);
    put16(32, 2);
    put16(34, 16);
    memcpy(&wav[36], "data", 4);
    put32(40, uint32_t(n * 2));
    for (size_t i = 0; i < n; ++i) {
        int16_t s = int16_t(mix[i] / peak * 0.85 * 32767);
        memcpy(&wav[44 + i * 2], &s, 2);
    }
    return wav;
}

const std::vector<char>& Tone(ToastKind kind) {
    static const std::vector<char> ok = Synth({{1047, 0, .5}, {1319, .11, .5}, {1568, .22, .8}}, 1.0, false);
    static const std::vector<char> fail = Synth({{440, 0, .35}, {311, .2, .6}}, .85, true);
    static const std::vector<char> info = Synth({{880, 0, .4}, {1175, .14, .6}}, .75, false);
    return kind == ToastOK ? ok : kind == ToastFail ? fail : info;
}

void PlayTone(ToastKind kind) {
    PlaySoundW(reinterpret_cast<LPCWSTR>(Tone(kind).data()), nullptr, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
}

// ---------- custom clips ----------
std::wstring ClipPath(ToastKind kind) {
    const wchar_t* name = kind == ToastOK ? L"fixed.wav" : kind == ToastFail ? L"failed.wav" : L"detected.wav";
    return AppDir() + L"\\sounds\\" + name;
}

bool PlayClip(ToastKind kind) {
    std::wstring p = ClipPath(kind);
    if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    return PlaySoundW(p.c_str(), nullptr, SND_FILENAME | SND_SYNC | SND_NODEFAULT) != FALSE;
}

// The AI-voice clip compiled into the exe for this event.
bool PlayEmbedded(ToastKind kind) {
    int id = kind == ToastOK ? IDR_VOICE_FIXED : kind == ToastFail ? IDR_VOICE_FAILED : IDR_VOICE_DETECTED;
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return false;
    HGLOBAL g = LoadResource(nullptr, r);
    const void* data = g ? LockResource(g) : nullptr;
    return data && PlaySoundW(static_cast<LPCWSTR>(data), nullptr, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
}

void SoundLoop() {
    for (;;) {
        Alert a;
        {
            std::unique_lock<std::mutex> lk(mu);
            cv.wait(lk, [] { return !queue.empty(); });
            a = std::move(queue.front());
            queue.pop_front();
        }
        // voice: your own clip if present, else the built-in AI voice; chime (or any failure): tones.
        if (a.mode == "voice" && (PlayClip(a.kind) || PlayEmbedded(a.kind))) continue;
        PlayTone(a.kind);
    }
}

void Enqueue(const std::string& mode, ToastKind kind, const std::string& speech) {
    if (mode != "voice" && mode != "chime") return;
    std::call_once(started, [] { std::thread(SoundLoop).detach(); });
    {
        std::lock_guard<std::mutex> lk(mu);
        if (queue.size() >= 4) return;
        queue.push_back({mode, kind, Widen(speech)});
    }
    cv.notify_one();
}

}  // namespace

bool CustomClipsPresent() {
    for (ToastKind k : {ToastOK, ToastFail, ToastWait})
        if (GetFileAttributesW(ClipPath(k).c_str()) != INVALID_FILE_ATTRIBUTES) return true;
    return false;
}

void OpenSoundsFolder() {
    std::wstring dir = AppDir() + L"\\sounds";
    CreateDirectoryW(dir.c_str(), nullptr);
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void PlayAlert(ToastKind kind, const std::string& speech) { Enqueue(SoundMode(), kind, speech); }

void PlayAlertAs(const std::string& mode, ToastKind kind, const std::string& speech) {
    Enqueue(mode, kind, speech);
}
