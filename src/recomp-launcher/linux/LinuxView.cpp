// SPDX-License-Identifier: GPL-3.0-only
// The Linux launcher's window, drawn with Dear ImGui: the picture windows/LauncherView.cpp draws with GDI+, from the same
// lines, shapes and gradients at the same places, in the game's colours (game_linux.h). Nothing of the game is in it.
#include "LinuxView.h"
#include "channel.h"
#include "game_linux.h"
#include "linux_assets.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

namespace linux_view {
namespace {
constexpr float canvas_w = 1000, canvas_h = 570, left = 322, pi = 3.14159265f;
// Windows sizes a font by its em, Dear ImGui by its line (ascent to descent): Inter's line is 2478/2048 of its em, so a
// size the Windows view gives is this much larger here.
constexpr float em = 2478.0f / 2048;
namespace theme = game::art::theme;

ImU32 col(unsigned argb) { return IM_COL32(argb >> 16 & 0xff, argb >> 8 & 0xff, argb & 0xff, argb >> 24); }
ImU32 mix(unsigned a, unsigned b, float t) {
    auto part = [&](int shift) { return int(std::lround((a >> shift & 0xff) + ((b >> shift & 0xff) - float(a >> shift & 0xff)) * t)); };
    return IM_COL32(part(16), part(8), part(0), part(24));
}

ImFont *body_font, *action_font, *title_font, *heading_font, *mono_font;
bool windowed;
float k = 1;    // (canvas units to pixels)
ImVec2 origin;  // (where the canvas's corner is)
Page page;
State state;
ImDrawList* draw;

ImVec2 at(float x, float y) { return {origin.x + x * k, origin.y + y * k}; }
void fill(ImU32 c, float x, float y, float w, float h) { draw->AddRectFilled(at(x, y), at(x + w, y + h), c); }
void line(ImU32 c, float width, float x, float y, float xx, float yy) { draw->AddLine(at(x, y), at(xx, yy), c, width * k); }
void outline(ImU32 c, float width, float x, float y, float w, float h) {
    draw->AddRect(at(x, y), at(x + w, y + h), c, 0, 0, std::max(1.0f, width * k));
}

// A linear gradient over a box, as GDI+'s LinearGradientBrush(box, from, to, angle) paints it: the colour changes along
// the angle (degrees, clockwise from the x axis), from the corner that comes first that way to the one that comes last.
// The colour is linear in x and y, so the box's four corners carry it exactly.
void gradient(float x, float y, float w, float h, unsigned from, unsigned to, float angle) {
    const float dx = std::cos(angle * pi / 180), dy = std::sin(angle * pi / 180);
    const float corners[4][2] = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
    float low = FLT_MAX, high = -FLT_MAX, along[4];
    for (int i = 0; i < 4; ++i) {
        along[i] = corners[i][0] * dx + corners[i][1] * dy;
        low = std::min(low, along[i]);
        high = std::max(high, along[i]);
    }
    auto at_corner = [&](int i) { return mix(from, to, high > low ? (along[i] - low) / (high - low) : 0); };
    draw->AddRectFilledMultiColor(at(x, y), at(x + w, y + h), at_corner(0), at_corner(1), at_corner(2), at_corner(3));
}

// A filled ellipse whose colour goes from its centre's to its edge's, as GDI+'s PathGradientBrush of an ellipse does.
void glow(float cx, float cy, float rx, float ry, unsigned centre, unsigned edge) {
    constexpr int segments = 96;
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    draw->PrimReserve(segments * 3, segments + 1);
    const ImDrawIdx base = static_cast<ImDrawIdx>(draw->_VtxCurrentIdx);
    draw->PrimWriteVtx(at(cx, cy), uv, col(centre));
    for (int i = 0; i < segments; ++i) {
        const float a = 2 * pi * i / segments;
        draw->PrimWriteVtx(at(cx + rx * std::cos(a), cy + ry * std::sin(a)), uv, col(edge));
    }
    for (int i = 0; i < segments; ++i) {
        draw->PrimWriteIdx(base);
        draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + i));
        draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + (i + 1) % segments));
    }
}

