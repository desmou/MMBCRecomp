// SPDX-License-Identifier: GPL-3.0-only
// The Linux launcher's window: the Windows launcher's look (windows/LauncherView.cpp), drawn with Dear ImGui on the same
// 1000 by 570 canvas scaled to the window, and its controls at the same places. Nothing here knows about discs or
// builds; the game's colours, names and pictures come from game_linux.h (release/game.json).
#pragma once
#include <string>

struct SDL_Renderer;
struct SDL_Window;

namespace linux_view {
// In the Windows view's order: a setting's page in the settings table is this number.
enum class Page { Home, Display, Picture, Game, Controls, Build };
// The Controls page draws two device cards from y 132 to here; its settings start below them.
inline constexpr int device_cards_bottom = 236;

struct State {
    bool installed = false;  // a build of this version or an earlier one is there
    bool current = false;    // this version's build is ready
    bool standalone = false; // a downloaded launcher, not yet installed
    bool portable = false;   // everything in Data beside the program
};

enum class Look {
    Primary,  // Play / Choose ISO…: the action colour, a cut corner and an arrow
    Nav,      // the sidebar's pages
    Plain,    // a framed button
    Tab,      // Display / Picture: a framed button with a bar under the current one
    Side,     // a framed button on the sidebar (Use existing installation…, Update Game)
};

// Dear ImGui, its fonts and its look, for a window (window: null for pictures drawn with no window)
void initialize(SDL_Window* window, SDL_Renderer* renderer);
void destroy();
// One frame: begin, the page's controls, end. width, height: the drawing's size (a window's or a picture's).
void begin(float width, float height, Page page, const State& state);
void end(SDL_Renderer* renderer);

// Controls, placed on the canvas. Each returns true when it is used. A label's "##..." only names the control.
bool button(const char* label, int x, int y, int w, int h, Look look, bool enabled = true, bool current = false);
bool checkbox(const char* label, bool* value, int x, int y, int w, bool enabled = true);
// A setting's row at y: its name, then its list (items: the choices' names; index: the one chosen).
bool field(const char* name, int* index, const char* const* items, int count, int y, bool enabled = true);
// Text in a box, from its top, wrapped to its width; \n starts a line. footer: on the footer's colour.
void label(const std::string& text, int x, int y, int w, int h, bool dim = false);

// A question over the window, with two answers: returns 1 for yes, 0 for no, -1 while it waits.
int question(const std::string& text, const char* yes, const char* no);

// The size of a picture drawn with no window: the canvas at percent of its size
int picture_width(int percent);
// Where a point of the canvas is in the window, as the last frame placed it (for tests that click).
struct Point { float x, y; };
Point to_window(float x, float y);
int picture_height(int percent);
} // namespace linux_view
