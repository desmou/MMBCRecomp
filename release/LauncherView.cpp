// The launcher's window: its pages, controls and artwork, all drawn here. It shows before the player has chosen a disc.
#define NOMINMAX
#include "LauncherView.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <objidl.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include "channel.h"

namespace launcher_view {
namespace {
using namespace Gdiplus;
constexpr int canvas_w = 1000, canvas_h = 570;
constexpr int left = 322;
// Battle & Chase: the Mega Man launchers' night blue, with a racing red where the others have cyan.
constexpr COLORREF background = RGB(10, 16, 38), panel = RGB(15, 23, 52), input = RGB(23, 33, 68);
constexpr COLORREF white = RGB(238, 242, 252), secondary = RGB(168, 180, 214), cyan = RGB(255, 92, 84);
constexpr COLORREF gold = RGB(255, 196, 64), ink = RGB(23, 27, 33), footer = RGB(14, 22, 50);
constexpr COLORREF blue = RGB(92, 160, 255);
struct Element {
    HWND window;
    Page page;
    int id, x, y, w, h;
    bool combo;
};
std::vector<Element> elements;
HWND main_window;
Page page = Page::Home;
bool is_installed, is_current, package_only, portable_mode, high_contrast;
int offset_x, offset_y;
double scale = 1, font_scale;
HBRUSH panel_brush, input_brush, footer_brush;
HFONT body_font, action_font, title_font, heading_font, mono_font;
ULONG_PTR graphics_token;
constexpr float pi = 3.14159265f;

struct Artwork {
    struct Release { void operator()(IStream* stream) const { stream->Release(); } };
    // GDI+ may read from the stream for the lifetime of the image.
    std::unique_ptr<IStream, Release> stream;
    std::unique_ptr<Image> image;