// Points of an ellipse's arc around (0, 0) with radii a and b, from `start` degrees on for `sweep` (GDI+'s DrawArc: angles
// clockwise from the x axis, of the point itself), turned by `turn` degrees and moved to (cx, cy).
std::vector<ImVec2> arc(float cx, float cy, float a, float b, float turn, float start, float sweep) {
    std::vector<ImVec2> points;
    const int steps = std::max(2, int(std::ceil(std::abs(sweep) / 2)));
    const float tc = std::cos(turn * pi / 180), ts = std::sin(turn * pi / 180);
    for (int i = 0; i <= steps; ++i) {
        const float angle = (start + sweep * i / steps) * pi / 180;
        const float t = std::atan2(a * std::sin(angle), b * std::cos(angle));
        const float x = a * std::cos(t), y = b * std::sin(t);
        points.push_back(at(cx + x * tc - y * ts, cy + x * ts + y * tc));
    }
    return points;
}
void stroke(const std::vector<ImVec2>& points, ImU32 c, float width, bool closed = false) {
    draw->AddPolyline(points.data(), int(points.size()), c, closed ? ImDrawFlags_Closed : ImDrawFlags_None, width * k);
}

// A polygon of the game's art, concave or not.
void polygon(const ImVec2* points, int count, ImU32 c) {
    if (count >= 3) draw->AddConcavePolyFilled(points, count, c);
}

// Text in a box, as the Windows view prints it: one line, centred up and down, cut with an ellipsis if too long.
std::string fitted(ImFont* font, float size, const std::string& text, float width) {
    auto wide = [&](const std::string& s) { return font->CalcTextSizeA(size, FLT_MAX, 0, s.c_str()).x; };
    if (wide(text) <= width) return text;
    const std::string dots = "\xE2\x80\xA6";
    std::vector<size_t> starts;  // (byte positions that start a letter, so that a letter of UTF-8 is never cut)
    for (size_t i = 0; i < text.size(); ++i)
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) starts.push_back(i);
    for (size_t keep = starts.size(); keep-- > 1;) {
        std::string tried = text.substr(0, starts[keep]) + dots;
        if (wide(tried) <= width) return tried;
    }
    return dots;
}
enum Align { Left, Centre };
void print(float x, float y, float w, float h, ImFont* font, float size, const std::string& text, ImU32 c, Align align = Left) {
    const float px = size * em * k;
    const std::string shown = fitted(font, px, text, w * k);
    const ImVec2 measured = font->CalcTextSizeA(px, FLT_MAX, 0, shown.c_str());
    ImVec2 p = at(x, y);
    p.y += (h * k - measured.y) / 2;
    if (align == Centre) p.x += (w * k - measured.x) / 2;
    draw->AddText(font, px, ImVec2(std::round(p.x), std::round(p.y)), c, shown.c_str());
}

void emblem(float x, float y, float size, float angle);

