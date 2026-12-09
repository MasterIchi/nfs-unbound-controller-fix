// Native app window (no browser): a custom-drawn dark UI rendered with GDI+,
// a tray icon, and single-instance handling. Closing the window hides it to
// the tray; the watcher keeps running until Quit.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <thread>

#include <objidl.h>
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

#include "app.h"
#include "resource.h"
#include "toast.h"
#include "version.h"

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

using namespace Gdiplus;

namespace {

// ---------- constants ----------
#ifndef NFSFIX_NO_ELEVATE
const wchar_t* kClass = L"cynexcNfsFixWindow";
const wchar_t* kMutex = L"Local\\cynexc-NFS-Controller-Fix";
#else  // test builds run beside a real copy
const wchar_t* kClass = L"cynexcNfsFixWindowTest";
const wchar_t* kMutex = L"Local\\cynexc-NFS-Controller-Fix-Test";
#endif
const wchar_t* kTitle = L"NFS Controller Fix v" NFSFIX_VERSION_W L" — cynexc";

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_META = WM_APP + 2;
constexpr UINT WM_AUTODONE = WM_APP + 3;
UINT WM_SHOWME = 0;
UINT WM_QUITME = 0;  // sent by a newer version that replaces this one
UINT WM_TASKBARCREATED = 0;

constexpr UINT_PTR TIMER_STATE = 1, TIMER_ANIM = 2, TIMER_SAVE = 3;
constexpr int ID_EDIT_PROC = 201, ID_EDIT_MATCH = 202;
constexpr UINT MENU_OPEN = 301, MENU_FIX = 302, MENU_QUIT = 303;

enum HitId {
    ID_NONE,
    ID_FIX,
    ID_QUIT,
    ID_T_ENABLED,
    ID_T_POPUPS,
    ID_T_AUTO,
    ID_TEST,
    ID_SLIDER,
    ID_ADV,
    ID_RESCAN,
    ID_SND_VOICE,
    ID_SND_CHIME,
    ID_SND_OFF,
    ID_SNDTEST,
    ID_SNDFOLDER,
    ID_DD,      // the controller dropdown field
    ID_DDLIST,  // the open list's background (blocks clicks underneath)
    ID_DEV = 100,  // ID_DEV + option index
};

constexpr float kW = 480;  // client width in DIPs

// Palette (matches the original web UI)
constexpr unsigned cBg = 0x0B0F14, cCard = 0x121821, cTxt = 0xF4F6F8, cCx = 0x22D3EE, cOk = 0xA3E635,
                   cWarn = 0xF59E0B, cInk = 0x05222A;

Color C(unsigned hex, BYTE a = 255) { return Color(a, (hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF); }
const BYTE aDim = 140, aLine = 20;

// ---------- state owned by the UI thread ----------
HINSTANCE g_inst;
HWND g_hwnd, g_editProc, g_editMatch;
float g_scale = 1, g_scrollY = 0, g_contentH = 0, g_viewH = 0;
int g_hover = ID_NONE, g_pressed = ID_NONE;
bool g_dragSlider = false, g_tracking = false;
bool g_advOpen = false;
bool g_clipsOk = false;  // custom sound clips present; refreshed when the window is shown
bool g_ddOpen = false, g_ddReveal = false;  // reveal: scroll the opened list into view once
struct Opt {
    std::string id;  // PnP InstanceId ("" = all)
    std::wstring name, sub;
};
std::vector<Opt> g_opts;
RectF g_ddField, g_ddList;
std::vector<Device> g_devs;
bool g_scanning = false, g_metaLoaded = false;
bool g_auto = false, g_autoBusy = false;
unsigned g_seenVersion = ~0u;
bool g_trayHintShown = false;
DWORD g_t0;
// loading screen
bool g_loaderOn = false, g_loaderShown = false;
DWORD g_loaderT0 = 0, g_loaderReadyAt = 0;

struct Hit {
    RectF r;
    int id;
};
std::vector<Hit> g_hits;
RectF g_sliderTrack, g_procBox, g_matchBox, g_logoBox, g_headLogoBox;
float g_cardH[6] = {120, 110, 140, 160, 130, 80};
bool g_drawOn = false;  // false during the layout (measure) pass

HFONT g_editFont;
HBRUSH g_editBrush;
NOTIFYICONDATAW g_nid{};
HICON g_iconBig, g_iconSmall;
ULONG_PTR g_gdipToken;

PrivateFontCollection* g_fonts;  // Space Grotesk, embedded in the exe
std::unique_ptr<FontFamily> g_famUI, g_famMed, g_famSemi, g_famMono;
std::unique_ptr<Font> fBig, fTitle, fSub, fStatus, fBody, fSmall, fLabel, fBtn, fMono, fWord, fTag, fItem;

struct MetaResult {
    std::vector<Device> devs;
    bool autostart;
};

// ---------- drawing helpers ----------
void RoundPath(GraphicsPath& p, const RectF& r, float rad) {
    float d = std::min(rad * 2, std::min(r.Width, r.Height));
    if (d <= 0) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

void FillRound(Graphics& g, const RectF& r, float rad, const Color& c) {
    if (!g_drawOn) return;
    GraphicsPath p;
    RoundPath(p, r, rad);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

void StrokeRound(Graphics& g, const RectF& r, float rad, const Color& c, float w = 1) {
    if (!g_drawOn) return;
    GraphicsPath p;
    RoundPath(p, r, rad);
    Pen pen(c, w);
    g.DrawPath(&pen, &p);
}

void Circle(Graphics& g, float cx, float cy, float r, const Color& c) {
    if (!g_drawOn) return;
    SolidBrush b(c);
    g.FillEllipse(&b, cx - r, cy - r, r * 2, r * 2);
}

void Line(Graphics& g, float x1, float y1, float x2, float y2, const Color& c) {
    if (!g_drawOn) return;
    Pen pen(c, 1);
    g.DrawLine(&pen, x1, y1, x2, y2);
}

void Text(Graphics& g, const std::wstring& s, const Font* f, const Color& c, const RectF& r,
          StringAlignment h = StringAlignmentNear, StringAlignment v = StringAlignmentCenter, bool wrap = false) {
    if (!g_drawOn) return;
    // Typographic format so positions line up with TextW() measurements.
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetAlignment(h);
    sf.SetLineAlignment(v);
    if (!wrap) {
        sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsNoWrap);
        sf.SetTrimming(StringTrimmingEllipsisCharacter);
    } else {
        sf.SetTrimming(StringTrimmingEllipsisWord);
    }
    SolidBrush b(c);
    g.DrawString(s.c_str(), -1, f, r, &sf, &b);
}

float TextW(Graphics& g, const std::wstring& s, const Font* f) {
    RectF out;
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);
    g.MeasureString(s.c_str(), -1, f, PointF(0, 0), &sf, &out);
    return out.Width;
}

void AddHit(const RectF& r, int id) {
    if (g_drawOn) g_hits.push_back({r, id});
}

// The cynexc mark: faint ring, spinning open arc with a cyan dot, pulsing core.
void DrawLogo(Graphics& g, float x, float y, float size, float angle, float pulse, unsigned ink) {
    if (!g_drawOn) return;
    GraphicsState st = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(size / 64, size / 64);
    Pen ring(C(ink, 31), 7);
    g.DrawEllipse(&ring, 10.f, 10.f, 44.f, 44.f);
    GraphicsState st2 = g.Save();
    g.TranslateTransform(32, 32);
    g.RotateTransform(angle);
    g.TranslateTransform(-32, -32);
    Pen arc(C(ink), 7);
    arc.SetStartCap(LineCapRound);
    arc.SetEndCap(LineCapRound);
    g.DrawArc(&arc, 10.f, 10.f, 44.f, 44.f, 40.f, 280.f);
    SolidBrush dot(C(cCx));
    g.FillEllipse(&dot, 50.f, 27.f, 10.f, 10.f);
    g.Restore(st2);
    SolidBrush core(C(ink));
    float r = 4 * pulse;
    g.FillEllipse(&core, 32 - r, 32 - r, r * 2, r * 2);
    g.Restore(st);
}

// Animation phase for the logo, 1.6 s loop like the CSS.
void AnimPhase(float& angle, float& pulse, bool& xBright) {
    float t = float((GetTickCount() - g_t0) % 1600) / 1600.f;
    float e = t < 0.5f ? 4 * t * t * t : 1 - std::pow(-2 * t + 2, 3.f) / 2;  // ease in-out
    angle = 360 * e;
    pulse = 1 - 0.45f * std::sin(t * 3.14159265f);
    xBright = !(t >= 0.55f && t < 0.9f);
}

// ---------- widgets ----------
void Card(Graphics& g, float x, float y, float w, float h) {
    FillRound(g, RectF(x, y, w, h), 14, C(cCard));
    StrokeRound(g, RectF(x + .5f, y + .5f, w - 1, h - 1), 14, C(cTxt, aLine));
}

void Button(Graphics& g, const RectF& r, const std::wstring& label, int id, bool primary, bool disabled) {
    bool hover = !disabled && g_hover == id;
    BYTE a = disabled ? 128 : 255;
    Color bg = primary ? (hover ? Color(a, 0x4D, 0xDC, 0xF1) : C(cCx, a)) : C(cTxt, hover ? 31 : 18);
    FillRound(g, r, 10, bg);
    Text(g, label, fBtn.get(), primary ? C(cInk, a) : C(cTxt, a), r, StringAlignmentCenter);
    if (!disabled) AddHit(r, id);
}

void Toggle(Graphics& g, float x, float y, bool on, int id, bool busy = false) {
    RectF r(x, y, 42, 24);
    BYTE a = busy ? 128 : 255;
    FillRound(g, r, 12, on ? C(cCx, a) : C(cTxt, g_hover == id ? 50 : 38));
    float kx = on ? x + 21 : x + 3;
    Circle(g, kx + 9, y + 12, 9, on ? C(cInk, a) : C(cTxt, a));
    if (!busy) AddHit(RectF(x - 4, y - 4, 50, 32), id);
}

void Label(Graphics& g, const std::wstring& s, float x, float y, float w) {
    Text(g, s, fLabel.get(), C(cTxt, aDim), RectF(x, y, w, 16), StringAlignmentNear, StringAlignmentNear);
}

void LinkText(Graphics& g, const std::wstring& s, const Font* f, float x, float y, float h, int id,
              StringAlignment align = StringAlignmentNear, float boxW = 0) {
    float w = TextW(g, s, f) + 2;
    float lx = align == StringAlignmentFar ? x + boxW - w : x;
    RectF r(lx, y, w, h);
    Text(g, s, f, g_hover == id ? Color(255, 0x67, 0xE8, 0xF9) : C(cCx), r);
    AddHit(r, id);
}

// ---------- the whole page ----------
struct Snapshot {
    Settings cfg;
    bool game;
    std::string phase, lastFix;
    std::vector<std::string> logs;
};

Snapshot TakeSnapshot() {
    std::lock_guard<std::mutex> lk(g_mu);
    return {g_cfg, g_gameOn, g_phase, g_lastFix, g_logs};
}

void DrawPage(Graphics& g, const Snapshot& s) {
    g_hits.clear();
    const float x = 18, cw = kW - 36, ix = x + 18, iw = cw - 36;
    const float gap = 12;
    float y = 20;
    float angle, pulse;
    bool xb;
    AnimPhase(angle, pulse, xb);

    // ---- Header: animated mark, title + version, Quit ----
    {
        const float lg = 38;
        DrawLogo(g, x, y + 2, lg, angle, pulse, cTxt);
        g_headLogoBox = RectF(x - 2, y, lg + 4, lg + 4);
        float tx = x + lg + 12;
        const std::wstring title = L"NFS Unbound Controller Fix";
        Text(g, title, fTitle.get(), C(cTxt), RectF(tx, y, cw - (tx - x) - 60, 24), StringAlignmentNear,
             StringAlignmentNear);
        float tw = TextW(g, title, fTitle.get());
        std::wstring v = L"v" NFSFIX_VERSION_W;
        float bw = TextW(g, v, fTag.get()) + 14;
        RectF badge(tx + tw + 8, y + 2, bw, 19);
        FillRound(g, badge, 9.5f, C(cCx, 30));
        Text(g, v, fTag.get(), C(cCx), badge, StringAlignmentCenter);
        Text(g, L"Auto-replugs your controller when the game starts", fSub.get(), C(cTxt, aDim),
             RectF(tx, y + 25, cw - (tx - x), 17), StringAlignmentNear, StringAlignmentNear);
        // Quit: quiet ghost button in the corner (closing the window only hides it to the tray)
        RectF q(x + cw - 48, y + 4, 48, 26);
        bool hot = g_hover == ID_QUIT;
        FillRound(g, q, 8, C(cTxt, hot ? 28 : 12));
        Text(g, L"Quit", fTag.get(), C(cTxt, hot ? 235 : aDim), q, StringAlignmentCenter);
        AddHit(q, ID_QUIT);
        y += lg + 4 + 16;
    }

    // Card helpers: each card measures itself in the layout pass (g_drawOn == false).
    int card = 0;
    float top = 0, cy = 0;
    auto begin = [&](const wchar_t* label) {
        top = y;
        Card(g, x, y, cw, g_cardH[card]);
        cy = y + 16;
        if (label) {
            Label(g, label, ix, cy, iw - 80);
            cy += 26;
        }
    };
    auto end = [&] {
        cy += 16;
        g_cardH[card++] = cy - top;
        y = cy + gap;
    };
    auto sep = [&] {
        cy += 12;
        Line(g, ix, cy, ix + iw, cy, C(cTxt, aLine));
        cy += 12;
    };
    // A row: title, a dim hint line under it, and a toggle on the right.
    auto row = [&](const std::wstring& title, const std::wstring& hint, int toggleId, bool on, bool busy) {
        Text(g, title, fBody.get(), C(cTxt), RectF(ix, cy, iw - 56, 20));
        Text(g, hint, fSmall.get(), C(cTxt, aDim), RectF(ix, cy + 20, iw - 56, 17));
        Toggle(g, ix + iw - 42, cy + 7, on, toggleId, busy);
        cy += 37;
    };

    // ---- Status ----
    {
        begin(nullptr);
        unsigned dotC = cTxt;
        bool live = true;
        std::wstring st, sub;
        if (s.phase == "fixing") {
            dotC = cCx;
            st = L"Fixing controller…";
            sub = L"Replugging now";
        } else if (s.phase == "waiting") {
            dotC = cWarn;
            st = L"Game detected";
            sub = L"Waiting " + std::to_wstring(s.cfg.delay) + L"s for the main menu, then auto-fix";
        } else if (s.game) {
            dotC = cOk;
            st = L"Game running";
            sub = s.lastFix.empty() ? L"Use Fix now if the controller acts up"
                                    : L"Fixed at " + Widen(s.lastFix) + L" — use Fix now if needed";
        } else {
            live = false;
            st = L"Waiting for game";
            sub = s.cfg.enabled ? L"Launch NFS Unbound — the fix runs automatically." : L"Auto-fix is off";
        }
        // status dot with a soft pulsing halo while something is happening
        float halo = live ? 10 + 3 * (1 - pulse) / 0.45f : 10;
        Circle(g, ix + 7, cy + 19, halo, C(dotC, live ? 40 : 13));
        Circle(g, ix + 7, cy + 19, 6, C(dotC, live ? 255 : aDim));
        Text(g, st, fStatus.get(), C(cTxt), RectF(ix + 28, cy, iw - 28, 22));
        Text(g, sub, fSmall.get(), C(cTxt, aDim), RectF(ix + 28, cy + 22, iw - 28, 18));
        cy += 40 + 14;
        Button(g, RectF(ix, cy, iw, 44), s.phase == "fixing" ? L"Fixing…" : L"Fix controller now", ID_FIX, true,
               s.phase == "fixing");
        cy += 44;
        end();
    }

    // ---- Controller ----
    {
        begin(L"CONTROLLER");
        if (!g_scanning) LinkText(g, L"Rescan", fSmall.get(), ix, cy - 27, 18, ID_RESCAN, StringAlignmentFar, iw);
        // Option list: "All", each detected controller, and a saved-but-unplugged one.
        g_opts.clear();
        bool ready = !(g_scanning || !g_metaLoaded);
        if (ready && !g_devs.empty()) {
            g_opts.push_back({"", L"All detected controllers",
                              L"Replugs every controller in this list · " + std::to_wstring(g_devs.size()) + L" found"});
            for (auto& d : g_devs) g_opts.push_back({d.instanceId, Widen(d.friendlyName), Widen(d.category)});
        }
        bool savedFound = s.cfg.device.empty();
        for (auto& d : g_devs)
            if (d.instanceId == s.cfg.device) savedFound = true;
        if (ready && !savedFound)
            g_opts.push_back({s.cfg.device, L"Saved controller (not connected)", L"Plug it in, then Rescan"});
        if (g_opts.empty()) g_ddOpen = false;

        std::wstring name, sub;
        bool enabled = ready && !g_opts.empty();
        if (!ready) {
            name = L"Scanning Device Manager…";
        } else if (g_opts.empty()) {
            name = L"No controller detected";
            sub = L"Plug it in, then Rescan — or adjust the filter under Advanced";
        } else {
            for (auto& o : g_opts)
                if (o.id == s.cfg.device) { name = o.name; sub = o.sub; }
        }
        g_ddField = RectF(ix, cy, iw, 52);
        bool hot = enabled && (g_ddOpen || g_hover == ID_DD);
        FillRound(g, g_ddField, 10, C(cBg));
        StrokeRound(g, RectF(ix + .5f, cy + .5f, iw - 1, 51), 10, g_ddOpen ? C(cCx) : C(cTxt, hot ? 60 : aLine));
        // gamepad glyph
        if (g_drawOn) {
            Pen p(C(enabled ? cCx : cTxt, enabled ? 255 : aDim), 1.6f);
            RectF pad(ix + 14, cy + 19, 22, 14);
            GraphicsPath gp;
            RoundPath(gp, pad, 6);
            g.DrawPath(&p, &gp);
            g.DrawLine(&p, pad.X + 5, pad.Y + 7, pad.X + 9, pad.Y + 7);
            g.DrawLine(&p, pad.X + 7, pad.Y + 5, pad.X + 7, pad.Y + 9);
            SolidBrush b(C(enabled ? cCx : cTxt, enabled ? 255 : aDim));
            g.FillEllipse(&b, pad.X + 14.5f, pad.Y + 4, 2.6f, 2.6f);
            g.FillEllipse(&b, pad.X + 16.5f, pad.Y + 7.4f, 2.6f, 2.6f);
        }
        Text(g, name, fBody.get(), C(cTxt, enabled ? 255 : aDim), RectF(ix + 48, cy + 8, iw - 84, 20));
        Text(g, sub, fTag.get(), C(cTxt, aDim), RectF(ix + 48, cy + 28, iw - 84, 16));
        if (enabled && g_drawOn) {  // chevron
            Pen p(C(cTxt, hot ? 230 : aDim), 1.8f);
            p.SetStartCap(LineCapRound);
            p.SetEndCap(LineCapRound);
            float cxv = ix + iw - 22, cyv = cy + 26;
            float d = g_ddOpen ? -1.f : 1.f;
            PointF pts[3] = {{cxv - 5, cyv - 2.5f * d}, {cxv, cyv + 2.5f * d}, {cxv + 5, cyv - 2.5f * d}};
            g.DrawLines(&p, pts, 3);
        }
        if (enabled) AddHit(g_ddField, ID_DD);
        cy += 52;
        end();
    }

    // ---- Auto-fix: on/off + delay ----
    {
        begin(L"AUTO-FIX");
        row(L"Fix when the game starts", L"Watches for " + Widen(s.cfg.process), ID_T_ENABLED, s.cfg.enabled,
            false);
        sep();
        BYTE a = s.cfg.enabled ? 255 : 110;
        Text(g, L"Delay after launch", fBody.get(), C(cTxt, a), RectF(ix, cy, iw - 60, 20));
        Text(g, std::to_wstring(s.cfg.delay) + L"s", fBtn.get(), C(cTxt, a), RectF(ix + iw - 60, cy, 60, 20),
             StringAlignmentFar);
        Text(g, L"Gives the game time to reach the main menu", fSmall.get(), C(cTxt, aDim),
             RectF(ix, cy + 20, iw - 60, 17));
        cy += 46;
        g_sliderTrack = RectF(ix + 8, cy + 8, iw - 16, 4);
        float t = std::clamp((s.cfg.delay - 5) / 115.f, 0.f, 1.f);
        float kx = g_sliderTrack.X + t * g_sliderTrack.Width;
        FillRound(g, g_sliderTrack, 2, C(cTxt, 38));
        FillRound(g, RectF(g_sliderTrack.X, g_sliderTrack.Y, kx - g_sliderTrack.X, 4), 2, C(cCx, a));
        if (g_hover == ID_SLIDER || g_dragSlider) Circle(g, kx, cy + 10, 12, C(cCx, 40));
        Circle(g, kx, cy + 10, 8, C(cCx, a));
        AddHit(RectF(ix, cy - 4, iw, 28), ID_SLIDER);
        cy += 20;
        end();
    }

    // ---- Alerts: sound + popups ----
    {
        begin(L"ALERTS");
        // Sound: segmented Voice | Chime | Off (works in exclusive fullscreen too)
        const float segW = 56, segH = 28, segX = ix + iw - segW * 3;
        Text(g, L"Sound", fBody.get(), C(cTxt), RectF(ix, cy, segX - ix - 8, 20));
        std::wstring hint = s.cfg.sound == "off"     ? L"Silent · "
                            : s.cfg.sound == "chime" ? L"Tones · "
                            : g_clipsOk              ? L"Your clips · "
                                                     : L"Spoken · ";
        float hw = TextW(g, hint, fSmall.get());
        Text(g, hint, fSmall.get(), C(cTxt, aDim), RectF(ix, cy + 20, segX - ix - 8, 17));
        float lx = ix + hw;
        if (s.cfg.sound != "off") {
            LinkText(g, L"Test", fSmall.get(), lx, cy + 20, 17, ID_SNDTEST);
            lx += TextW(g, L"Test", fSmall.get()) + 2;
            Text(g, L" · ", fSmall.get(), C(cTxt, aDim), RectF(lx, cy + 20, 14, 17));
            lx += TextW(g, L" · ", fSmall.get());
        }
        LinkText(g, L"Clips", fSmall.get(), lx, cy + 20, 17, ID_SNDFOLDER);
        float sy = cy + 4.5f;
        FillRound(g, RectF(segX, sy, segW * 3, segH), 9, C(cTxt, 15));
        const struct { const char* mode; const wchar_t* label; int id; } segs[] = {
            {"voice", L"Voice", ID_SND_VOICE}, {"chime", L"Chime", ID_SND_CHIME}, {"off", L"Off", ID_SND_OFF}};
        for (int i = 0; i < 3; ++i) {
            RectF r(segX + segW * i, sy, segW, segH);
            RectF in(r.X + 2.5f, r.Y + 2.5f, r.Width - 5, r.Height - 5);
            bool on = s.cfg.sound == segs[i].mode;
            if (on) FillRound(g, in, 7, C(cCx));
            else if (g_hover == segs[i].id) FillRound(g, in, 7, C(cTxt, 18));
            Text(g, segs[i].label, fTag.get(), on ? C(cInk) : C(cTxt, 200), r, StringAlignmentCenter);
            if (!on) AddHit(r, segs[i].id);
        }
        cy += 37;
        Text(g, L"Plays even when the game is in exclusive fullscreen", fTag.get(), C(cTxt, 100),
             RectF(ix, cy - 1, iw, 15));
        cy += 14;
        sep();
        Text(g, L"In-game popups", fBody.get(), C(cTxt), RectF(ix, cy, iw - 56, 20));
        const std::wstring ph = L"Borderless / Windowed only · ";
        Text(g, ph, fSmall.get(), C(cTxt, aDim), RectF(ix, cy + 20, iw - 56, 17));
        LinkText(g, L"Test", fSmall.get(), ix + TextW(g, ph, fSmall.get()), cy + 20, 17, ID_TEST);
        Toggle(g, ix + iw - 42, cy + 7, s.cfg.popups, ID_T_POPUPS);
        cy += 37;
        end();
    }

    // ---- General: autostart + advanced ----
    {
        begin(L"GENERAL");
        row(L"Start with Windows", L"Runs silently in the tray at sign-in", ID_T_AUTO, g_auto,
            g_autoBusy || !g_metaLoaded);
        sep();
        Text(g, L"Advanced", fBody.get(), C(cTxt), RectF(ix, cy, iw - 30, 20));
        Text(g, L"Game process and controller filter", fSmall.get(), C(cTxt, aDim), RectF(ix, cy + 20, iw - 40, 17));
        if (g_drawOn) {  // chevron
            Pen p(C(cTxt, g_hover == ID_ADV ? 230 : aDim), 1.8f);
            p.SetStartCap(LineCapRound);
            p.SetEndCap(LineCapRound);
            float cxv = ix + iw - 21, cyv = cy + 18;
            float d = g_advOpen ? -1.f : 1.f;
            PointF pts[3] = {{cxv - 5, cyv - 2.5f * d}, {cxv, cyv + 2.5f * d}, {cxv + 5, cyv - 2.5f * d}};
            g.DrawLines(&p, pts, 3);
        }
        AddHit(RectF(ix, cy - 6, iw, 46), ID_ADV);
        cy += 37;
        if (g_advOpen) {
            auto field = [&](const std::wstring& label, HWND edit, RectF& box) {
                cy += 12;
                Text(g, label, fSmall.get(), C(cTxt, aDim), RectF(ix, cy, iw, 16), StringAlignmentNear,
                     StringAlignmentNear);
                cy += 20;
                box = RectF(ix, cy, iw, 34);
                FillRound(g, box, 8, C(cBg));
                StrokeRound(g, RectF(ix + .5f, cy + .5f, iw - 1, 33), 8,
                            GetFocus() == edit ? C(cCx) : C(cTxt, aLine));
                cy += 34;
            };
            field(L"Game process", g_editProc, g_procBox);
            field(L"Controller name filter (regex)", g_editMatch, g_matchBox);
        }
        end();
    }

    // ---- Activity ----
    {
        begin(L"ACTIVITY");
        size_t n = s.logs.size(), from = n > 10 ? n - 10 : 0;
        // Long lines wrap (up to 3 lines) so error messages are readable in full.
        // Continuation lines are indented past the timestamp.
        const float stampW = TextW(g, L"00:00:00  ", fMono.get());
        for (size_t i = from; i < n; ++i) {
            std::wstring line = Widen(s.logs[i]);
            std::wstring stamp = line.substr(0, std::min<size_t>(10, line.size()));
            std::wstring msg = line.size() > 10 ? line.substr(10) : L"";
            bool last = i + 1 == n;
            RectF bound;
            StringFormat sf(StringFormat::GenericTypographic());
            g.MeasureString(msg.c_str(), -1, fMono.get(), RectF(0, 0, iw - stampW, 1000), &sf, &bound);
            float h = std::min(3.f, std::max(1.f, std::ceil(bound.Height / 17.5f))) * 19;
            Text(g, stamp, fMono.get(), last ? C(cCx) : C(cTxt, 90), RectF(ix, cy, stampW, 19));
            Text(g, msg, fMono.get(), last ? C(cTxt) : C(cTxt, aDim), RectF(ix + stampW, cy + 1, iw - stampW, h),
                 StringAlignmentNear, StringAlignmentNear, true);
            cy += h;
        }
        if (n == 0) cy += 19;
        end();
        y -= gap;
    }

    // ---- Footer: Developed by (logo) cynexc ----
    {
        std::wstring dev = L"Developed by";
        float w1 = TextW(g, dev, fSub.get());
        float wa = TextW(g, L"cyne", fWord.get()), wx = TextW(g, L"x", fWord.get()), wc = TextW(g, L"c", fWord.get());
        float total = w1 + 6 + 18 + 5 + wa + wx + wc;
        float fx = (kW - total) / 2, fy = y + 22, fh = 22;
        BYTE dim = 191;  // footer at 75% opacity
        Text(g, dev, fSub.get(), C(cTxt, dim), RectF(fx, fy, w1 + 4, fh));
        float lx = fx + w1 + 6;
        DrawLogo(g, lx, fy + 2, 18, angle, pulse, cTxt);
        float wx0 = lx + 18 + 5;
        g_logoBox = RectF(lx - 2, fy, 18 + 5 + wa + wx + wc + 8, fh);
        if (g_drawOn) {
            StringFormat sf(StringFormat::GenericTypographic());
            SolidBrush bt(C(cTxt, dim)), bx(C(cCx, xb ? 255 : 90));
            float ty = fy + (fh - fWord->GetHeight(&g)) / 2;
            g.DrawString(L"cyne", -1, fWord.get(), PointF(wx0, ty), &sf, &bt);
            g.DrawString(L"x", -1, fWord.get(), PointF(wx0 + wa, ty), &sf, &bx);
            g.DrawString(L"c", -1, fWord.get(), PointF(wx0 + wa + wx, ty), &sf, &bt);
        }
        // Version + build time, so it's always clear which copy is running.
        std::wstring built = Widen(__DATE__ " " __TIME__);
        for (size_t p; (p = built.find(L"  ")) != std::wstring::npos;) built.erase(p, 1);  // "Dec  9" -> "Dec 9"
        Text(g, L"Version " NFSFIX_VERSION_W L" · built " + built, fTag.get(), C(cTxt, 100),
             RectF(0, fy + fh + 4, kW, 16), StringAlignmentCenter);
        y = fy + fh + 4 + 16 + 22;
    }

    // ---- Dropdown list (drawn last so it sits on top of everything) ----
    if (g_ddOpen && !g_opts.empty()) {
        const float itemH = 50, pad = 6;
        RectF list(g_ddField.X, g_ddField.Y + g_ddField.Height + 6, g_ddField.Width,
                   pad * 2 + itemH * g_opts.size());
        // soft shadow
        for (int i = 3; i >= 1; --i) {
            float f = float(i);
            FillRound(g, RectF(list.X - f, list.Y - f + 3, list.Width + 2 * f, list.Height + 2 * f), 12 + f,
                      Color(BYTE(28 - i * 7), 0, 0, 0));
        }
        FillRound(g, list, 12, C(0x18202B));
        StrokeRound(g, RectF(list.X + .5f, list.Y + .5f, list.Width - 1, list.Height - 1), 12, C(cTxt, 30));
        AddHit(list, ID_DDLIST);  // swallow clicks on the list's padding
        float iy = list.Y + pad;
        for (size_t i = 0; i < g_opts.size(); ++i) {
            int id = ID_DEV + int(i);
            const Opt& o = g_opts[i];
            bool sel = o.id == s.cfg.device;
            RectF r(list.X + pad, iy, list.Width - pad * 2, itemH);
            if (sel || g_hover == id) FillRound(g, r, 8, sel ? C(cCx, g_hover == id ? 34 : 22) : C(cTxt, 16));
            Text(g, o.name, fItem.get(), sel ? C(cCx) : C(cTxt), RectF(r.X + 12, iy + 8, r.Width - 48, 18));
            Text(g, o.sub, fTag.get(), C(cTxt, aDim), RectF(r.X + 12, iy + 27, r.Width - 48, 15));
            if (sel && g_drawOn) {  // check mark
                Pen p(C(cCx), 2);
                p.SetStartCap(LineCapRound);
                p.SetEndCap(LineCapRound);
                p.SetLineJoin(LineJoinRound);
                float kx = r.X + r.Width - 24, ky = iy + itemH / 2;
                PointF pts[3] = {{kx - 5, ky}, {kx - 1.5f, ky + 3.5f}, {kx + 5, ky - 4}};
                g.DrawLines(&p, pts, 3);
            }
            AddHit(r, id);
            iy += itemH;
        }
        g_ddList = list;
        y = std::max(y, list.Y + list.Height + 16);
    }
    g_contentH = y;
}

// ---------- cynexc loading screen ----------
// Shown over the window when it first opens: big animated mark, the wordmark
// with the blinking accent x, and a sliding progress bar. It stays at least
// 0.9 s and until the first device scan is done (max 3 s), then fades out.
void DrawLoader(Graphics& g, float w, float h, float opacity) {
    auto A = [&](BYTE a) { return BYTE(a * opacity); };
    float t = float(GetTickCount() - g_loaderT0) / 1000.f;
    SolidBrush bg(C(cBg, A(255)));
    g.FillRectangle(&bg, 0.f, 0.f, w, h);

    float angle, pulse;
    bool xb;
    AnimPhase(angle, pulse, xb);
    const float logo = 120, wordH = fBig->GetHeight(&g);
    const float total = logo + 28 + wordH + 28 + 4;
    float y = (h - total) / 2;
    // Mark (drawn into a layer so it fades with the loader)
    {
        Bitmap layer(int(logo * g_scale) + 2, int(logo * g_scale) + 2, PixelFormat32bppPARGB);
        Graphics lg(&layer);
        lg.SetSmoothingMode(SmoothingModeAntiAlias);
        lg.ScaleTransform(g_scale, g_scale);
        DrawLogo(lg, 0, 0, logo, angle, pulse, cTxt);
        // halo around the cyan dot
        float ht = std::fmod(t, 1.6f) / 1.6f;
        float hs = 5 * (1 + 1.4f * ht);
        GraphicsState st = lg.Save();
        lg.ScaleTransform(logo / 64, logo / 64);
        lg.TranslateTransform(32, 32);
        lg.RotateTransform(angle);
        SolidBrush hb(C(cCx, BYTE(64 * (1 - ht))));
        lg.FillEllipse(&hb, 23 - hs, -hs, hs * 2, hs * 2);
        lg.Restore(st);
        ColorMatrix cm = {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, opacity, 0, 0, 0, 0, 0, 1};
        ImageAttributes ia;
        ia.SetColorMatrix(&cm);
        GraphicsState st2 = g.Save();
        g.ResetTransform();
        float px = (w - logo) / 2 * g_scale, py = y * g_scale;
        g.DrawImage(&layer, RectF(px, py, float(layer.GetWidth()), float(layer.GetHeight())), 0, 0,
                    float(layer.GetWidth()), float(layer.GetHeight()), UnitPixel, &ia);
        g.Restore(st2);
    }
    y += logo + 28;
    // Wordmark rises in (0.2 s delay, 0.9 s ease-out)
    {
        float r = std::clamp((t - 0.2f) / 0.9f, 0.f, 1.f);
        float e = 1 - std::pow(1 - r, 3.f);
        float rise = 12 * (1 - e);
        float wa = TextW(g, L"cyne", fBig.get()), wx = TextW(g, L"x", fBig.get()), wc = TextW(g, L"c", fBig.get());
        float wx0 = (w - (wa + wx + wc)) / 2;
        StringFormat sf(StringFormat::GenericTypographic());
        SolidBrush bt(C(cTxt, A(BYTE(255 * e)))), bx(C(cCx, A(BYTE((xb ? 255 : 90) * e))));
        g.DrawString(L"cyne", -1, fBig.get(), PointF(wx0, y + rise), &sf, &bt);
        g.DrawString(L"x", -1, fBig.get(), PointF(wx0 + wa, y + rise), &sf, &bx);
        g.DrawString(L"c", -1, fBig.get(), PointF(wx0 + wa + wx, y + rise), &sf, &bt);
    }
    y += wordH + 28;
    // Progress track with a sliding fill (1.4 s loop)
    {
        RectF track((w - 220) / 2, y, 220, 4);
        g_drawOn = true;
        FillRound(g, track, 2, C(cTxt, A(26)));
        float p = std::fmod(t, 1.4f) / 1.4f;
        float e = p < 0.5f ? 4 * p * p * p : 1 - std::pow(-2 * p + 2, 3.f) / 2;
        float fw = 88, fx = track.X + (-1 + 3.5f * e) * fw;
        g.SetClip(track);
        FillRound(g, RectF(fx, track.Y, fw, 4), 2, C(cCx, A(255)));
        g.ResetClip();
    }
}

// ---------- layout / geometry ----------
float MaxScroll() { return std::max(0.f, g_contentH - g_viewH); }

RECT ToPixels(const RectF& r) {
    return {LONG(std::lround(r.X * g_scale)), LONG(std::lround((r.Y - g_scrollY) * g_scale)),
            LONG(std::lround((r.X + r.Width) * g_scale)), LONG(std::lround((r.Y + r.Height - g_scrollY) * g_scale))};
}

void PlaceEdits() {
    auto place = [](HWND e, const RectF& box) {
        if (!g_advOpen) {
            if (IsWindowVisible(e)) ShowWindow(e, SW_HIDE);
            return;
        }
        RECT r = ToPixels(RectF(box.X + 10, box.Y + 8, box.Width - 20, box.Height - 16));
        SetWindowPos(e, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    };
    place(g_editProc, g_procBox);
    place(g_editMatch, g_matchBox);
}

void OnPaint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = std::max<LONG>(1, rc.right), h = std::max<LONG>(1, rc.bottom);
    g_viewH = h / g_scale;

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    {
        Graphics g(mem);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.Clear(C(cBg));
        g.ScaleTransform(g_scale, g_scale);

        Snapshot snap = TakeSnapshot();
        g_drawOn = false;  // layout pass: compute card heights + content height
        DrawPage(g, snap);
        if (g_ddReveal && g_ddOpen) {  // make sure the whole list is visible
            g_ddReveal = false;
            float bottom = g_ddList.Y + g_ddList.Height + 12;
            if (bottom > g_scrollY + g_viewH) g_scrollY = bottom - g_viewH;
        }
        g_scrollY = std::clamp(g_scrollY, 0.f, MaxScroll());
        g.TranslateTransform(0, -g_scrollY);
        g_drawOn = true;
        DrawPage(g, snap);

        // Scrollbar
        if (MaxScroll() > 0 && !g_loaderOn) {
            g.ResetTransform();
            float trackH = float(h), thumbH = std::max(40.f * g_scale, trackH * g_viewH / g_contentH);
            float thumbY = (trackH - thumbH) * (g_scrollY / MaxScroll());
            FillRound(g, RectF(w - 8 * g_scale, thumbY + 2, 5 * g_scale, thumbH - 4), 3 * g_scale, C(cTxt, 38));
        }
        if (g_loaderOn) {
            DWORD now = GetTickCount(), el = now - g_loaderT0;
            if (!g_loaderReadyAt && ((g_metaLoaded && el >= 900) || el >= 3000)) g_loaderReadyAt = now;
            float op = g_loaderReadyAt ? 1 - float(now - g_loaderReadyAt) / 400.f : 1;
            if (op <= 0) {
                g_loaderOn = false;
            } else {
                g.ResetTransform();
                g.ScaleTransform(g_scale, g_scale);
                DrawLoader(g, kW, float(h) / g_scale, op);
            }
        }
    }
    BitBlt(hdc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
           ps.rcPaint.bottom - ps.rcPaint.top, mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
    PlaceEdits();
}

int HitTest(int px, int py) {
    if (g_loaderOn) return ID_NONE;
    PointF p(px / g_scale, py / g_scale + g_scrollY);
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
        if (it->r.Contains(p)) return it->id;
    return ID_NONE;
}

// ---------- actions ----------
void Redraw() { InvalidateRect(g_hwnd, nullptr, FALSE); }

template <class F>
void EditCfg(F f) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        f(g_cfg);
        SaveCfg();
    }
    Redraw();
}

void StartMeta() {
    if (g_scanning) return;
    g_scanning = true;
    Redraw();
    HWND hwnd = g_hwnd;
    std::thread([hwnd] {
        auto* r = new MetaResult{ListDevices(), AutostartOn()};
        if (!PostMessageW(hwnd, WM_META, 0, (LPARAM)r)) delete r;
    }).detach();
}

void SetDelayFromX(int px) {
    float xd = px / g_scale;
    float t = std::clamp((xd - g_sliderTrack.X) / g_sliderTrack.Width, 0.f, 1.f);
    int v = 5 + int(std::lround(t * 115 / 5)) * 5;
    bool changed;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        changed = g_cfg.delay != v;
        g_cfg.delay = v;
    }
    if (changed) Redraw();
}