    void load(int id) {
        HMODULE module = GetModuleHandleW(nullptr);
        HRSRC entry = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
        if (!entry) return;
        const auto* bytes = static_cast<const BYTE*>(LockResource(LoadResource(module, entry)));
        if (!bytes) return;
        stream.reset(SHCreateMemStream(bytes, SizeofResource(module, entry)));
        if (stream) image.reset(Image::FromStream(stream.get()));
        if (!image || image->GetLastStatus() != Ok || !image->GetWidth() || !image->GetHeight())
            clear();
    }
    void clear() {
        image.reset();
        stream.reset();
    }
};
Artwork backdrop, title_logo;

int px(int n) { return static_cast<int>(std::lround(n * scale)); }
RECT place(int x, int y, int w, int h) {
    return {offset_x + px(x), offset_y + px(y), offset_x + px(x + w), offset_y + px(y + h)};
}
COLORREF color(COLORREF normal, int system) { return high_contrast ? GetSysColor(system) : normal; }
Color tint(COLORREF c, BYTE a = 255) { return Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

void text(HDC dc, RECT bounds, HFONT font, const wchar_t* value, COLORREF fg,
          UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    auto old = SelectObject(dc, font);
    SetTextColor(dc, fg);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, value, -1, &bounds, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}
void print(HDC dc, int x, int y, int w, int h, HFONT font, const wchar_t* value, COLORREF fg) {
    text(dc, place(x, y, w, h), font, value, color(fg, COLOR_WINDOWTEXT));
}
void fill(Gdiplus::Graphics& g, const Color& c, float x, float y, float w, float h) {
    SolidBrush b(c);
    g.FillRectangle(&b, x, y, w, h);
}
void line(Gdiplus::Graphics& g, const Color& c, float width, float x, float y, float xx, float yy) {
    Pen pen(c, width);
    g.DrawLine(&pen, x, y, xx, yy);
}
void shape(Gdiplus::Graphics& g, const Color& c, std::initializer_list<PointF> points) {
    SolidBrush b(c);
    g.FillPolygon(&b, points.begin(), static_cast<INT>(points.size()));
}

// The launcher's emblem, around (x, y), about 56 units across at size 1: a racing wheel with a lightning bolt across it
// (an original design; release/launcher_icon.py draws the same shapes for the icon).
const PointF bolt[] = {{7, -28}, {-9, 3}, {-1, 3}, {-7, 28}, {11, -5}, {3, -5}};
void emblem(Gdiplus::Graphics& g, float x, float y, float size, float angle) {
    const auto saved = g.Save();
    g.TranslateTransform(x, y);
    g.RotateTransform(angle);
    g.ScaleTransform(size, size);
    SolidBrush tyre(Color(255, 225, 233, 255)), gap(Color(255, 14, 22, 52)), rim(Color(255, 46, 104, 214));
    g.FillEllipse(&tyre, -22.f, -22.f, 44.f, 44.f);
    g.FillEllipse(&gap, -17.f, -17.f, 34.f, 34.f);
    g.FillEllipse(&rim, -15.f, -15.f, 30.f, 30.f);
    for (int i = 0; i < 5; ++i) {
        const float a = (i * 72 - 90) * pi / 180;
        line(g, Color(255, 14, 22, 52), 2.4f, 0, 0, std::cos(a) * 15, std::sin(a) * 15);
    }
    g.FillEllipse(&tyre, -4.f, -4.f, 8.f, 8.f);
    PointF shade[6];
    for (int i = 0; i < 6; ++i) shade[i] = PointF(bolt[i].X * 1.16f + .6f, bolt[i].Y * 1.1f + .6f);
    SolidBrush outline(Color(255, 14, 22, 52)), flash(Color(255, 255, 200, 56));
    g.FillPolygon(&outline, shade, 6);
    g.FillPolygon(&flash, bolt, 6);
    line(g, Color(200, 255, 240, 190), .5f, bolt[0].X, bolt[0].Y, bolt[1].X, bolt[1].Y);
    g.Restore(saved);
}

void input_devices(Gdiplus::Graphics& g) {
    const Color stroke = tint(color(cyan, COLOR_WINDOWTEXT));
    Pen outline(stroke, 2);
    for (float x : {375.f, 661.f}) {
        fill(g, tint(color(input, COLOR_WINDOW)), x, 132, 270, device_cards_bottom - 132);
        line(g, tint(color(RGB(48, 62, 104), COLOR_WINDOWTEXT)), 1, x, device_cards_bottom, x + 270, device_cards_bottom);
    }
    g.DrawRectangle(&outline, 392, 150, 47, 24);
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < 6; ++col)
            fill(g, stroke, 396.f + col * 6, 154.f + row * 5, 3, 2);
    fill(g, stroke, 405, 167, 21, 2);
    GraphicsPath pad;
    pad.AddBezier(677, 166, 681, 145, 685, 147, 694, 151);
    pad.AddLine(694, 151, 705, 151);
    pad.AddBezier(705, 151, 716, 146, 719, 149, 722, 167);
    pad.AddBezier(722, 167, 723, 176, 717, 176, 709, 167);
    pad.AddLine(709, 167, 691, 167);
    pad.AddBezier(691, 167, 682, 177, 675, 175, 677, 166);
    g.DrawPath(&outline, &pad);
    line(g, stroke, 1.6f, 683, 158, 693, 158);
    line(g, stroke, 1.6f, 688, 154, 688, 162);
    SolidBrush a(stroke);
    g.FillEllipse(&a, 710, 155, 3, 3);
    g.FillEllipse(&a, 715, 159, 3, 3);
}

// The Home page's picture: a course running to the horizon, with kerbs, a dashed centre line and boost arrows, below
// a speedometer dial that holds the emblem.
void hero(Gdiplus::Graphics& g) {
    const auto zone = g.Save();
    g.SetClip(RectF(345, 19, 630, 474));
    LinearGradientBrush wash(RectF(345, 19, 630, 475), Color(255, 20, 30, 68), Color(255, 11, 16, 40), 35.0f);
    g.FillRectangle(&wash, 345, 19, 630, 474);
    for (int x = 345; x < 975; x += 28)
        for (int y = 25; y < 300; y += 28)
            fill(g, Color(68, 96, 120, 190), float(x), float(y), 1.2f, 1.2f);
    // Speed streaks either side of the dial.
    const float streaks[][3] = {{70, 380, 492}, {96, 404, 470}, {140, 362, 452}, {252, 390, 488}, {86, 842, 958},
                                {118, 866, 946}, {176, 852, 970}, {226, 838, 920}};
    for (const auto& s : streaks)
        line(g, Color(90, 120, 160, 255), 1.2f, s[1], s[0], s[2], s[0]);

    // The course. t runs from 0 at the horizon to 1 at the bottom edge; kerb blocks shorten towards the horizon.
    const float hx = 700, hy = 304, half_top = 14, left_bottom = 520, right_bottom = 980, bottom = 493;
    auto at = [&](float from, float to, float t) { return from + (to - from) * t; };
    for (int x = 115; x < 1300; x += 55)
        line(g, Color(46, 72, 92, 160), 1, hx + (x - hx) * .26f, hy, float(x), bottom);
    shape(g, Color(120, 28, 36, 70), {{hx - half_top, hy}, {hx + half_top, hy}, {right_bottom, bottom}, {left_bottom, bottom}});
    for (int k = 0; k < 14; ++k) {
        const float t0 = (k / 14.f) * (k / 14.f), t1 = ((k + 1) / 14.f) * ((k + 1) / 14.f);
        const float y0 = at(hy, bottom, t0), y1 = at(hy, bottom, t1), w0 = 2 + 26 * t0, w1 = 2 + 26 * t1;
        const BYTE fade = BYTE(190 - 120 * t0);
        const Color kerb = k % 2 ? Color(fade, 232, 238, 252) : Color(fade, 255, 92, 84);
        const float l0 = at(hx - half_top, left_bottom, t0), l1 = at(hx - half_top, left_bottom, t1);
        const float r0 = at(hx + half_top, right_bottom, t0), r1 = at(hx + half_top, right_bottom, t1);
        shape(g, kerb, {{l0, y0}, {l1, y1}, {l1 - w1, y1}, {l0 - w0, y0}});
        shape(g, kerb, {{r0, y0}, {r1, y1}, {r1 + w1, y1}, {r0 + w0, y0}});
        if (k % 2 == 0) {
            const float c0 = (l0 + r0) / 2, c1 = (l1 + r1) / 2, d0 = .6f + 3 * t0, d1 = .6f + 3 * t1;
            shape(g, Color(BYTE(fade / 2 + 30), 255, 214, 120), {{c0 - d0, y0}, {c0 + d0, y0}, {c1 + d1, y1}, {c1 - d1, y1}});
        }
    }
    // Boost arrows on the course.
    for (int n = 0; n < 3; ++n) {
        const float t = .30f + n * .07f, y = at(hy, bottom, t), cx = at(hx, (left_bottom + right_bottom) / 2, t) + 46 * t;
        const float w = 12 + 30 * t, h = 4 + 8 * t;
        shape(g, Color(110, 255, 196, 64), {{cx - w, y + h}, {cx, y}, {cx + w, y + h}, {cx + w * .55f, y + h}, {cx, y + h * .45f},
                                           {cx - w * .55f, y + h}});
    }
    line(g, Color(140, 255, 120, 110), 1, 345, hy, 975, hy);

    // The dial: a glow, a speedometer ring with its red zone, ticks and needle, and the emblem in the middle.
    const float cx = 667, cy = 178;
    GraphicsPath halo_path;
    halo_path.AddEllipse(cx - 175, cy - 150, 350.f, 300.f);
    PathGradientBrush halo(&halo_path);
    halo.SetCenterColor(Color(120, 150, 36, 70));
    Color edge(0, 20, 30, 68);
    INT count = 1;
    halo.SetSurroundColors(&edge, &count);
    g.FillPath(&halo, &halo_path);
    Pen ring(Color(170, 70, 96, 160), 1.25f), redline(Color(235, 255, 92, 84), 3), light(Color(210, 150, 190, 255), 2.3f);
    g.DrawArc(&ring, cx - 124, cy - 124, 248.f, 248.f, 135, 270);
    g.DrawArc(&light, cx - 130, cy - 130, 260.f, 260.f, 140, 60);
    g.DrawArc(&redline, cx - 130, cy - 130, 260.f, 260.f, 345, 55);
    for (int i = 0; i <= 54; ++i) {
        const float a = (135 + i * 5) * pi / 180, length = i % 6 == 0 ? 10.0f : 4.0f;
        const float cs = std::cos(a), sn = std::sin(a);
        const Color tick = i >= 42 ? Color(i % 6 == 0 ? 220 : 120, 255, 92, 84) : Color(i % 6 == 0 ? 170 : 80, 140, 170, 230);
        line(g, tick, 1, cx + cs * 110, cy + sn * 110, cx + cs * (110 - length), cy + sn * (110 - length));
    }
    const float needle = 372 * pi / 180;
    line(g, Color(230, 255, 92, 84), 2.5f, cx, cy, cx + std::cos(needle) * 96, cy + std::sin(needle) * 96);
    emblem(g, cx, cy, 2.6f, 0);
    g.Restore(zone);
    // A dark fade at the bottom, under the page's own text.
    LinearGradientBrush fade(RectF(345, 372, 630, 122), Color(0, 15, 23, 52), Color(205, 15, 23, 52), 90.0f);
    g.FillRectangle(&fade, 345.f, 373.f, 630.f, 120.f);
}
void frame(Gdiplus::Graphics& g) {
    Color edge = tint(color(RGB(46, 60, 102), COLOR_WINDOWTEXT)), accent = tint(color(cyan, COLOR_HIGHLIGHT));
    fill(g, tint(color(panel, COLOR_WINDOW)), 345, 19, 630, 474);
    if (page == Page::Home && !high_contrast) {
        if (backdrop.image)
            g.DrawImage(backdrop.image.get(), RectF(345, 19, 630, 630 * 9.f / 16));
        else
            hero(g);
    }
    Pen outline(edge, 1);
    g.DrawRectangle(&outline, 345, 19, 630, 474);
    line(g, accent, 2, 345, 41, 345, 19);
    line(g, accent, 2, 345, 19, 386, 19);
    line(g, edge, 1, 956, 493, 975, 474);
    if (page != Page::Home)
        line(g, edge, 1, 373, 103, 947, 103);
}
const wchar_t* name_of(Page which) {
    switch (which) {
    case Page::Home:
        return L"Home";
    case Page::Display:
    case Page::Picture:
        return L"Graphics";
    case Page::Game:
        return L"Game settings";
    case Page::Controls:
        return L"Controls";
    case Page::Build:
        return L"Build & updates";
    default:
        return L"";
    }
}
bool graphics_page() { return page == Page::Display || page == Page::Picture; }
bool active(int id) {
    return (id == Home && page == Page::Home) || (id == Graphics && graphics_page()) ||
           (id == Game && page == Page::Game) || (id == Controls && page == Page::Controls) ||
           (id == Build && page == Page::Build) || (id == Display && page == Page::Display) ||
           (id == Picture && page == Page::Picture);
}
bool visible(const Element& e) {
    if (e.id == 1)
        return is_installed;
    if (e.id == 106)
        return !is_installed;
    if (e.id == 103)
        return package_only || (is_installed && !is_current);
    if (e.id >= Display && e.id <= Picture)
        return graphics_page();
    return e.page == Page::All || e.page == page;
}

LRESULT CALLBACK hover_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_MOUSEMOVE && !GetPropW(h, L"MMBC.Hover")) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
        if (TrackMouseEvent(&track))
            SetPropW(h, L"MMBC.Hover", reinterpret_cast<HANDLE>(1));
        InvalidateRect(h, nullptr, FALSE);
    } else if (msg == WM_MOUSELEAVE) {
        RemovePropW(h, L"MMBC.Hover");
        InvalidateRect(h, nullptr, FALSE);
    } else if (msg == WM_NCDESTROY) {
        RemovePropW(h, L"MMBC.Hover");
        RemoveWindowSubclass(h, hover_proc, id);
    }
    return DefSubclassProc(h, msg, wp, lp);
}