// Shapes of Home's picture or of the emblem (game::art::Item, release/game.json), in order, as LauncherView.cpp's draw()
// paints them; `place` takes a point of the shapes to the window, and `size` is how much it scales them.
template <class Place, size_t N>
void items(const std::array<game::art::Item, N>& list, Place place, float size) {
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    auto ring = [&](float x, float y, float w, float h, int n) {
        std::vector<ImVec2> points;
        for (int i = 0; i < n; ++i) {
            const float a = 2 * pi * i / n;
            points.push_back(place(x + w / 2 + w / 2 * std::cos(a), y + h / 2 + h / 2 * std::sin(a)));
        }
        return points;
    };
    int clips = 0;
    for (const auto& it : list) {
        const float* v = it.v;
        switch (it.kind) {
        case 0: {  // (the colour along the angle over the gradient's box, at the filled box's corners)
            const float dx = std::cos(v[8] * pi / 180), dy = std::sin(v[8] * pi / 180);
            float low = FLT_MAX, high = -FLT_MAX;
            for (float cx : {v[0], v[0] + v[2]})
                for (float cy : {v[1], v[1] + v[3]}) {
                    low = std::min(low, cx * dx + cy * dy);
                    high = std::max(high, cx * dx + cy * dy);
                }
            const float corners[4][2] = {{v[4], v[5]}, {v[4] + v[6], v[5]}, {v[4] + v[6], v[5] + v[7]}, {v[4], v[5] + v[7]}};
            draw->PrimReserve(6, 4);
            const ImDrawIdx base = static_cast<ImDrawIdx>(draw->_VtxCurrentIdx);
            for (const auto& c : corners) {
                const float t = high > low ? std::clamp((c[0] * dx + c[1] * dy - low) / (high - low), 0.0f, 1.0f) : 0;
                draw->PrimWriteVtx(place(c[0], c[1]), uv, mix(it.color, it.color2, t));
            }
            for (int i : {0, 1, 2, 0, 2, 3}) draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + i));
            break;
        }
        case 1:
            for (float x = v[0]; x < v[1]; x += v[2])
                for (float y = v[3]; y < v[4]; y += v[5])
                    draw->AddQuadFilled(place(x, y), place(x + v[6], y), place(x + v[6], y + v[6]), place(x, y + v[6]), col(it.color));
            break;
        case 2:
            draw->AddLine(place(v[0], v[1]), place(v[2], v[3]), col(it.color), v[4] * size * k);
            break;
        case 3: {
            std::vector<ImVec2> points;
            for (int i = 0; i < it.count; ++i) points.push_back(place(it.points[i][0], it.points[i][1]));
            polygon(points.data(), it.count, col(it.color));
            break;
        }
        case 4: {
            auto points = ring(v[0], v[1], v[2], v[3], 64);
            draw->AddConvexPolyFilled(points.data(), int(points.size()), col(it.color));
            break;
        }
        case 5: {
            auto points = ring(v[0], v[1], v[2], v[3], 96);
            draw->PrimReserve(int(points.size()) * 3, int(points.size()) + 1);
            const ImDrawIdx base = static_cast<ImDrawIdx>(draw->_VtxCurrentIdx);
            draw->PrimWriteVtx(place(v[0] + v[2] / 2, v[1] + v[3] / 2), uv, col(it.color));
            for (const auto& point : points) draw->PrimWriteVtx(point, uv, col(it.color2));
            for (int i = 0, n = int(points.size()); i < n; ++i) {
                draw->PrimWriteIdx(base);
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + i));
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + (i + 1) % n));
            }
            break;
        }
        case 6: {  // (GDI+'s DrawArc: angles of the points themselves, clockwise from the x axis)
            const float a = v[2] / 2, b = v[3] / 2, cx = v[0] + a, cy = v[1] + b;
            const int steps = std::max(2, int(std::ceil(std::abs(v[5]) / 2)));
            std::vector<ImVec2> points;
            for (int i = 0; i <= steps; ++i) {
                const float angle = (v[4] + v[5] * i / steps) * pi / 180;
                const float t = std::atan2(a * std::sin(angle), b * std::cos(angle));
                points.push_back(place(cx + a * std::cos(t), cy + b * std::sin(t)));
            }
            stroke(points, col(it.color), v[6] * size);
            break;
        }
        case 7:
            emblem(v[0], v[1], v[2], v[3]);
            break;
        case 8:
            draw->PushClipRect(place(v[0], v[1]), place(v[0] + v[2], v[1] + v[3]), true);
            ++clips;
            break;
        case 9:
            if (clips) { draw->PopClipRect(); --clips; }
            break;
        }
    }
}