void FixNow() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_phase == "fixing") return;
    }
    std::thread([] { Replug("manual"); }).detach();
}

void QuitApp() {
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    ExitProcess(0);
}

void ConfirmQuit() {
    if (MessageBoxW(g_hwnd, L"Stop the background watcher? Auto-fix will not run until you open the app again.",
                    L"NFS Controller Fix", MB_YESNO | MB_ICONQUESTION) == IDYES)
        QuitApp();
}

void OnClick(int id) {
    switch (id) {
        case ID_FIX: FixNow(); break;
        case ID_QUIT: ConfirmQuit(); break;
        case ID_T_ENABLED: EditCfg([](Settings& s) { s.enabled = !s.enabled; }); break;
        case ID_T_POPUPS: EditCfg([](Settings& s) { s.popups = !s.popups; }); break;
        case ID_T_AUTO: {
            if (g_autoBusy) break;
            g_autoBusy = true;
            bool want = !g_auto;
            g_auto = want;  // optimistic
            Redraw();
            HWND hwnd = g_hwnd;
            std::thread([hwnd, want] {
                std::string err;
                bool ok = SetAutostart(want, err);
                if (!ok) Logf("Autostart error: " + err);
                else if (want) Logf("Autostart enabled \xE2\x80\x94 runs in background at sign-in.");
                else Logf("Autostart disabled.");
                PostMessageW(hwnd, WM_AUTODONE, AutostartOn() ? 1 : 0, 0);
            }).detach();
            break;
        }
        case ID_TEST: Toast("Popup test", "This is how in-game messages will look.", ToastInfo); break;
        case ID_SND_VOICE: EditCfg([](Settings& s) { s.sound = "voice"; }); PlayAlertAs("voice", ToastOK, "Controller fixed successfully."); break;
        case ID_SND_CHIME: EditCfg([](Settings& s) { s.sound = "chime"; }); PlayAlertAs("chime", ToastOK, ""); break;
        case ID_SND_OFF: EditCfg([](Settings& s) { s.sound = "off"; }); break;
        case ID_SNDTEST: PlayAlert(ToastOK, "Controller fixed successfully."); break;
        case ID_SNDFOLDER: OpenSoundsFolder(); break;
        case ID_ADV:
            g_advOpen = !g_advOpen;
            if (!g_advOpen) SetFocus(g_hwnd);
            Redraw();
            break;
        case ID_RESCAN:
            g_ddOpen = false;
            StartMeta();
            break;
        case ID_DD:
            g_ddOpen = !g_ddOpen;
            g_ddReveal = g_ddOpen;
            Redraw();
            break;
        case ID_DDLIST: break;
        default:
            if (id >= ID_DEV && id - ID_DEV < int(g_opts.size())) {
                std::string v = g_opts[id - ID_DEV].id;
                g_ddOpen = false;
                EditCfg([&](Settings& s) { s.device = v; });
            }
    }
}

