// Draws the app icon (the cynexc mark on a dark rounded tile) and writes
// src/app.ico with PNG images at every size Windows asks for.
//   cl /EHsc /O2 tools\make_icon.cpp /Fe:build\make_icon.exe && build\make_icon.exe src\app.ico
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objidl.h>
#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>
#include <shlwapi.h>

#include <cstdio>
#include <vector>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shlwapi.lib")

using namespace Gdiplus;

static Color C(unsigned hex, BYTE a = 255) { return Color(a, (hex >> 16) & 0xFF, (hex >> 8) & 0xFF, hex & 0xFF); }

static void RoundPath(GraphicsPath& p, RectF r, float rad) {
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

// Same geometry as the in-app mark (viewBox 64): ring, open arc + cyan dot, core.
static void Draw(Graphics& g, int size) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.Clear(Color(0, 0, 0, 0));
    g.ScaleTransform(size / 64.f, size / 64.f);
    bool tiny = size <= 24;  // fewer details, thicker strokes at small sizes

    // Tile: dark with a slight top highlight and a faint cyan rim.
    RectF tile(1, 1, 62, 62);
    GraphicsPath tp;
    RoundPath(tp, tile, tiny ? 12 : 14);
    LinearGradientBrush lg(PointF(0, 0), PointF(0, 64), C(0x16202B), C(0x0B0F14));
    g.FillPath(&lg, &tp);
    if (!tiny) {
        Pen rim(C(0x22D3EE, 70), 1.2f);
        g.DrawPath(&rim, &tp);
    }

    // Mark, scaled to fill the tile.
    float k = tiny ? 1.0f : 0.86f;
    g.TranslateTransform(30, 32);
    g.ScaleTransform(k, k);
    g.TranslateTransform(-32, -32);
    float sw = tiny ? 8.5f : 7;
    Pen ring(C(0xF4F6F8, tiny ? 50 : 34), sw);
    g.DrawEllipse(&ring, 10.f, 10.f, 44.f, 44.f);
    Pen arc(C(0xF4F6F8), sw);
    arc.SetStartCap(LineCapRound);
    arc.SetEndCap(LineCapRound);
    g.DrawArc(&arc, 10.f, 10.f, 44.f, 44.f, 40.f, 280.f);
    if (!tiny) {  // glow behind the dot
        for (int i = 3; i >= 1; --i) {
            float r = 5 + i * 2.2f;
            SolidBrush gb(C(0x22D3EE, BYTE(26)));
            g.FillEllipse(&gb, 55 - r, 32 - r, r * 2, r * 2);
        }
    }
    SolidBrush dot(C(0x22D3EE));
    float dr = tiny ? 6.f : 5.5f;
    g.FillEllipse(&dot, 55 - dr, 32 - dr, dr * 2, dr * 2);
    SolidBrush core(C(0xF4F6F8));
    float cr = tiny ? 5.f : 4.5f;
    g.FillEllipse(&core, 32 - cr, 32 - cr, cr * 2, cr * 2);
}

static bool PngEncoder(CLSID* clsid) {
    UINT n = 0, bytes = 0;
    GetImageEncodersSize(&n, &bytes);
    std::vector<BYTE> buf(bytes);
    auto* codecs = reinterpret_cast<ImageCodecInfo*>(buf.data());
    GetImageEncoders(n, bytes, codecs);
    for (UINT i = 0; i < n; ++i)
        if (wcscmp(codecs[i].MimeType, L"image/png") == 0) { *clsid = codecs[i].Clsid; return true; }
    return false;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) { fwprintf(stderr, L"usage: make_icon out.ico [preview.png]\n"); return 2; }
    ULONG_PTR tok;
    GdiplusStartupInput gsi;
    GdiplusStartup(&tok, &gsi, nullptr);
    CLSID png;
    if (!PngEncoder(&png)) return 1;

    const int sizes[] = {16, 20, 24, 32, 40, 48, 64, 128, 256};
    std::vector<std::vector<BYTE>> images;
    for (int s : sizes) {
        Bitmap bmp(s, s, PixelFormat32bppARGB);
        {
            Graphics g(&bmp);
            Draw(g, s);
        }
        IStream* st = SHCreateMemStream(nullptr, 0);
        bmp.Save(st, &png, nullptr);
        STATSTG stat{};
        st->Stat(&stat, STATFLAG_NONAME);
        std::vector<BYTE> data(size_t(stat.cbSize.QuadPart));
        LARGE_INTEGER zero{};
        st->Seek(zero, STREAM_SEEK_SET, nullptr);
        ULONG got = 0;
        st->Read(data.data(), ULONG(data.size()), &got);
        st->Release();
        images.push_back(std::move(data));
        if (s == 256 && argc > 2) bmp.Save(argv[2], &png, nullptr);
    }

    FILE* f = _wfopen(argv[1], L"wb");
    if (!f) return 1;
    auto w16 = [&](WORD v) { fwrite(&v, 2, 1, f); };
    auto w32 = [&](DWORD v) { fwrite(&v, 4, 1, f); };
    const int n = int(std::size(sizes));
    w16(0); w16(1); w16(WORD(n));  // ICONDIR
    DWORD offset = 6 + 16 * n;
    for (int i = 0; i < n; ++i) {  // ICONDIRENTRY
        BYTE wh = sizes[i] >= 256 ? 0 : BYTE(sizes[i]);
        fputc(wh, f); fputc(wh, f); fputc(0, f); fputc(0, f);
        w16(1); w16(32);
        w32(DWORD(images[i].size()));
        w32(offset);
        offset += DWORD(images[i].size());
    }
    for (auto& im : images) fwrite(im.data(), 1, im.size(), f);
    fclose(f);
    GdiplusShutdown(tok);
    wprintf(L"wrote %s (%d sizes)\n", argv[1], n);
    return 0;
}