// The game's emblem (original artwork, release/game.json) around (x, y): its shapes, or its faces, then the lines over
// them.
void emblem(float x, float y, float size, float angle) {
    const float c = std::cos(angle * pi / 180), s = std::sin(angle * pi / 180);
    auto place = [&](float px, float py) {
        px = (px - game::art::emblem_origin[0]) * size;
        py = (py - game::art::emblem_origin[1]) * size;
        return at(x + px * c - py * s, y + px * s + py * c);
    };
    items(game::art::emblem_items, place, size);
    for (const auto& face : game::art::emblem_shapes) {
        ImVec2 points[8];
        for (int i = 0; i < face.count; ++i) points[i] = place(face.points[i][0], face.points[i][1]);
        polygon(points, face.count, col(face.color));
    }
    for (const auto& item : game::art::emblem_lines)
        draw->AddLine(place(item.points[0][0], item.points[0][1]), place(item.points[1][0], item.points[1][1]), col(item.color),
                      item.width * size * k);
}

// Home's picture (LauncherView.cpp: hero).
void hero() {
    if constexpr (!game::art::picture_items.empty()) {  // the game's own picture, whole
        items(game::art::picture_items, [](float x, float y) { return at(x, y); }, 1);
        return;
    }
    draw->PushClipRect(at(345, 19), at(975, 493), true);
    gradient(345, 19, 630, 475, theme::hero_from, theme::hero_to, game::art::hero_angle);
    for (int x = 345; x < 975; x += 28)
        for (int y = 25; y < 493; y += 28) fill(col(theme::hero_dots), float(x), float(y), 1.2f, 1.2f);
    for (const auto& item : game::art::hero_backdrop) {  // the game's own shapes behind the grid
        ImVec2 points[32];
        for (int i = 0; i < item.count; ++i) points[i] = at(item.points[i][0], item.points[i][1]);
        polygon(points, item.count, col(item.color));
    }
    // A floor grid in perspective and a ring of ticks behind the emblems.
    for (int x = 115; x < 1240; x += 55) line(col(theme::hero_grid), 1, 670.0f + (x - 670) * .26f, 318, float(x), 495);
    for (int y : {331, 350, 378, 415, 458}) line(col(theme::hero_rows), 1, 345, float(y), 975, float(y));
    glow(492 + 355 / 2.0f, 73 + 304 / 2.0f, 355 / 2.0f, 304 / 2.0f, theme::halo, theme::halo_edge);

    const float cx = 667, cy = 223;
    stroke(arc(cx, cy, 173, 99, -18, 0, 360), col(theme::ring), 1.25f, true);
    stroke(arc(cx, cy, 177, 103, -18, 188, 31), col(theme::ring_light), 2.3f);
    stroke(arc(cx, cy, 177, 103, -18, 16, 13), col(theme::ring_red), 3);
    stroke(arc(cx, cy, 188, 111, -18, 75, 75), col(theme::ring), 1.25f);
    for (int i = 0; i < 60; ++i) {
        const float a = i * pi / 30, length = i % 5 == 0 ? 9.0f : 3.0f;
        const float cs = std::cos(a), sn = std::sin(a);
        line(col(i % 5 == 0 ? theme::tick_major : theme::tick_minor), 1, cx + cs * 128, cy + sn * 128, cx + cs * (128 + length),
             cy + sn * (128 + length));
    }
    for (const auto& place : game::art::hero_emblems) emblem(place.x, place.y, place.size, place.angle);
    line(col(theme::callout_line), 1, 755, 161, 791, 124);
    line(col(theme::callout_line), 1, 791, 124, 820, 124);
    fill(col(theme::callout_dot), 818, 122, 4, 4);
    line(col(theme::callout_low), 1, 584, 280, 546, 317);
    line(col(theme::callout_low), 1, 546, 317, 519, 317);
    draw->PopClipRect();
}