std::string EditText(HWND e) {
    int n = GetWindowTextLengthW(e);
    std::wstring w(n + 1, L'\0');
    GetWindowTextW(e, w.data(), n + 1);
    w.resize(n);
    return Trim(Narrow(w));
}

void SaveEdits() {
    std::string proc = EditText(g_editProc), match = EditText(g_editMatch);
    EditCfg([&](Settings& s) {
        s.process = proc.empty() ? kDefaultProcess : proc;
        s.match = match;
    });
}

// ---------- window plumbing ----------
// Loads the embedded Space Grotesk files for GDI+ (and for GDI, used by the edit boxes).
void LoadEmbeddedFonts() {
    g_fonts = new PrivateFontCollection;
    for (int id : {IDR_FONT_REGULAR, IDR_FONT_MEDIUM, IDR_FONT_SEMIBOLD}) {
        HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(id), RT_RCDATA);
        if (!r) continue;
        void* data = LockResource(LoadResource(g_inst, r));
        DWORD size = SizeofResource(g_inst, r);
        g_fonts->AddMemoryFont(data, INT(size));  // resource memory lives as long as the process
        DWORD n = 0;
        AddFontMemResourceEx(data, size, nullptr, &n);
    }
}

std::unique_ptr<FontFamily> Family(const wchar_t* name, const wchar_t* fallback) {
    auto f = std::make_unique<FontFamily>(name, g_fonts);
    if (f->GetLastStatus() != Ok || !f->IsAvailable()) f = std::make_unique<FontFamily>(fallback);
    return f;
}