void refresh_fonts() {
    if (font_scale == scale)
        return;
    auto make = [](const wchar_t* face, int height, int weight, bool italic = false) {
        return CreateFontW(-px(height), 0, 0, 0, weight, italic, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    HFONT old[] = {body_font, action_font, title_font, heading_font, mono_font};
    body_font = make(L"Segoe UI", 15, FW_NORMAL);
    action_font = make(L"Bahnschrift", 19, FW_BOLD);
    title_font = make(L"Segoe UI", 48, FW_BLACK, true);
    heading_font = make(L"Bahnschrift", 31, FW_BOLD);
    mono_font = make(L"Consolas", 14, FW_NORMAL);
    for (auto& e : elements)
        SendMessageW(e.window, WM_SETFONT, reinterpret_cast<WPARAM>(body_font), FALSE);
    for (auto h : old)
        if (h)
            DeleteObject(h);
    font_scale = scale;
}
HWND add(Page which, const wchar_t* cls, const wchar_t* title, int id, DWORD style, int x, int y, int w, int h,
         bool combo = false) {
    HWND child =
        CreateWindowExW(0, cls, title, WS_CHILD | style, 0, 0, 1, 1, main_window,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (!child)
        throw std::runtime_error("Windows could not create a launcher control.");
    elements.push_back({child, which, id, x, y, w, h, combo});
    if (body_font)
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(body_font), FALSE);
    return child;
}
void copy_text(HWND h, std::wstring& value) {
    const int n = GetWindowTextLengthW(h);
    value.resize(n + 1);
    GetWindowTextW(h, value.data(), n + 1);
    value.resize(n);
}

void combo_text(HWND h, HDC dc, RECT bounds, int index, COLORREF fg) {
    const auto n = SendMessageW(h, CB_GETLBTEXTLEN, index, 0);
    if (index == CB_ERR || n < 0)
        return;
    std::wstring value(static_cast<size_t>(n) + 1, 0);
    SendMessageW(h, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(value.data()));
    bounds.left += px(10);
    text(dc, bounds, body_font, value.c_str(), fg, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}
LRESULT CALLBACK field_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_NCDESTROY)
        RemoveWindowSubclass(h, field_proc, id);
    if (!high_contrast && (msg == WM_PAINT || msg == WM_PRINTCLIENT)) {
        PAINTSTRUCT ps{};
        HDC dc = msg == WM_PAINT ? BeginPaint(h, &ps) : reinterpret_cast<HDC>(wp);
        RECT r{};
        GetClientRect(h, &r);
        FillRect(dc, &r, input_brush);
        const bool enabled = IsWindowEnabled(h), focus = GetFocus() == h;
        {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            Pen edge(tint(focus ? cyan : RGB(54, 70, 112)), float(focus ? std::max(2, px(2)) : 1));
            g.DrawRectangle(&edge, 0, 0, int(r.right - 1), int(r.bottom - 1));
            const float x = float(r.right - px(17)), y = float(r.bottom) / 2;
            Pen arrow(tint(enabled ? cyan : secondary), float(std::max(1, px(1))));
            g.DrawLine(&arrow, x - px(4), y - px(2), x, y + px(2));
            g.DrawLine(&arrow, x, y + px(2), x + px(4), y - px(2));
        }
        r.right -= px(31);
        combo_text(h, dc, r, int(SendMessageW(h, CB_GETCURSEL, 0, 0)), enabled ? white : secondary);
        if (msg == WM_PAINT)
            EndPaint(h, &ps);
        return 0;
    }
    auto result = DefSubclassProc(h, msg, wp, lp);
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == CB_SETCURSEL || msg == WM_ENABLE)
        InvalidateRect(h, nullptr, FALSE);
    return result;
}
void draw_surface(HDC dc) {
    const bool show_logo = title_logo.image && !high_contrast;
    {
        Gdiplus::Graphics g(dc);
        g.Clear(tint(color(background, COLOR_WINDOW)));
        g.TranslateTransform(float(offset_x), float(offset_y));
        g.ScaleTransform(float(scale), float(scale));
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        if (!high_contrast) {
            LinearGradientBrush side(RectF(0, 0, left, 512), Color(255, 22, 32, 70), Color(255, 12, 18, 42),
                                     72.0f);
            g.FillRectangle(&side, 0, 0, left, 512);
            shape(g, Color(255, 23, 34, 72), {{0, 0}, {202, 0}, {0, 199}});
            for (int n = 0; n < 4; ++n)
                line(g, Color(110, 60, 76, 128), 1, 7 + n * 18.f, 0, 0, 7 + n * 18.f);
        }
        line(g, tint(color(RGB(46, 60, 100), COLOR_WINDOWTEXT)), 1, left, 0, left, 512);
        if (show_logo) {
            const float w = float(title_logo.image->GetWidth()), h = float(title_logo.image->GetHeight());
            const float fit = std::min(272.f / w, 145.f / h);
            g.DrawImage(title_logo.image.get(), RectF((left - w * fit) / 2, 91 - h * fit / 2, w * fit, h * fit));
        } else {
            fill(g, tint(color(cyan, COLOR_HIGHLIGHT)), 29, 31, 30, 3);
            fill(g, tint(color(blue, COLOR_WINDOWTEXT)), 63, 31, 15, 3);
        }
        frame(g);
        if (page == Page::Controls)
            input_devices(g);
        fill(g, tint(color(footer, COLOR_WINDOW)), 0, 512, canvas_w, 58);
        line(g, tint(color(RGB(52, 66, 106), COLOR_WINDOWTEXT)), 1, 0, 512, canvas_w, 512);
        fill(g, tint(color(is_installed ? cyan : gold, COLOR_HIGHLIGHT)), 28, 535, 7, 7);
    }
    if (show_logo)
        text(dc, place(28, 169, 265, 19), mono_font, L"WINDOWS x64   /   v" MMBC_VERSION_W, secondary,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    else {
        print(dc, 29, 40, 260, 22, action_font, L"MEGA MAN", cyan);
        print(dc, 25, 66, 291, 53, title_font, L"BATTLE &", white);
        print(dc, 25, 108, 291, 53, title_font, L"CHASE", white);
        // RECOMP follows CHASE on its line, in the smaller face.
        SIZE extent{};
        auto old = SelectObject(dc, title_font);
        GetTextExtentPoint32W(dc, L"CHASE", 5, &extent);
        SelectObject(dc, old);
        print(dc, 25 + int(extent.cx / scale) + 14, 127, 110, 27, action_font, L"RECOMP", secondary);
        print(dc, 30, 169, 264, 19, mono_font, L"WINDOWS x64   /   v" MMBC_VERSION_W, secondary);
    }
    if (page == Page::Home) {
        print(dc, 375, backdrop.image && !high_contrast ? 381 : 36, 300, 25, mono_font, L"SLES-00766   /   PLAYSTATION", cyan);
        print(dc, 374, 407, 577, 38, heading_font, is_current ? L"Ready to play" : is_installed ? L"Game update" : L"Europe disc setup",
              white);
        print(dc, 375, 450, 574, 23, body_font,
              is_installed ? (portable_mode ? L"Portable installation" : L"Standard installation")
                           : L"CUE/BIN or CHD image of your own disc  ·  built on this PC",
              secondary);
    } else {
        print(dc, 374, 49, 554, 45, heading_font, name_of(page), white);
        if (page == Page::Controls) {
            print(dc, 392, 185, 238, 30, action_font, L"Keyboard & mouse", white);
            print(dc, 678, 185, 238, 30, action_font, L"Controller", white);
        }
    }
}
} // namespace