// The Controls page's two cards: a keyboard and a controller, drawn in lines.
void input_devices() {
    const ImU32 c = col(theme::accent);
    for (float x : {375.f, 661.f}) {
        fill(col(theme::input), x, 132, 270, device_cards_bottom - 132);
        line(col(theme::card_rule), 1, x, device_cards_bottom, x + 270, device_cards_bottom);
    }
    outline(c, 2, 392, 150, 47, 24);
    for (int row = 0; row < 2; ++row)
        for (int column = 0; column < 6; ++column) fill(c, 396.f + column * 6, 154.f + row * 5, 3, 2);
    fill(c, 405, 167, 21, 2);
    draw->PathLineTo(at(677, 166));
    draw->PathBezierCubicCurveTo(at(681, 145), at(685, 147), at(694, 151));
    draw->PathLineTo(at(705, 151));
    draw->PathBezierCubicCurveTo(at(716, 146), at(719, 149), at(722, 167));
    draw->PathBezierCubicCurveTo(at(723, 176), at(717, 176), at(709, 167));
    draw->PathLineTo(at(691, 167));
    draw->PathBezierCubicCurveTo(at(682, 177), at(675, 175), at(677, 166));
    draw->PathStroke(c, ImDrawFlags_Closed, 2 * k);
    line(c, 1.6f, 683, 158, 693, 158);
    line(c, 1.6f, 688, 154, 688, 162);
    draw->AddCircleFilled(at(711.5f, 156.5f), 1.5f * k, c);
    draw->AddCircleFilled(at(716.5f, 160.5f), 1.5f * k, c);
}

void frame() {
    const ImU32 edge = col(theme::frame_edge), accent = col(theme::accent);
    fill(col(theme::panel), 345, 19, 630, 474);
    if (page == Page::Home) hero();
    outline(edge, 1, 345, 19, 630, 474);
    line(accent, 2, 345, 41, 345, 19);
    line(accent, 2, 345, 19, 386, 19);
    line(edge, 1, 956, 493, 975, 474);
    if (page != Page::Home) line(edge, 1, 373, 103, 947, 103);
}

const char* name_of(Page which) {
    switch (which) {
    case Page::Home: return "Home";
    case Page::Display:
    case Page::Picture: return "Graphics";
    case Page::Game: return "Game settings";
    case Page::Controls: return "Controls";
    case Page::Build: return "Build & updates";
    }
    return "";
}

void surface() {
    draw->AddRectFilled(origin, at(canvas_w, canvas_h), col(theme::background));
    gradient(0, 0, left, 512, theme::sidebar_from, theme::sidebar_to, 72);
    const ImVec2 corner[] = {at(0, 0), at(202, 0), at(0, 199)};
    draw->AddConvexPolyFilled(corner, 3, col(theme::sidebar_corner));
    for (int n = 0; n < 4; ++n) line(col(theme::sidebar_stripes), 1, 7 + n * 18.f, 0, 0, 7 + n * 18.f);
    line(col(theme::sidebar_rule), 1, left, 0, left, 512);
    fill(col(theme::accent), 29, 31, 30, 3);
    fill(col(theme::logo_mark), 63, 31, 15, 3);
    frame();
    if (page == Page::Controls) input_devices();
    fill(col(theme::footer), 0, 512, canvas_w, 58);
    line(col(theme::footer_rule), 1, 0, 512, canvas_w, 512);
    fill(col(state.installed ? theme::accent : theme::action), 28, 535, 7, 7);

    const ImU32 white = col(theme::white), secondary = col(theme::secondary), cyan = col(theme::accent);
    print(29, 40, 260, 22, action_font, 19, game::art::kicker, cyan);
    print(25, 66, 291, 53, title_font, 48, game::art::name, white);
    if (game::art::recomp_inline) {  // RECOMP follows the title's second line, in the smaller face
        print(25, 108, 291, 53, title_font, 48, game::art::name2, white);
        const float wide = title_font->CalcTextSizeA(48 * em * k, FLT_MAX, 0, game::art::name2).x / k;
        print(25 + std::round(wide) + 14, 127, 110, 27, action_font, 19, "RECOMP", secondary);
    } else if (game::art::recomp_small) print(29, 125, 291, 27, action_font, 19, "RECOMP", secondary);
    else print(25, 108, 291, 53, title_font, 48, "RECOMP", white);
    print(30, 169, 264, 19, mono_font, 14, "LINUX x64   /   v" LAUNCHER_VERSION, secondary);
    if (page == Page::Home) {
        print(375, 36, 300, 25, mono_font, 14, std::string(GAME_SERIAL "   /   ") + game::art::system_upper, cyan);
        print(374, 407, 577, 38, heading_font, 31,
              state.current ? "Ready to play" : state.installed ? "Game update" : GAME_REGION " disc setup", white);
        print(375, 450, 574, 23, body_font, 15,
              state.installed ? (state.portable ? "Portable installation" : "Standard installation")
                              : std::string(game::art::disc_kind) + "  \xC2\xB7  built on this PC",
              secondary);
    } else {
        print(374, 49, 554, 45, heading_font, 31, name_of(page), white);
        if (page == Page::Controls) {
            print(392, 185, 238, 30, action_font, 19, "Keyboard & mouse", white);
            print(678, 185, 238, 30, action_font, 19, "Controller", white);
        }
    }
}