void MakeFonts() {
    LoadEmbeddedFonts();
    g_famUI = Family(L"Space Grotesk", L"Segoe UI");
    g_famMed = Family(L"Space Grotesk Medium", L"Segoe UI Semibold");
    g_famSemi = Family(L"Space Grotesk SemiBold", L"Segoe UI Semibold");
    g_famMono = std::make_unique<FontFamily>(L"Consolas");
    auto mk = [](FontFamily* f, float px, int style = FontStyleRegular) {
        return std::make_unique<Font>(f, px, style, UnitPixel);
    };
    fBig = mk(g_famSemi.get(), 48);
    fTitle = mk(g_famSemi.get(), 19);
    fSub = mk(g_famUI.get(), 12);
    fStatus = mk(g_famSemi.get(), 16);
    fBody = mk(g_famMed.get(), 14);
    fSmall = mk(g_famUI.get(), 12);
    fLabel = mk(g_famSemi.get(), 11);
    fBtn = mk(g_famSemi.get(), 14);
    fMono = mk(g_famMono.get(), 12);
    fWord = mk(g_famSemi.get(), 15);
    fTag = mk(g_famMed.get(), 11);
    fItem = mk(g_famUI.get(), 13);
}

void MakeEditFont() {
    if (g_editFont) DeleteObject(g_editFont);
    g_editFont = CreateFontW(-int(std::lround(13 * g_scale)), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             CLEARTYPE_QUALITY, 0, L"Space Grotesk");
    SendMessageW(g_editProc, WM_SETFONT, (WPARAM)g_editFont, TRUE);
    SendMessageW(g_editMatch, WM_SETFONT, (WPARAM)g_editFont, TRUE);
}