void enable_dpi() {
    auto set = reinterpret_cast<BOOL(WINAPI*)(HANDLE)>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
    if (!set || !set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
        SetProcessDPIAware();
}
int window_dpi(HWND window) {
    auto get =
        reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (window && get)
        return get(window);
    HDC dc = GetDC(window);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc)
        ReleaseDC(window, dc);
    return dpi;
}
RECT initial_bounds(DWORD style) {
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const RECT work = monitor.rcWork;
    const UINT dpi = window_dpi(nullptr);
    const double factor = std::min(
        {dpi / 96.0, (work.right - work.left - 24.0) / canvas_w, (work.bottom - work.top - 72.0) / canvas_h});
    RECT r{0, 0, int(canvas_w * factor), int(canvas_h * factor)};
    auto adjust = reinterpret_cast<BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT)>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
    if (!adjust || !adjust(&r, style, FALSE, 0, dpi))
        AdjustWindowRectEx(&r, style, FALSE, 0);
    OffsetRect(&r, work.left + (work.right - work.left - (r.right - r.left)) / 2 - r.left,
               work.top + (work.bottom - work.top - (r.bottom - r.top)) / 2 - r.top);
    return r;
}
void initialize(HWND window) {
    main_window = window;
    GdiplusStartupInput setup;
    if (GdiplusStartup(&graphics_token, &setup, nullptr) != Ok)
        throw std::runtime_error("Windows graphics initialization failed.");
    backdrop.load(204);
    title_logo.load(205);
    theme_changed();
}
void theme_changed() {
    HIGHCONTRASTW flags{sizeof(flags)};
    high_contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(flags), &flags, 0) &&
                    (flags.dwFlags & HCF_HIGHCONTRASTON);
    BOOL dark = !high_contrast;
    DwmSetWindowAttribute(main_window, 20, &dark, sizeof(dark));
    if (panel_brush)
        DeleteObject(panel_brush);
    if (input_brush)
        DeleteObject(input_brush);
    if (footer_brush)
        DeleteObject(footer_brush);
    panel_brush = CreateSolidBrush(color(panel, COLOR_WINDOW));
    input_brush = CreateSolidBrush(color(input, COLOR_WINDOW));
    footer_brush = CreateSolidBrush(color(footer, COLOR_WINDOW));
    for (const auto& e : elements)
        if (e.combo)
            SetWindowTheme(e.window, high_contrast ? nullptr : L"DarkMode_CFD", nullptr);
    RedrawWindow(main_window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}