ImFont* font(const unsigned char* data, unsigned long size) {
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;  // (it is the program's own, not to be freed)
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), int(size), 15, &config);
}

// A control's place: an invisible button over the canvas box, for the mouse, the keyboard and a gamepad.
bool place(const char* id, int x, int y, int w, int h, bool enabled, bool* hover, bool* held) {
    ImGui::SetCursorScreenPos(at(float(x), float(y)));
    ImGui::BeginDisabled(!enabled);
    // (EnableNav: an invisible button is left out of the keyboard's and the gamepad's way round the window otherwise)
    const bool used = ImGui::InvisibleButton(id, ImVec2(std::max(1.0f, w * k), std::max(1.0f, h * k)), ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    *hover = enabled && ImGui::IsItemHovered();
    *held = enabled && ImGui::IsItemActive();
    return used && enabled;
}
std::string caption_of(const char* text) {
    std::string caption(text);
    return caption.substr(0, caption.find("##"));
}
} // namespace

void initialize(SDL_Window* window, SDL_Renderer* renderer) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // (nothing of the window's is kept)
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    body_font = font(font_regular, font_regular_size);
    action_font = heading_font = font(font_bold, font_bold_size);
    title_font = font(font_title, font_title_size);
    mono_font = font(font_medium, font_medium_size);
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(0, 0);
    style.WindowBorderSize = 0;
    style.FrameRounding = 0;
    style.PopupRounding = 0;
    style.PopupBorderSize = 1;
    style.AntiAliasedLinesUseTex = false;  // (thin lines from triangles alone: the software renderer of pictures draws them whole)
    auto colour = [](unsigned argb) { return ImGui::ColorConvertU32ToFloat4(col(argb)); };
    style.Colors[ImGuiCol_PopupBg] = colour(theme::input);
    style.Colors[ImGuiCol_Border] = colour(theme::field_edge);
    style.Colors[ImGuiCol_Header] = colour(theme::nav_current);
    style.Colors[ImGuiCol_HeaderHovered] = colour(theme::nav_hover);
    style.Colors[ImGuiCol_HeaderActive] = colour(theme::nav_pressed);
    style.Colors[ImGuiCol_Text] = colour(theme::white);
    style.Colors[ImGuiCol_NavCursor] = colour(theme::accent);
    style.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.04f, 0.1f, 0.6f);
    style.Colors[ImGuiCol_WindowBg] = colour(theme::panel);
    windowed = window != nullptr;
    if (windowed) ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);
}

void destroy() {
    ImGui_ImplSDLRenderer3_Shutdown();
    if (windowed) ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
}