// The exe's icon resource (cynexc mark, see tools/make_icon.cpp) at the size asked for.
HICON AppIcon(int size) {
    return (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, size, size, LR_DEFAULTCOLOR);
}

void AddTray() {
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_iconSmall;
    wcscpy_s(g_nid.szTip, L"NFS Controller Fix v" NFSFIX_VERSION_W L" — watching for the game");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void TrayBalloon(const wchar_t* title, const wchar_t* text) {
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    wcscpy_s(n.szInfoTitle, title);
    wcscpy_s(n.szInfo, text);
    n.dwInfoFlags = NIIF_NONE | NIIF_RESPECT_QUIET_TIME;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

void ShowMain() {
    if (!g_loaderShown) {
        g_loaderShown = g_loaderOn = true;
        g_loaderT0 = GetTickCount();
    }
    if (IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    else ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    g_clipsOk = CustomClipsPresent();
    if (!g_metaLoaded) StartMeta();
    Redraw();
}

void TrayMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, MENU_OPEN, L"Open");
    bool fixing;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        fixing = g_phase == "fixing";
    }
    AppendMenuW(m, MF_STRING | (fixing ? MF_GRAYED : 0), MENU_FIX, L"Fix controller now");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, MENU_QUIT, L"Quit");
    SetMenuDefaultItem(m, MENU_OPEN, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, g_hwnd, nullptr);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == MENU_OPEN) ShowMain();
    else if (cmd == MENU_FIX) FixNow();
    else if (cmd == MENU_QUIT) QuitApp();
}

