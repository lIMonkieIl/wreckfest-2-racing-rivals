#pragma once
#include <windows.h>
#include <functional>

struct ImFont;

namespace rivals {

// Fonts taken from the game. Each entry is valid while the draw callback runs.
struct Fonts {
    ImFont* hud = nullptr;      // Barlow Condensed Bold.
    ImFont* title = nullptr;    // Larger Barlow Condensed Bold for headings.
    ImFont* bold = nullptr;     // Barlow Bold, as used on reward cards.
    ImFont* regular = nullptr;  // Barlow Medium.
};
Fonts RendererFonts();

using DrawCallback = std::function<void(HWND window, float width, float height)>;

bool InstallRenderer(DrawCallback callback);
void ShutdownRenderer();
void SetRendererInput(bool interactive, bool captureKeyboard);
void SuppressRendererEscape();
#ifdef RACINGRIVALS_TEST_BUILD
void SetRendererTestInput();
void SetRendererTestFont(const wchar_t* path);
#endif

} // namespace rivals