void begin(float width, float height, Page shown, const State& now) {
    page = shown;
    state = now;
    ImGuiIO& io = ImGui::GetIO();
    if (windowed)
        ImGui_ImplSDL3_NewFrame();
    else {
        io.DisplaySize = ImVec2(width, height);
        io.DisplayFramebufferScale = ImVec2(1, 1);
        io.DeltaTime = 1.0f / 60;
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui::NewFrame();
    const ImVec2 size = io.DisplaySize;
    k = std::min(size.x / canvas_w, size.y / canvas_h);
    origin = ImVec2(std::floor((size.x - canvas_w * k) / 2), std::floor((size.y - canvas_h * k) / 2));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("launcher", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    draw = ImGui::GetWindowDrawList();
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), size, col(theme::background));
    surface();
    ImGui::PushFont(body_font, 15 * em * k);
}

void end(SDL_Renderer* renderer) {
    ImGui::PopFont();
    ImGui::End();
    ImGui::Render();
    const unsigned b = theme::background;
    SDL_SetRenderDrawColor(renderer, Uint8(b >> 16), Uint8(b >> 8), Uint8(b), 255);
    SDL_RenderClear(renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
}

bool button(const char* text, int x, int y, int w, int h, Look look, bool enabled, bool current) {
    bool hover = false, held = false;
    const bool used = place(text, x, y, w, h, enabled, &hover, &held);
    const float fx = float(x), fy = float(y), fw = float(w), fh = float(h);
    const bool primary = look == Look::Primary, nav = look == Look::Nav;
    fill(col(primary || nav || look == Look::Side ? theme::footer : theme::panel), fx, fy, fw, fh);
    const unsigned fg = !enabled ? theme::disabled_text : primary ? theme::ink : current ? theme::accent : theme::white;
    const unsigned accent = !enabled ? theme::disabled_accent
                            : primary ? (held ? theme::action_pressed : hover ? theme::action_hover : theme::action)
                            : current ? theme::nav_current
                            : held    ? theme::nav_pressed
                            : hover   ? theme::nav_hover
                                      : theme::nav_rest;
    const std::string caption = caption_of(text);
    if (primary) {
        const float tip = 11;
        const ImVec2 points[] = {at(fx, fy), at(fx + fw, fy), at(fx + fw, fy + fh - tip), at(fx + fw - tip, fy + fh), at(fx, fy + fh)};
        draw->AddConvexPolyFilled(points, 5, col(accent));
        const float sx = fx + fw - 30, sy = fy + fh / 2;
        line(col(fg), 2, sx - 5, sy - 5, sx, sy);
        line(col(fg), 2, sx, sy, sx - 5, sy + 5);
        print(fx + 15, fy, fw - 50, fh, action_font, 19, caption, col(fg));
    } else if (nav) {
        if (current || hover || held) fill(col(accent), fx, fy, fw, fh);
        if (current) fill(col(theme::accent), fx, fy + 7, 3, fh - 14);
        else line(col(theme::nav_rule), 1, fx + 1, fy + fh - 1, fx + fw - 1, fy + fh - 1);
        print(fx + 15, fy, fw - 20, fh, body_font, 15, caption, col(fg));
    } else {
        fill(col(accent), fx, fy, fw, fh);
        outline(col(current ? theme::accent : theme::button_edge), 1, fx, fy, fw, fh);
        if (current && look == Look::Tab) fill(col(theme::accent), fx, fy + fh - 3, fw, 3);
        print(fx + 6, fy, fw - 12, fh, body_font, 15, caption, col(fg), Centre);
    }
    return used;
}

bool checkbox(const char* text, bool* value, int x, int y, int w, bool enabled) {
    bool hover = false, held = false;
    const bool used = place(text, x, y, w, 28, enabled, &hover, &held);
    if (used) *value = !*value;
    const float fx = float(x), fy = float(y);
    fill(col(theme::input), fx, fy + 7, 14, 14);
    outline(col(enabled ? (hover ? theme::accent : theme::button_edge) : theme::disabled_accent), 1, fx, fy + 7, 14, 14);
    if (*value) {
        const ImU32 mark = col(enabled ? theme::accent : theme::disabled_text);
        line(mark, 2, fx + 3, fy + 14, fx + 6, fy + 17);
        line(mark, 2, fx + 6, fy + 17, fx + 11, fy + 10);
    }
    print(fx + 21, fy, float(w) - 21, 28, body_font, 15, caption_of(text), col(enabled ? theme::white : theme::secondary));
    return used;
}

bool field(const char* name, int* index, const char* const* items, int count, int y, bool enabled) {
    print(376, float(y + 5), 222, 24, body_font, 15, name, col(theme::white));
    bool changed = false;
    const float fx = 615, fy = float(y), fw = 323, fh = 28;
    const ImVec4 input = ImGui::ColorConvertU32ToFloat4(col(theme::input));
    ImGui::SetCursorScreenPos(at(fx, fy));
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, input);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, input);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, input);
    ImGui::PushStyleColor(ImGuiCol_Button, input);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, input);
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(col(theme::field_edge)));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(col(enabled ? theme::white : theme::secondary)));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * k, std::max(0.0f, (fh * k - 15 * em * k) / 2)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * k, 0));
    ImGui::SetNextItemWidth(fw * k);
    const int current = std::clamp(*index, 0, std::max(0, count - 1));
    ImGui::PushID(name);
    const bool open = ImGui::BeginCombo("##list", count ? items[current] : "", ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLargest);
    bool focused = open;
    if (open) {
        for (int i = 0; i < count; ++i) {
            const bool chosen = i == current;
            if (ImGui::Selectable(items[i], chosen, 0, ImVec2(0, 25 * k))) {
                changed = i != current;
                *index = i;
            }
            if (chosen) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    } else {
        focused = ImGui::IsItemFocused();  // (the list's own box, while it is closed)
    }
    ImGui::PopID();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(7);
    ImGui::EndDisabled();
    if (focused && enabled) outline(col(theme::accent), 2, fx, fy, fw, fh);
    const float ax = fx + fw - 17, ay = fy + fh / 2;
    const ImU32 arrow = col(enabled ? theme::accent : theme::secondary);
    line(arrow, 1, ax - 4, ay - 2, ax, ay + 2);
    line(arrow, 1, ax, ay + 2, ax + 4, ay - 2);
    return changed;
}