SIZE WindowSizeFor(float clientH) {
    RECT r{0, 0, LONG(std::lround(kW * g_scale)), LONG(std::lround(clientH * g_scale))};
    UINT dpi = UINT(std::lround(g_scale * 96));
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX, FALSE, 0, dpi);
    return {r.right - r.left, r.bottom - r.top};
}

void ApplyDarkTitle(HWND hwnd) {
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof dark);
    COLORREF cap = RGB(0x0B, 0x0F, 0x14);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof cap);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_SHOWME && WM_SHOWME) { ShowMain(); return 0; }
    if (msg == WM_QUITME && WM_QUITME) { QuitApp(); return 0; }
    if (msg == WM_TASKBARCREATED && WM_TASKBARCREATED) { AddTray(); return 0; }
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            ApplyDarkTitle(hwnd);
            DWORD es = WS_CHILD | ES_AUTOHSCROLL | WS_TABSTOP;
            g_editProc = CreateWindowExW(0, L"EDIT", nullptr, es, 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)ID_EDIT_PROC,
                                         g_inst, nullptr);
            g_editMatch = CreateWindowExW(0, L"EDIT", nullptr, es, 0, 0, 10, 10, hwnd,
                                          (HMENU)(INT_PTR)ID_EDIT_MATCH, g_inst, nullptr);
            {
                std::lock_guard<std::mutex> lk(g_mu);
                SetWindowTextW(g_editProc, Widen(g_cfg.process).c_str());
                SetWindowTextW(g_editMatch, Widen(g_cfg.match).c_str());
            }
            MakeEditFont();
            SetTimer(hwnd, TIMER_STATE, 400, nullptr);
            SetTimer(hwnd, TIMER_ANIM, 50, nullptr);
            ChangeWindowMessageFilterEx(hwnd, WM_SHOWME, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, WM_QUITME, MSGFLT_ALLOW, nullptr);
            ChangeWindowMessageFilterEx(hwnd, WM_TASKBARCREATED, MSGFLT_ALLOW, nullptr);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            OnPaint(hwnd);
            return 0;
        case WM_SIZE:
            Redraw();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
            SIZE s = WindowSizeFor(360);
            mm->ptMinTrackSize = {s.cx, s.cy};
            mm->ptMaxTrackSize.x = s.cx;
            return 0;
        }
        case WM_DPICHANGED: {
            g_scale = HIWORD(wp) / 96.f;
            MakeEditFont();
            auto* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            Redraw();
            return 0;
        }
        case WM_TIMER:
            if (wp == TIMER_STATE) {
                unsigned v = g_stateVersion.load();
                if (v != g_seenVersion) {
                    g_seenVersion = v;
                    if (IsWindowVisible(hwnd)) Redraw();
                }
            } else if (wp == TIMER_ANIM) {
                if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
                    if (g_loaderOn) {
                        InvalidateRect(hwnd, nullptr, FALSE);
                    } else {
                        for (const RectF& b : {g_logoBox, g_headLogoBox}) {
                            RECT r = ToPixels(b);
                            InvalidateRect(hwnd, &r, FALSE);
                        }
                        std::string ph;
                        bool game;
                        {
                            std::lock_guard<std::mutex> lk(g_mu);
                            ph = g_phase;
                            game = g_gameOn;
                        }
                        if (game || ph == "fixing" || ph == "waiting") {  // status dot halo pulses
                            RECT r = ToPixels(RectF(18, g_headLogoBox.Y + g_headLogoBox.Height, kW - 36, 80));
                            InvalidateRect(hwnd, &r, FALSE);
                        }
                    }
                }
            } else if (wp == TIMER_SAVE) {
                KillTimer(hwnd, TIMER_SAVE);
                SaveEdits();
            }
            return 0;
        case WM_MOUSEWHEEL: {
            g_scrollY = std::clamp(g_scrollY - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 56, 0.f, MaxScroll());
            Redraw();
            return 0;
        }
        case WM_MOUSEMOVE: {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            if (!g_tracking) {
                TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&t);
                g_tracking = true;
            }
            if (g_dragSlider) { SetDelayFromX(mx); return 0; }
            int h = HitTest(mx, my);
            if (h != g_hover) { g_hover = h; Redraw(); }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE && g_ddOpen) {
                g_ddOpen = false;
                Redraw();
                return 0;
            }
            break;
        case WM_MOUSELEAVE:
            g_tracking = false;
            if (g_hover != ID_NONE) { g_hover = ID_NONE; Redraw(); }
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            g_pressed = HitTest(mx, my);
            // Clicking anywhere outside an open dropdown just closes it.
            if (g_ddOpen && g_pressed != ID_DD && g_pressed != ID_DDLIST && g_pressed < ID_DEV) {
                g_ddOpen = false;
                g_pressed = ID_NONE;
                Redraw();
                return 0;
            }
            SetCapture(hwnd);
            if (g_pressed == ID_SLIDER) {
                g_dragSlider = true;
                SetDelayFromX(mx);
            }
            Redraw();  // edit focus ring may have changed
            return 0;
        }
        case WM_LBUTTONUP: {
            ReleaseCapture();
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            if (g_dragSlider) {
                g_dragSlider = false;
                EditCfg([](Settings&) {});  // persist the new delay
            } else if (g_pressed != ID_NONE && HitTest(mx, my) == g_pressed) {
                OnClick(g_pressed);
            }
            g_pressed = ID_NONE;
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && (HWND)wp == hwnd) {
                SetCursor(LoadCursorW(nullptr, g_hover != ID_NONE ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_CTLCOLOREDIT: {
            HDC dc = (HDC)wp;
            SetTextColor(dc, RGB(0xF4, 0xF6, 0xF8));
            SetBkColor(dc, RGB(0x0B, 0x0F, 0x14));
            return (LRESULT)g_editBrush;
        }
        case WM_COMMAND:
            if ((LOWORD(wp) == ID_EDIT_PROC || LOWORD(wp) == ID_EDIT_MATCH)) {
                if (HIWORD(wp) == EN_CHANGE) SetTimer(hwnd, TIMER_SAVE, 600, nullptr);
                else if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS) Redraw();
            }
            return 0;
        case WM_META: {
            std::unique_ptr<MetaResult> r(reinterpret_cast<MetaResult*>(lp));
            g_devs = std::move(r->devs);
            if (!g_autoBusy) g_auto = r->autostart;
            g_scanning = false;
            g_metaLoaded = true;
            Redraw();
            return 0;
        }
        case WM_AUTODONE:
            g_auto = wp != 0;
            g_autoBusy = false;
            Redraw();
            return 0;
        case WM_TRAY:
            switch (LOWORD(lp)) {
                case WM_LBUTTONUP:
                case WM_LBUTTONDBLCLK: ShowMain(); break;
                case WM_RBUTTONUP:
                case WM_CONTEXTMENU: TrayMenu(); break;
            }
            return 0;
        case WM_CLOSE:
            g_ddOpen = false;
            ShowWindow(hwnd, SW_HIDE);
            if (!g_trayHintShown) {
                g_trayHintShown = true;
                TrayBalloon(L"Still running in the tray",
                            L"NFS Controller Fix keeps watching for the game. Right-click the tray icon to quit.");
            }
            return 0;
        case WM_ENDSESSION:
            if (wp) Shell_NotifyIconW(NIM_DELETE, &g_nid);
            return 0;
        case WM_DESTROY:
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------- single instance / replacing older versions ----------
// A running copy's window title carries its version ("NFS Controller Fix v2.1.0 — cynexc");
// builds before 2.1.0 have no version in the title.
HWND FindSameVersion() {
    HWND other = FindWindowW(kClass, nullptr);
    if (!other) return nullptr;
    wchar_t t[256]{};
    GetWindowTextW(other, t, 256);
    return wcscmp(t, kTitle) == 0 ? other : nullptr;
}

void ShowExisting(HWND other) {
    DWORD pid = 0;
    GetWindowThreadProcessId(other, &pid);
    AllowSetForegroundWindow(pid);
    PostMessageW(other, WM_SHOWME, 0, 0);
}

std::wstring SelfPath() {
    wchar_t p[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, p, MAX_PATH * 4);
    return std::wstring(p, n);
}

std::wstring DirOf(const std::wstring& p) { return p.substr(0, p.find_last_of(L"\\/")); }

bool IsOurExeName(const wchar_t* name) {  // NFS-Controller-Fix*.exe
    size_t n = wcslen(name);
    return _wcsnicmp(name, L"NFS-Controller-Fix", 18) == 0 && n >= 22 && _wcsicmp(name + n - 4, L".exe") == 0;
}

bool DeleteWithRetry(const std::wstring& path) {
    for (int i = 0; i < 20; ++i) {
        if (DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) return true;
        Sleep(100);  // the process may still be releasing its image
    }
    return false;
}

// Closes every other running copy of this app (any older version, including the
// Go build) and deletes old NFS-Controller-Fix*.exe files that sit next to this one.
// Exe files in other folders are closed but never deleted. Returns a log line or "".
std::string ReplaceOlderCopies() {
#ifdef NFSFIX_NO_ELEVATE
    return {};  // test builds leave real copies alone
#else
    const std::wstring self = SelfPath(), dir = DirOf(self);
    const DWORD selfPid = GetCurrentProcessId();
    int closed = 0, deleted = 0;

    // Ask 2.1+ copies to quit cleanly (removes their tray icon); older ones get terminated.
    if (HWND w = FindWindowW(kClass, nullptr)) PostMessageW(w, WM_QUITME, 0, 0);

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W e{sizeof e};
        for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
            if (e.th32ProcessID == selfPid || !IsOurExeName(e.szExeFile)) continue;
            HANDLE h = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE,
                                   e.th32ProcessID);
            if (!h) continue;
            wchar_t path[MAX_PATH * 4];
            DWORD n = MAX_PATH * 4;
            if (QueryFullProcessImageNameW(h, 0, path, &n) && _wcsicmp(path, self.c_str()) == 0) {
                CloseHandle(h);  // same exe = the launcher that elevated us; it exits on its own
                continue;
            }
            if (WaitForSingleObject(h, 1500) == WAIT_TIMEOUT) {  // give a clean quit a moment
                TerminateProcess(h, 0);
                WaitForSingleObject(h, 3000);
            }
            ++closed;
            CloseHandle(h);
        }
        CloseHandle(snap);
    }

    // Delete old exe files in this folder (e.g. NFS-Controller-Fix.old.exe).
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\NFS-Controller-Fix*.exe").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (_wcsicmp(p.c_str(), self.c_str()) == 0 || !IsOurExeName(fd.cFileName)) continue;
            if (DeleteWithRetry(p)) ++deleted;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }

    std::string msg;
    if (closed) msg += "Closed " + std::to_string(closed) + " older running cop" + (closed == 1 ? "y" : "ies");
    if (deleted)
        msg += (msg.empty() ? "Deleted " : ", deleted ") + std::to_string(deleted) + " old exe file" +
               (deleted == 1 ? "" : "s");
    return msg.empty() ? msg : msg + ".";