void destroy() {
    title_logo.clear();
    backdrop.clear();
    for (auto h : {body_font, action_font, title_font, heading_font, mono_font})
        if (h)
            DeleteObject(h);
    for (auto h : {panel_brush, input_brush, footer_brush})
        if (h)
            DeleteObject(h);
    if (graphics_token)
        GdiplusShutdown(graphics_token);
}
HWND button(Page which, const wchar_t* title, int id, int x, int y, int w, int h) {
    auto child = add(which, L"BUTTON", title, id, BS_OWNERDRAW | WS_TABSTOP, x, y, w, h);
    SetWindowSubclass(child, hover_proc, 1, 0);
    return child;
}
HWND label(Page which, const wchar_t* title, int x, int y, int w, int h) {
    return add(which, L"STATIC", title, 0, SS_LEFT | SS_NOPREFIX, x, y, w, h);
}
HWND field(Page which, const wchar_t* title, int id, int y) {
    label(which, title, 376, y + 5, 222, 24);
    auto box = add(which, L"COMBOBOX", L"", id,
                   CBS_DROPDOWNLIST | CBS_HASSTRINGS | CBS_OWNERDRAWFIXED | WS_TABSTOP | WS_VSCROLL, 615, y, 323,
                   250, true);
    SetWindowTheme(box, high_contrast ? nullptr : L"DarkMode_CFD", nullptr);
    SetWindowSubclass(box, field_proc, 2, 0);
    return box;
}
HWND checkbox(Page which, const wchar_t* title, int id, int x, int y, int w) {
    auto child = add(which, L"BUTTON", title, id, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, w, 28);
    SetWindowTheme(child, L"", L""); // Keep the native checkbox and its keyboard/accessibility behavior.
    return child;
}
void layout() {
    if (!main_window)
        return;
    RECT r{};
    GetClientRect(main_window, &r);
    if (!r.right || !r.bottom)
        return;
    scale = std::min(double(r.right) / canvas_w, double(r.bottom) / canvas_h);
    offset_x = (r.right - px(canvas_w)) / 2;
    offset_y = (r.bottom - px(canvas_h)) / 2;
    refresh_fonts();
    for (const auto& e : elements) {
        const RECT p = place(e.x, e.y, e.w, e.h);
        SetWindowPos(e.window, nullptr, p.left, p.top, p.right - p.left, p.bottom - p.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (e.combo) {
            SendMessageW(e.window, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), px(25));
            SendMessageW(e.window, CB_SETITEMHEIGHT, 0, px(25));
        }
        ShowWindow(e.window, visible(e) ? SW_SHOWNA : SW_HIDE);
    }
    RedrawWindow(main_window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}
void change_page(Page which) {
    page = which;
    layout();
}
Page current_page() { return page; }
void set_install_state(bool installed, bool current, bool standalone, bool portable) {
    is_installed = installed;
    is_current = current;
    package_only = standalone;
    portable_mode = portable;
    layout();
}
void paint(HDC supplied) {
    PAINTSTRUCT ps{};
    HDC dc = supplied ? supplied : BeginPaint(main_window, &ps);
    RECT r{};
    GetClientRect(main_window, &r);
    if (r.right && r.bottom) {
        HDC image = CreateCompatibleDC(dc);
        HBITMAP pixels = CreateCompatibleBitmap(dc, r.right, r.bottom);
        if (image && pixels) {
            auto old = SelectObject(image, pixels);
            draw_surface(image);
            BitBlt(dc, 0, 0, r.right, r.bottom, image, 0, 0, SRCCOPY);
            SelectObject(image, old);
        } else
            draw_surface(dc);
        if (pixels)
            DeleteObject(pixels);
        if (image)
            DeleteDC(image);
    }
    if (!supplied)
        EndPaint(main_window, &ps);
}

bool draw_item(const DRAWITEMSTRUCT& d) {
    if (d.CtlType != ODT_BUTTON && d.CtlType != ODT_COMBOBOX)
        return false;
    RECT r = d.rcItem;
    const bool disabled = (d.itemState & ODS_DISABLED) || !IsWindowEnabled(d.hwndItem);
    if (d.CtlType == ODT_COMBOBOX) {
        bool selected = (d.itemState & ODS_SELECTED) != 0 && !(d.itemState & ODS_COMBOBOXEDIT);
        FillRect(d.hDC, &r, selected ? GetSysColorBrush(COLOR_HIGHLIGHT) : input_brush);
        combo_text(d.hwndItem, d.hDC, r, static_cast<int>(d.itemID),
                   disabled   ? color(secondary, COLOR_GRAYTEXT)
                   : selected ? GetSysColor(COLOR_HIGHLIGHTTEXT)
                              : color(white, COLOR_WINDOWTEXT));
        if (d.itemState & ODS_FOCUS)
            DrawFocusRect(d.hDC, &d.rcItem);
        return true;
    }
    const int id = d.CtlID;
    const bool primary = id == 1 || id == 106;
    const bool nav = id >= Home && id <= Build, tab = id >= Display && id <= Picture, current = active(id);
    const bool hover = GetPropW(d.hwndItem, L"MMBC.Hover") != nullptr,
               pressed = (d.itemState & ODS_SELECTED) != 0;
    const bool sidebar = nav || primary || id == 103;
    const auto bg = color(sidebar ? footer : panel, COLOR_WINDOW);
    const auto fg = disabled  ? color(RGB(130, 142, 176), COLOR_GRAYTEXT)
                    : primary ? color(ink, COLOR_HIGHLIGHTTEXT)
                    : current ? color(cyan, COLOR_HIGHLIGHTTEXT)
                              : color(white, COLOR_WINDOWTEXT);
    const auto accent = disabled  ? color(RGB(36, 46, 80), COLOR_BTNFACE)
                        : primary ? color(pressed ? RGB(238, 170, 40)
                                          : hover ? RGB(255, 214, 120)
                                                  : gold,
                                          COLOR_HIGHLIGHT)
                                  : color(current   ? RGB(56, 30, 62)
                                          : pressed ? RGB(40, 52, 92)
                                          : hover   ? RGB(32, 44, 82)
                                                    : RGB(23, 33, 68),
                                          current ? COLOR_HIGHLIGHT : COLOR_BTNFACE);
    {
        Gdiplus::Graphics g(d.hDC);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.Clear(tint(bg));
        const float w = float(r.right - r.left), h = float(r.bottom - r.top), tip = float(px(11));
        if (primary) {
            shape(g, tint(accent), {{0, 0}, {w, 0}, {w, h - tip}, {w - tip, h}, {0, h}});
            Pen arrow(tint(fg), float(std::max(1, px(2))));
            const float sx = w - px(30), sy = h / 2;
            g.DrawLine(&arrow, sx - px(5), sy - px(5), sx, sy);
            g.DrawLine(&arrow, sx, sy, sx - px(5), sy + px(5));
        } else if (nav) {
            if (current || hover || pressed)
                fill(g, tint(accent), 0, 0, w, h);
            if (current)
                fill(g, tint(color(cyan, COLOR_HIGHLIGHTTEXT)), 0, px(7), px(3), h - px(14));
            else
                line(g, tint(color(RGB(58, 72, 112), COLOR_GRAYTEXT)), 1, 1, h - 1, w - 1, h - 1);
        } else {
            fill(g, tint(accent), 0, 0, w, h);
            Pen edge(tint(color(current ? cyan : RGB(56, 72, 114), COLOR_WINDOWTEXT)), 1);
            g.DrawRectangle(&edge, 0.f, 0.f, w - 1, h - 1);
            if (current && tab)
                fill(g, tint(color(cyan, COLOR_HIGHLIGHTTEXT)), 0, h - px(3), w, px(3));
        }
    }
    std::wstring caption;
    copy_text(d.hwndItem, caption);
    if (nav || primary)
        r.left += px(15);
    text(d.hDC, r, primary ? action_font : body_font, caption.c_str(), fg,
         DT_VCENTER | DT_SINGLELINE | (nav || primary ? DT_LEFT : DT_CENTER));
    if (d.itemState & ODS_FOCUS) {
        RECT focus = d.rcItem;
        InflateRect(&focus, -px(4), -px(4));
        DrawFocusRect(d.hDC, &focus);
    }
    return true;
}
LRESULT colors(HDC dc, HWND h) {
    const bool footer_line = GetDlgCtrlID(h) == 150;
    const bool list = GetWindowLongPtrW(h, GWL_STYLE) & WS_POPUP;
    SetBkMode(dc, OPAQUE);
    SetBkColor(dc, color(footer_line ? footer : list ? input : panel, COLOR_WINDOW));
    SetTextColor(
        dc, color(IsWindowEnabled(h) ? white : secondary, IsWindowEnabled(h) ? COLOR_WINDOWTEXT : COLOR_GRAYTEXT));
    return reinterpret_cast<LRESULT>(footer_line ? footer_brush : list ? input_brush : panel_brush);
}
} // namespace launcher_view