void label(const std::string& text, int x, int y, int w, int h, bool dim) {
    std::string shown;
    for (char c : text)
        if (c != '\r') shown += c;
    draw->PushClipRect(at(float(x), float(y)), at(float(x + w), float(y + h)), true);
    const ImVec2 p = at(float(x), float(y));
    draw->AddText(body_font, 15 * em * k, ImVec2(std::round(p.x), std::round(p.y)), col(dim ? theme::secondary : theme::white),
                  shown.c_str(), nullptr, w * k);
    draw->PopClipRect();
}

int question(const std::string& text, const char* yes, const char* no) {
    int answer = -1;
    if (!ImGui::IsPopupOpen("question")) ImGui::OpenPopup("question");
    ImGui::SetNextWindowPos(at(300, 190));
    ImGui::SetNextWindowSize(ImVec2(400 * k, 170 * k));
    if (ImGui::BeginPopupModal("question", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove)) {
        ImDrawList* outer = draw;
        draw = ImGui::GetWindowDrawList();
        outline(col(theme::frame_edge), 1, 300, 190, 400, 170);
        label(text, 320, 206, 360, 84);
        if (button(yes, 320, 306, 175, 34, Look::Plain)) answer = 1;
        if (button(no, 505, 306, 175, 34, Look::Plain) || ImGui::IsKeyPressed(ImGuiKey_Escape)) answer = 0;
        if (answer >= 0) ImGui::CloseCurrentPopup();
        draw = outer;
        ImGui::EndPopup();
    }
    return answer;
}

Point to_window(float x, float y) { return {origin.x + x * k, origin.y + y * k}; }
int picture_width(int percent) { return int(canvas_w * percent / 100); }
int picture_height(int percent) { return int(canvas_h * percent / 100); }
} // namespace linux_view