#endif
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    g_inst = inst;
    g_t0 = GetTickCount();
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool background = argc > 1 && wcscmp(argv[1], L"--background") == 0;
    LocalFree(argv);

    WM_SHOWME = RegisterWindowMessageW(L"cynexc-nfsfix-show");
    WM_QUITME = RegisterWindowMessageW(L"cynexc-nfsfix-quit");
    WM_TASKBARCREATED = RegisterWindowMessageW(L"TaskbarCreated");

    // This exact version already running? Just show its window.
    if (HWND same = FindSameVersion()) {
        if (!background) ShowExisting(same);
        return 0;
    }
#ifndef NFSFIX_NO_ELEVATE  // test builds only: run the UI without admin rights
    if (!IsAdmin()) {
#else
    if (false) {
#endif
        RelaunchAsAdmin(background);
        return 0;
    }

    // A different (older) version may be running: close it and delete its old exe.
    std::string replaced = ReplaceOlderCopies();

    HANDLE mtx = CreateMutexW(nullptr, TRUE, kMutex);
    if (!mtx || GetLastError() == ERROR_ALREADY_EXISTS) {
        // Another copy of this version started at the same moment: let it win.
        for (int i = 0; i < 20; ++i, Sleep(100))
            if (HWND same = FindSameVersion()) {
                if (!background) ShowExisting(same);
                return 0;
            }
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GdiplusStartupInput gsi;
    GdiplusStartup(&g_gdipToken, &gsi, nullptr);
    MakeFonts();
    g_editBrush = CreateSolidBrush(RGB(0x0B, 0x0F, 0x14));

    LoadCfg();
    {
        std::string proc;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            proc = g_cfg.process;
        }
        Logf(std::string("Started v" NFSFIX_VERSION) + (background ? " in background" : "") + ". Watching for " +
             proc + ".");
        if (!replaced.empty()) Logf(replaced);
    }

    // Size the window for the monitor it will open on.
    POINT origin{0, 0};
    HMONITOR mon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(mon, &mi);
    UINT dpiX = 96, dpiY = 96;
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    if (shcore) {
        using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (auto f = (GetDpiForMonitorFn)GetProcAddress(shcore, "GetDpiForMonitor")) f(mon, 0, &dpiX, &dpiY);
    }
    g_scale = dpiX / 96.f;
    int workH = mi.rcWork.bottom - mi.rcWork.top, workW = mi.rcWork.right - mi.rcWork.left;
    float clientH = std::min(840.f, (workH * 0.9f) / g_scale - 40);
    SIZE ws = WindowSizeFor(clientH);

    g_iconBig = AppIcon(GetSystemMetricsForDpi(SM_CXICON, dpiX));
    g_iconSmall = AppIcon(GetSystemMetricsForDpi(SM_CXSMICON, dpiX));

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = g_iconBig;
    wc.hIconSm = g_iconSmall;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, kClass, kTitle, (WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX) | WS_CLIPCHILDREN,
                                mi.rcWork.left + (workW - ws.cx) / 2, mi.rcWork.top + (workH - ws.cy) / 2, ws.cx,
                                ws.cy, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    AddTray();
    StartWatcher();
    if (!background) ShowMain();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && (msg.hwnd == g_editProc || msg.hwnd == g_editMatch)) {
            SetFocus(msg.hwnd == g_editProc ? g_editMatch : g_editProc);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(g_gdipToken);
    return 0;
}
