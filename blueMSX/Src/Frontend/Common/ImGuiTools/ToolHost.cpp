/*****************************************************************************
** blueMSX+ native port - the windows of the ImGui tools
**
** ImGuiWindow.h and ImGuiHost.h over SDL3: what Win32/ImGui/ImGuiWindow.cpp
** does with a Win32 window, a D3D11 swap chain and a context per tool.
** Sizes are in logical units, which are Windows' px at 96 DPI; the scale is
** what the desktop asks beyond the logical one (X11 with a larger DPI, say).
** The zoom is the Windows one: Ctrl+wheel, Ctrl+plus, Ctrl+minus, Ctrl+0.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ToolHost.h"
#include "ImGuiHost.h"
#include "ImGuiTheme.h"
#include "DetailedMixer.h"
#include "ControlDeck.h"
#include "VdpViewer.h"
#include "ToolHostInternal.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include <SDL3/SDL_vulkan.h>

extern "C" {
#include "Properties.h"
#include "Platform.h"
#include "Language.h"
}

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#define FRAME_MIN_MS 16

/* A tool, or a popup of one: a menu, or a tooltip that would not fit in it. */
enum { KIND_TOOL, KIND_MENU, KIND_TIP };

struct ImGuiToolWindow {
    ImGuiToolDesc   desc;
    char            id[32];
    char            title[256];
    SDL_Window*     window;
    SDL_Renderer*   renderer;
    ImGuiContext*   ctx;
    ImGuiStyle      baseStyle;
    UiTokens        tokens;
    bool            dark;
    bool            gl;             /* SDL's OpenGL renderer */
    float           dpiScale;
    float           zoom;
    float           appliedZoom;
    ImFont*         fonts[UI_FONT_COUNT];
    float           fontEm[UI_FONT_COUNT];
    bool            inFrame;
    bool            closePending;
    bool            wheelTaken;
    bool            wheelTakenNext;
    int             kind;
    ImGuiToolWindow* parent;        /* a popup's tool */
    int             fitW, fitH;     /* FIT_CONTENT and popups: the size the last frame asked for */
    /* IMGUI_TOOL_TIPS_OUTSIDE: the tip this frame asked for, where, and its window */
    bool            tipWanted;
    char            tipText[512];
    float           tipX, tipY;
    ImGuiToolWindow* tip;
    std::vector<ToolMenuItem> menu;
    ImGuiToolWindow* next;
};

static ImGuiToolWindow* windows;
static ImGuiToolWindow* drawing;
static Uint64           lastFrame;
static SDL_Window*      mainWindow;        /* the frontend's, when it is SDL's */
static char             pendingSnap[1024];     /* the test harness's "toolsnap" */
static int            (*modalQuery)(void);
static void           (*glRestore)(void);   /* the frontend's GL context back */
static int              glWindows;          /* tool windows drawn with OpenGL */
static int              glDepth;
static std::vector<std::function<void()>> deferred;

static const float zoomSteps[] = { 0.5f, 0.67f, 0.75f, 0.8f, 0.9f, 1.0f, 1.1f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f };
#define ZOOM_STEPS ((int)(sizeof(zoomSteps) / sizeof(zoomSteps[0])))

/* ---- fonts ---------------------------------------------------------------- */

static const char* firstFile(const char* const* paths)
{
    for (; *paths; paths++) {
        if (platformIsFile(*paths)) return *paths;
    }
    return NULL;
}

static const char* const bodyFonts[] = {
    "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/local/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/local/share/fonts/dejavu/DejaVuSans.ttf",
    "C:/Windows/Fonts/segoeui.ttf",
    NULL
};
static const char* const strongFonts[] = {
    "/usr/share/fonts/noto/NotoSans-SemiBold.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf",
    "/usr/share/fonts/google-noto/NotoSans-SemiBold.ttf",
    "/usr/share/fonts/noto/NotoSans-Bold.ttf",
    "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
    "/usr/local/share/fonts/noto/NotoSans-SemiBold.ttf",
    "/usr/local/share/fonts/dejavu/DejaVuSans-Bold.ttf",
    "C:/Windows/Fonts/seguisb.ttf",
    NULL
};
static const char* const monoFonts[] = {
    "/usr/share/fonts/noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/dejavu/DejaVuSansMono.ttf",
    "/usr/local/share/fonts/dejavu/DejaVuSansMono.ttf",
    "C:/Windows/Fonts/consola.ttf",
    NULL
};
static const char* const cjkFonts[] = {
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/local/share/fonts/noto/NotoSansCJK-Regular.ttc",
    "C:/Windows/Fonts/YuGothM.ttc",
    "C:/Windows/Fonts/msgothic.ttc",
    NULL
};

static bool needsCjk()
{
    Properties* p = propGetGlobalProperties();
    return p != NULL && (p->language == EMU_LANG_JAPANESE || p->language == EMU_LANG_KOREAN ||
                         p->language == EMU_LANG_CHINESESIMP || p->language == EMU_LANG_CHINESETRAD);
}

static ImFont* addFont(const char* const* paths, bool cjk)
{
    ImGuiIO& io = ImGui::GetIO();
    const char* f = firstFile(paths);
    ImFont* font = f != NULL ? io.Fonts->AddFontFromFileTTF(f) : NULL;
    if (font == NULL) font = io.Fonts->AddFontDefault();
    const char* c = cjk ? firstFile(cjkFonts) : NULL;
    if (c != NULL) {
        ImFontConfig cfg;
        cfg.MergeMode = true;
        io.Fonts->AddFontFromFileTTF(c, 0.0f, &cfg);
    }
    return font;
}

/* ---- icons ---- */

/* The tools ask for Segoe Fluent Icons code points. Without Microsoft's font
** (SegoeIcons.ttf or segmdl2.ttf copied from Windows), Symbols Nerd Font
** or any font patched by Nerd Fonts stands in, each glyph drawn from its nearest Codicon or Font Awesome one. */
static const struct { ImWchar segoe, nerd; } nerdIcons[] = {
    { 0xE768, 0xF04B },     /* Play            fa-play */
    { 0xE769, 0xF04C },     /* Pause           fa-pause */
    { 0xE71A, 0xF04D },     /* Stop            fa-stop */
    { 0xE892, 0xF048 },     /* Previous        fa-step_backward */
    { 0xE893, 0xF051 },     /* Next            fa-step_forward */
    { 0xE7E8, 0xF011 },     /* PowerButton     fa-power_off */
    { 0xEB9E, 0xF04A },     /* Rewind          fa-backward */
    { 0xEB9D, 0xF04E },     /* FastForward     fa-forward */
    { 0xE7F4, 0xEA7A },     /* TVMonitor       cod-vm */
    { 0xF0E2, 0xF009 },     /* GridView        fa-th_large */
    { 0xE950, 0xEC19 },     /* Processing      cod-chip */
    { 0xE841, 0xEBA0 },     /* PinFill         cod-pinned */
    { 0xE890, 0xEA70 },     /* View            cod-eye */
    { 0xE70F, 0xEA73 },     /* Edit            cod-edit */
    { 0xE945, 0xF0E7 },     /* LightningBolt   fa-bolt */
    { 0xE70D, 0xEAB4 },     /* ChevronDown     cod-chevron_down */
    { 0xE70E, 0xEAB7 },     /* ChevronUp       cod-chevron_up */
    { 0xE738, 0xEB3B },     /* Remove          cod-remove */
    { 0xE710, 0xEA60 },     /* Add             cod-add */
    { 0xE9A6, 0xEB4D },     /* FitPage         cod-screen_normal */
    { 0xE739, 0xEA72 },     /* Checkbox        cod-primitive_square */
    { 0xE8FD, 0xEB17 },     /* BulletedList    cod-list_unordered */
    { 0xE740, 0xEB4C },     /* FullScreen      cod-screen_full */
    { 0xE80A, 0xF00A },     /* 3x3 grid        fa-th */
    { 0xECA5, 0xEBEB },     /* Tiles           cod-layout */
    { 0xE8EC, 0xEA66 },     /* Tag             cod-tag */
    { 0xE91B, 0xEAEA },     /* Photo           cod-file_media */
    { 0xE8AC, 0xEA90 },     /* Rename          cod-symbol_numeric */
    { 0xE7BA, 0xEA6C },     /* Warning         cod-warning */
    { 0xE73E, 0xEAB2 },     /* CheckMark       cod-check */
};

/* A TrueType or OpenType file fontconfig matches to pattern, or "". Nerd Fonts'
** "Propo" faces draw the symbols at their size, the "Mono" ones in one cell. */
static std::string fontconfigFile(const char* pattern)
{
#ifdef _WIN32
    /* No fontconfig: Windows has the Segoe icon fonts the tools were made for. */
    static const struct { const char* pattern; const char* file; } windowsFonts[] = {
        { ":family=Segoe Fluent Icons", "SegoeIcons.ttf" },
        { ":family=Segoe MDL2 Assets",  "segmdl2.ttf" },
    };
    const char* windir = getenv("WINDIR");
    for (const auto& f : windowsFonts) {
        if (strcmp(pattern, f.pattern) != 0) continue;
        std::string path = std::string(windir ? windir : "C:/Windows") + "/Fonts/" + f.file;
        if (FILE* probe = fopen(path.c_str(), "rb")) {
            fclose(probe);
            return path;
        }
    }
    return std::string();
#else
    char cmd[160];
    char line[1024];
    std::string file;
    int best = -1;
    snprintf(cmd, sizeof(cmd), "fc-list --format='%%{file}\\n' '%s' 2>/dev/null", pattern);
    FILE* f = popen(cmd, "r");
    if (f == NULL) return file;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        size_t n = strlen(line);
        if (n <= 4 || (strcmp(line + n - 4, ".ttf") != 0 && strcmp(line + n - 4, ".otf") != 0)) continue;
        int score = strstr(line, "NerdFontPropo") ? 2 : strstr(line, "NerdFontMono") ? 0 : 1;
        if (strstr(line, "Regular")) score += 3;
        if (score > best) {
            best = score;
            file = line;
        }
    }
    pclose(f);
    return file;
#endif
}

/* ImGui sizes a font by its ascent plus descent (hhea), the tools by its em:
** the ratio of the two, from the font's own tables, as Windows does. */
static float emRatio(const char* path)
{
    size_t size = 0;
    unsigned char* d = (unsigned char*)SDL_LoadFile(path, &size);
    auto u16 = [&](size_t o) { return (unsigned)((d[o] << 8) | d[o + 1]); };
    auto u32 = [&](size_t o) { return (u16(o) << 16) | u16(o + 2); };
    unsigned upem = 0;
    int asc = 0, desc = 0;
    if (d != NULL && size >= 12) {
        unsigned n = u16(4);
        for (unsigned i = 0; i < n && 12 + 16 * (i + 1) <= size; i++) {
            size_t rec = 12 + 16 * i;
            size_t off = u32(rec + 8);
            if (memcmp(d + rec, "head", 4) == 0 && off + 20 <= size) upem = u16(off + 18);
            if (memcmp(d + rec, "hhea", 4) == 0 && off + 8 <= size) {
                asc  = (short)u16(off + 4);
                desc = (short)u16(off + 6);
            }
        }
    }
    SDL_free(d);
    return upem && asc > desc ? (float)(asc - desc) / upem : 1.0f;
}

static const char* iconFile(bool* nerd)
{
    static std::string file;
    static bool looked = false, isNerd = false;
    if (!looked) {
        looked = true;
        file = fontconfigFile(":family=Segoe Fluent Icons");
        if (file.empty()) file = fontconfigFile(":family=Segoe MDL2 Assets");
        if (file.empty()) {
            /* Any patched Nerd Font has the symbols at the same code points. */
            file = fontconfigFile(":family=Symbols Nerd Font");
            if (file.empty()) file = fontconfigFile(":charset=ea60 ea7a eba0 f04b f011");
            isNerd = !file.empty();
        }
    }
    *nerd = isNerd;
    return file.empty() ? NULL : file.c_str();
}

static ImFont* addIconFont(float* em)
{
    bool nerd;
    const char* f = iconFile(&nerd);
    ImFont* font = f != NULL ? ImGui::GetIO().Fonts->AddFontFromFileTTF(f) : NULL;
    *em = font != NULL ? emRatio(f) : 1.0f;
    if (font != NULL && nerd) {
        for (const auto& i : nerdIcons) font->AddRemapCodepoint(i.segoe, i.nerd);
    }
    return font;
}

/* Body first, the context's default. */
static void loadFonts(ImGuiToolWindow* w)
{
    bool cjk = needsCjk();
    for (int i = 0; i < UI_FONT_COUNT; i++) w->fontEm[i] = 1.0f;
    w->fonts[UI_FONT_BODY]   = addFont(bodyFonts, cjk);
    w->fonts[UI_FONT_STRONG] = addFont(strongFonts, cjk);
    w->fonts[UI_FONT_MONO]   = addFont(monoFonts, false);
    w->fonts[UI_FONT_ICON]   = addIconFont(&w->fontEm[UI_FONT_ICON]);
}

/* ---- style, scale and zoom ------------------------------------------------ */

/* What the desktop scales beyond its logical units. */
static float windowScale(SDL_Window* window)
{
    float display = SDL_GetWindowDisplayScale(window);
    float density = SDL_GetWindowPixelDensity(window);
    float s = density > 0 ? display / density : 1.0f;
    return s > 0.25f && s < 8.0f ? s : 1.0f;
}

static void buildBaseStyle(ImGuiToolWindow* w)
{
    if (w->desc.flags & IMGUI_TOOL_ALWAYS_DARK) {
        ImGuiStyle style;
        w->dark = true;
        ImGui::StyleColorsDark(&style);
        w->baseStyle = style;
    }
    else {
        w->dark = imguiThemeIsDark();
        imguiThemeBuildTokens(&w->tokens, w->dark, imguiThemeReadAccent(w->dark));
        imguiThemeBuildStyle(&w->baseStyle, w->tokens, 14 * w->fontEm[UI_FONT_BODY]);
    }
}

static void applyDpi(ImGuiToolWindow* w, float scale)
{
    ImGuiStyle& style = ImGui::GetStyle();
    w->dpiScale = scale;
    w->appliedZoom = w->zoom;
    style = w->baseStyle;
    style.ScaleAllSizes(scale * w->zoom);
    style.FontScaleDpi = scale * w->zoom;
    if (!(w->desc.flags & IMGUI_TOOL_ALWAYS_DARK)) {
        float s = scale * w->zoom;
        float font = floorf(14 * w->fontEm[UI_FONT_BODY] * s + 0.5f);
        style.FramePadding.y = (floorf(24 * s + 0.5f) - font) / 2;
    }
}

static float zoomFromPct(int pct)
{
    float z = pct / 100.0f, best = 1.0f;
    if (pct < 50 || pct > 250) return 1.0f;
    for (int i = 0; i < ZOOM_STEPS; i++) {
        if (fabsf(zoomSteps[i] - z) < fabsf(best - z)) best = zoomSteps[i];
    }
    return best;
}

static void notePlacement(ImGuiToolWindow* w)
{
    ToolWindowPlacement* p = w->desc.placement;
    if (p == NULL || w->window == NULL ||
        (SDL_GetWindowFlags(w->window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN))) {
        return;
    }
    int x, y, cw, ch;
    SDL_GetWindowPosition(w->window, &x, &y);
    SDL_GetWindowSize(w->window, &cw, &ch);
    p->x = x;
    p->y = y;
    p->width = (int)(cw * w->dpiScale + 0.5f);
    p->height = (int)(ch * w->dpiScale + 0.5f);
    p->dpi = (int)(w->dpiScale * 96 + 0.5f);
    p->zoomPct = (int)(w->zoom * 100 + 0.5f);
}

static void stepZoom(ImGuiToolWindow* w, int dir)
{
    float old = w->zoom;
    int i;
    if (dir == 0) {
        w->zoom = 1.0f;
    }
    else if (dir > 0) {
        for (i = 0; i < ZOOM_STEPS - 1 && zoomSteps[i] <= w->zoom + 0.001f; i++) {}
        w->zoom = zoomSteps[i];
    }
    else {
        for (i = ZOOM_STEPS - 1; i > 0 && zoomSteps[i] >= w->zoom - 0.001f; i--) {}
        w->zoom = zoomSteps[i];
    }
    if (w->zoom == old) return;
    if (w->desc.placement) w->desc.placement->zoomPct = (int)(w->zoom * 100 + 0.5f);
    if (!(w->desc.flags & IMGUI_TOOL_FIT_CONTENT)) {
        int cw, ch;
        SDL_GetWindowSize(w->window, &cw, &ch);
        SDL_SetWindowSize(w->window, (int)(cw * w->zoom / old + 0.5f), (int)(ch * w->zoom / old + 0.5f));
    }
}

/* ---- windows -------------------------------------------------------------- */

static ImGuiToolWindow* findOpen(const char* id)
{
    for (ImGuiToolWindow* w = windows; w; w = w->next) {
        if (w->kind == KIND_TOOL && strcmp(w->id, id) == 0 && !w->closePending) return w;
    }
    return NULL;
}

static ImGuiToolWindow* findWindow(SDL_WindowID id)
{
    for (ImGuiToolWindow* w = windows; w; w = w->next) {
        if (w->window && SDL_GetWindowID(w->window) == id) return w;
    }
    return NULL;
}

/* OpenGL tool windows share the thread with QblueMSX's screen, which is
** OpenGL too: Qt and SDL each keep the context they believe is current, and
** neither sees the other change it. Around everything that may reach SDL's
** GL renderer, SDL is told that nothing is current (so its renderer binds
** its own context) and afterwards the frontend binds its own again. */
static void glEnter()
{
    if (glWindows > 0 && glDepth++ == 0) SDL_GL_MakeCurrent(NULL, NULL);
}

static void glLeave()
{
    if (glDepth > 0 && --glDepth == 0) {
        SDL_GL_MakeCurrent(NULL, NULL);
        if (glRestore) glRestore();
    }
}

struct GlScope {
    GlScope() { glEnter(); }
    ~GlScope() { glLeave(); }
};

void toolHostGlEnter(void) { glEnter(); }
void toolHostGlLeave(void) { glLeave(); }
void toolHostSetGlRestore(void (*restore)(void)) { glRestore = restore; }

static void destroyWindow(ImGuiToolWindow* w)
{
    /* Its popups go first: SDL would take their windows with it. */
    for (ImGuiToolWindow* c = windows; c; ) {
        ImGuiToolWindow* next = c->next;
        if (c->parent == w) {
            destroyWindow(c);
            next = windows;
        }
        c = next;
    }
    if (w->parent && w->parent->tip == w) w->parent->tip = NULL;
    ImGuiToolWindow** link = &windows;
    while (*link && *link != w) link = &(*link)->next;
    if (*link) *link = w->next;

    if (w->kind == KIND_TOOL) notePlacement(w);
    GlScope gl;
    if (w->ctx) {
        ImGuiContext* prev = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(w->ctx);
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext(w->ctx);
        ImGui::SetCurrentContext(prev != w->ctx ? prev : NULL);
    }
    if (w->renderer) SDL_DestroyRenderer(w->renderer);
    if (w->window) SDL_DestroyWindow(w->window);
    if (w->kind == KIND_TOOL && w->desc.closed) w->desc.closed(w->desc.ref);
    if (w->gl) glWindows--;
    delete w;
}

/* The size what was drawn asks for, as Windows measures it. */
static void measureContent(ImGuiToolWindow* w)
{
    ImGuiWindow* host = ImGui::GetCurrentWindow();
    ImVec2 start = host->DC.CursorStartPos;
    float cw = ImMax(host->DC.CursorMaxPos.x, host->DC.IdealMaxPos.x) - start.x;
    float ch = ImMax(host->DC.CursorMaxPos.y, host->DC.IdealMaxPos.y) - start.y;
    w->fitW = (int)ceilf(cw + host->WindowPadding.x * 2);
    w->fitH = (int)ceilf(ch + host->WindowPadding.y * 2);
}

static void fitWindow(ImGuiToolWindow* w)
{
    int cw, ch;
    if (w->fitW <= 0 || w->fitH <= 0 || w->closePending) return;
    SDL_GetWindowSize(w->window, &cw, &ch);
    if (cw != w->fitW || ch != w->fitH) SDL_SetWindowSize(w->window, w->fitW, w->fitH);
}

static ImGuiToolWindow* openPopup(ImGuiToolWindow* parent, int kind, float x, float y);

/* The tip the frame asked for, below its item, in a popup of its own. */
static void updateTip(ImGuiToolWindow* w)
{
    if (!w->tipWanted) {
        if (w->tip && !(SDL_GetWindowFlags(w->tip->window) & SDL_WINDOW_HIDDEN)) SDL_HideWindow(w->tip->window);
        return;
    }
    if (w->tip == NULL) {
        w->tip = openPopup(w, KIND_TIP, w->tipX, w->tipY);
        if (w->tip == NULL) return;
    }
    else {
        SDL_SetWindowPosition(w->tip->window, (int)w->tipX, (int)w->tipY);
        if (SDL_GetWindowFlags(w->tip->window) & SDL_WINDOW_HIDDEN) SDL_ShowWindow(w->tip->window);
    }
    snprintf(w->tip->tipText, sizeof(w->tip->tipText), "%s", w->tipText);
}

static void renderFrame(ImGuiToolWindow* w)
{
    if (w->inFrame || w->closePending || (SDL_GetWindowFlags(w->window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN))) {
        return;
    }
    ImGuiContext* prev = ImGui::GetCurrentContext();
    GlScope gl;
    w->inFrame = true;
    ImGui::SetCurrentContext(w->ctx);

    float scale = windowScale(w->window);
    if (scale != w->dpiScale || w->zoom != w->appliedZoom) applyDpi(w, scale);

    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##imguiWindow", NULL,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    w->wheelTakenNext = false;
    w->tipWanted = false;
    ImGuiToolWindow* prevDrawing = drawing;
    drawing = w;
    if (w->desc.draw) w->desc.draw(w, w->desc.ref);
    drawing = prevDrawing;
    w->wheelTaken = w->wheelTakenNext;
    ImGui::SetCurrentContext(w->ctx);
    if ((w->desc.flags & IMGUI_TOOL_FIT_CONTENT) || w->kind != KIND_TOOL) measureContent(w);
    ImGui::End();
    ImGui::Render();

    const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    ImGuiIO& io = ImGui::GetIO();
    SDL_SetRenderScale(w->renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColorFloat(w->renderer, bg.x, bg.y, bg.z, 1.0f);
    SDL_RenderClear(w->renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), w->renderer);
    if (pendingSnap[0] && w->kind == KIND_TOOL) {
        SDL_Surface* shot = SDL_RenderReadPixels(w->renderer, NULL);
        if (shot != NULL) {
            SDL_SaveBMP(shot, pendingSnap);
            SDL_DestroySurface(shot);
        }
        pendingSnap[0] = 0;
    }
    SDL_RenderPresent(w->renderer);

    w->inFrame = false;
    ImGui::SetCurrentContext(prev);
    if (w->desc.flags & IMGUI_TOOL_TIPS_OUTSIDE) updateTip(w);
    if ((w->desc.flags & IMGUI_TOOL_FIT_CONTENT) || w->kind != KIND_TOOL) fitWindow(w);
}

/* The Vulkan renderer runs on the CPU (lavapipe: a GPU without Vulkan,
** like the Intel HD 3000). Its threads then take the CPU the emulator needs;
** SDL's own software renderer costs far less for these windows. */
static bool vulkanOnCpu(SDL_Renderer* renderer)
{
    typedef void (*GetProperties)(VkPhysicalDevice, void*);
    typedef SDL_FunctionPointer (*GetProc)(VkInstance, const char*);
    SDL_PropertiesID props = SDL_GetRendererProperties(renderer);
    VkInstance instance = (VkInstance)SDL_GetPointerProperty(props, SDL_PROP_RENDERER_VULKAN_INSTANCE_POINTER, NULL);
    VkPhysicalDevice device = (VkPhysicalDevice)SDL_GetPointerProperty(props, SDL_PROP_RENDERER_VULKAN_PHYSICAL_DEVICE_POINTER, NULL);
    GetProc getProc = (GetProc)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (instance == NULL || device == NULL || getProc == NULL) return false;
    GetProperties getProperties = (GetProperties)getProc(instance, "vkGetPhysicalDeviceProperties");
    if (getProperties == NULL) return false;
    /* VkPhysicalDeviceProperties: apiVersion, driverVersion, vendorID,
    ** deviceID, deviceType (VK_PHYSICAL_DEVICE_TYPE_CPU = 4), ... */
    alignas(8) uint32_t properties[1024] = {};
    getProperties(device, properties);
    return properties[4] == 4;
}

/* Its renderer and ImGui context, and into the list; on failure w is gone. */
static bool attach(ImGuiToolWindow* w)
{
    /* Vulkan on the CPU is skipped, and then "gpu" too (Vulkan as well):
    ** OpenGL on the GPU instead (old GPUs without Vulkan). */
    static const char* const drivers[] = { "vulkan", "gpu", "opengl", "software" };
    static bool cpuVulkan = false;
    glWindows++;    /* while the renderer is made: it may be OpenGL */
    GlScope gl;
    for (size_t i = 0; w->window != NULL && w->renderer == NULL && i < SDL_arraysize(drivers); i++) {
        if (cpuVulkan && i < 2) continue;
        w->renderer = SDL_CreateRenderer(w->window, drivers[i]);
        if (w->renderer != NULL && i == 0 && vulkanOnCpu(w->renderer)) {
            SDL_DestroyRenderer(w->renderer);
            w->renderer = NULL;
            cpuVulkan = true;
        }
    }
    w->gl = w->renderer != NULL && strcmp(SDL_GetRendererName(w->renderer), "opengl") == 0;
    if (!w->gl) glWindows--;
    if (w->renderer == NULL) {
        fprintf(stderr, "blueMSX+: no window for %s: %s\n", w->id, SDL_GetError());
        if (w->window) SDL_DestroyWindow(w->window);
        delete w;
        return false;
    }
    SDL_SetRenderVSync(w->renderer, 0);     /* the frontend's own window waits for vblank */
    w->next = windows;
    windows = w;

    ImGuiContext* prev = ImGui::GetCurrentContext();
    IMGUI_CHECKVERSION();
    w->ctx = ImGui::CreateContext();
    ImGui::SetCurrentContext(w->ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = NULL;
    io.UserData = w;
    loadFonts(w);
    buildBaseStyle(w);
    if (w->kind != KIND_TOOL) {
        /* Popups look like ImGui's own. */
        w->baseStyle.Colors[ImGuiCol_WindowBg] = w->baseStyle.Colors[ImGuiCol_PopupBg];
        w->baseStyle.WindowBorderSize = 1.0f;
        w->baseStyle.WindowPadding = w->kind == KIND_TIP ? ImVec2(8, 6) : ImVec2(4, 4);
    }
    ImGui_ImplSDL3_InitForSDLRenderer(w->window, w->renderer);
    ImGui_ImplSDLRenderer3_Init(w->renderer);
    applyDpi(w, windowScale(w->window));
    ImGui::SetCurrentContext(prev);
    return true;
}

static void drawTip(ImGuiToolWindow* w, void*)
{
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32);
    ImGui::TextUnformatted(w->tipText);
    ImGui::PopTextWrapPos();
}

static void drawMenu(ImGuiToolWindow* w, void*)
{
    for (size_t i = 0; i < w->menu.size(); i++) {
        ImGui::PushID((int)i);
        if (ImGui::Selectable(w->menu[i].label)) {
            void (*fn)() = w->menu[i].fn;
            w->closePending = true;
            if (fn) toolHostDefer(fn);
        }
        ImGui::PopID();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) w->closePending = true;
}

static ImGuiToolWindow* openPopup(ImGuiToolWindow* parent, int kind, float x, float y)
{
    ImGuiToolWindow* w = new ImGuiToolWindow();
    w->kind = kind;
    w->parent = parent;
    snprintf(w->id, sizeof(w->id), "%s", kind == KIND_TIP ? "tip" : "menu");
    w->desc.id = w->id;
    w->desc.title = w->title;
    w->desc.flags = parent->desc.flags & IMGUI_TOOL_ALWAYS_DARK;
    w->desc.draw = kind == KIND_TIP ? drawTip : drawMenu;
    w->dpiScale = 1.0f;
    w->zoom = w->appliedZoom = parent->zoom;
    SDL_WindowFlags flags = (kind == KIND_TIP ? SDL_WINDOW_TOOLTIP : SDL_WINDOW_POPUP_MENU) | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    w->window = SDL_CreatePopupWindow(parent->window, (int)x, (int)y, 16, 16, flags);
    if (!attach(w)) return NULL;
    return w;
}

extern "C" ImGuiToolWindow* imguiToolOpen(const ImGuiToolDesc* desc)
{
    ImGuiToolWindow* w = findOpen(desc->id);
    if (w) {
        if (SDL_GetWindowFlags(w->window) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(w->window);
        SDL_RaiseWindow(w->window);
        return w;
    }
    if (!SDL_WasInit(SDL_INIT_VIDEO) && !SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        fprintf(stderr, "blueMSX+: no window for %s: %s\n", desc->id, SDL_GetError());
        return NULL;
    }
    /* The tools close with their own windows, never the program. */
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");

    w = new ImGuiToolWindow();
    w->desc = *desc;
    snprintf(w->id, sizeof(w->id), "%s", desc->id);
    snprintf(w->title, sizeof(w->title), "%s", desc->title ? desc->title : "");
    w->desc.id = w->id;
    w->desc.title = w->title;
    w->dpiScale = w->zoom = w->appliedZoom = 1.0f;
    if (desc->placement) {
        w->zoom = zoomFromPct(desc->placement->zoomPct);
        desc->placement->zoomPct = (int)(w->zoom * 100 + 0.5f);
    }

    /* Its last size, else the one asked for; never beyond the screen. */
    int width = (int)(desc->width * w->zoom), height = (int)(desc->height * w->zoom);
    const ToolWindowPlacement* kept = desc->placement;
    if (kept && kept->width > 0 && kept->width <= 16384 && kept->height > 0 && kept->height <= 16384) {
        int dpi = kept->dpi >= 48 && kept->dpi <= 960 ? kept->dpi : 96;
        int minW = (desc->flags & IMGUI_TOOL_FIT_CONTENT) ? 1 : 320;
        int minH = (desc->flags & IMGUI_TOOL_FIT_CONTENT) ? 1 : 240;
        width = SDL_max(kept->width * 96 / dpi, minW);
        height = SDL_max(kept->height * 96 / dpi, minH);
    }
    SDL_Rect usable;
    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    if (display && SDL_GetDisplayUsableBounds(display, &usable)) {
        width = SDL_min(width, usable.w - 40);
        height = SDL_min(height, usable.h - 60);
    }

    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    if (desc->flags & IMGUI_TOOL_NO_ACTIVATE) flags |= SDL_WINDOW_NOT_FOCUSABLE;
    if (desc->flags & IMGUI_TOOL_FIT_CONTENT) flags &= ~SDL_WINDOW_RESIZABLE;
    w->window = SDL_CreateWindow(w->title, width, height, flags);
    /* A child window: tiling window managers let it float, as a dialog. */
    if (w->window && mainWindow) SDL_SetWindowParent(w->window, mainWindow);
    if (!attach(w)) return NULL;

    SDL_ShowWindow(w->window);
    if (!(desc->flags & IMGUI_TOOL_NO_ACTIVATE)) SDL_RaiseWindow(w->window);
    renderFrame(w);
    return w;
}

extern "C" void imguiToolClose(ImGuiToolWindow* w)
{
    if (w == NULL) return;
    if (w->inFrame) w->closePending = true;
    else destroyWindow(w);
}

extern "C" void imguiToolCloseAll(void)
{
    while (windows) destroyWindow(windows);
}

extern "C" int imguiToolIsOpen(const char* id)
{
    return findOpen(id) != NULL;
}

extern "C" void imguiToolMainMinimized(int minimized)
{
    for (ImGuiToolWindow* w = windows; w; w = w->next) {
        if (minimized) SDL_HideWindow(w->window);
        else SDL_ShowWindow(w->window);
    }
}

extern "C" int imguiToolLostDevice(ImGuiToolWindow*)
{
    return 0;
}

extern "C" float imguiToolScale(ImGuiToolWindow* w)
{
    return w ? w->dpiScale * w->zoom : 1.0f;
}

/* Below the hovered item, outside a window too small to hold it. */
extern "C" int imguiToolTipOutside(const char* text)
{
    ImGuiToolWindow* w = drawing;
    if (w == NULL || w->kind != KIND_TOOL || !(w->desc.flags & IMGUI_TOOL_TIPS_OUTSIDE)) return 0;
    w->tipWanted = true;
    snprintf(w->tipText, sizeof(w->tipText), "%s", text);
    w->tipX = ImGui::GetItemRectMin().x;
    w->tipY = ImGui::GetItemRectMax().y + 4;
    return 1;
}

extern "C" void imguiToolHideTip(void)
{
    for (ImGuiToolWindow* w = windows; w; w = w->next) {
        if (w->kind == KIND_TIP && !(SDL_GetWindowFlags(w->window) & SDL_WINDOW_HIDDEN)) SDL_HideWindow(w->window);
    }
}

void toolHostPopupMenu(float x, float y, const ToolMenuItem* items, int count)
{
    ImGuiToolWindow* parent = drawing;
    if (parent == NULL) return;
    ImGuiToolWindow* m = openPopup(parent, KIND_MENU, x, y);
    if (m == NULL) return;
    m->menu.assign(items, items + count);
}

void toolHostDefer(std::function<void()> fn)
{
    deferred.push_back(std::move(fn));
}

bool toolHostMainBlocked()
{
    return modalQuery != NULL && modalQuery() != 0;
}

ImGuiToolWindow* imguiHostCurrentWindow()          { return drawing; }
bool             imguiHostIsDark(ImGuiToolWindow* w) { return w ? w->dark : true; }
const UiTokens*  imguiHostTokens(ImGuiToolWindow* w) { return w ? &w->tokens : NULL; }
ImFont*          imguiHostFont(ImGuiToolWindow* w, UiFont role) { return w ? w->fonts[role] : NULL; }
float imguiHostFontSize(ImGuiToolWindow* w, UiFont role, float em)
{
    return w ? em * w->fontEm[role] : em;
}
void imguiHostTakeWheel()
{
    if (drawing) drawing->wheelTakenNext = true;
}

/* ---- the frontend's side -------------------------------------------------- */

static SDL_WindowID eventWindow(const SDL_Event* ev)
{
    if (ev->type >= SDL_EVENT_WINDOW_FIRST && ev->type <= SDL_EVENT_WINDOW_LAST) return ev->window.windowID;
    switch (ev->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:                     return ev->key.windowID;
    case SDL_EVENT_TEXT_INPUT:                                          return ev->text.windowID;
    case SDL_EVENT_TEXT_EDITING:                                        return ev->edit.windowID;
    case SDL_EVENT_MOUSE_MOTION:                                        return ev->motion.windowID;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:   return ev->button.windowID;
    case SDL_EVENT_MOUSE_WHEEL:                                         return ev->wheel.windowID;
    case SDL_EVENT_DROP_FILE: case SDL_EVENT_DROP_TEXT:
    case SDL_EVENT_DROP_BEGIN: case SDL_EVENT_DROP_COMPLETE:
    case SDL_EVENT_DROP_POSITION:                                       return ev->drop.windowID;
    default:                                                            return 0;
    }
}

extern "C" int toolHostEvent(const SDL_Event* ev)
{
    SDL_WindowID id = eventWindow(ev);
    ImGuiToolWindow* w = id ? findWindow(id) : NULL;
    if (w == NULL) return 0;

    if (ev->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        imguiToolClose(w);
        return 1;
    }
    /* A menu goes with a click elsewhere, which the compositor tells as it hides it. */
    if (w->kind == KIND_MENU && (ev->type == SDL_EVENT_WINDOW_FOCUS_LOST || ev->type == SDL_EVENT_WINDOW_HIDDEN)) {
        w->closePending = true;
        return 1;
    }
    if (ev->type == SDL_EVENT_WINDOW_MOVED || ev->type == SDL_EVENT_WINDOW_RESIZED) {
        notePlacement(w);
    }
    if (w->kind == KIND_TOOL && ev->type == SDL_EVENT_MOUSE_WHEEL && (SDL_GetModState() & SDL_KMOD_CTRL) && !w->wheelTaken) {
        stepZoom(w, ev->wheel.y > 0 ? 1 : -1);
        return 1;
    }
    if (w->kind == KIND_TOOL && ev->type == SDL_EVENT_KEY_DOWN && (ev->key.mod & SDL_KMOD_CTRL)) {
        switch (ev->key.key) {
        case SDLK_PLUS: case SDLK_EQUALS: case SDLK_KP_PLUS: stepZoom(w, 1);  return 1;
        case SDLK_MINUS: case SDLK_KP_MINUS:                 stepZoom(w, -1); return 1;
        case SDLK_0: case SDLK_KP_0:                         stepZoom(w, 0);  return 1;
        default: break;
        }
    }
    ImGuiContext* prev = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(w->ctx);
    ImGui_ImplSDL3_ProcessEvent(ev);
    ImGui::SetCurrentContext(prev);
    if (ev->type == SDL_EVENT_WINDOW_EXPOSED || ev->type == SDL_EVENT_WINDOW_RESIZED) renderFrame(w);
    return 1;
}

extern "C" void toolHostFrame(void)
{
    if (windows == NULL) return;
    Uint64 now = SDL_GetTicks();
    if (now - lastFrame < FRAME_MIN_MS) return;
    lastFrame = now;
    /* Drawing may open popups and close windows: the list is walked again for each. */
    std::vector<ImGuiToolWindow*> now_open;
    for (ImGuiToolWindow* w = windows; w; w = w->next) now_open.push_back(w);
    for (ImGuiToolWindow* w : now_open) {
        for (ImGuiToolWindow* x = windows; x; x = x->next) {
            if (x == w) {
                renderFrame(w);
                break;
            }
        }
    }
    for (bool again = true; again; ) {
        again = false;
        for (ImGuiToolWindow* w = windows; w; w = w->next) {
            if (w->closePending) {
                destroyWindow(w);
                again = true;
                break;
            }
        }
    }
    std::vector<std::function<void()>> run;
    run.swap(deferred);
    for (auto& fn : run) fn();
}

extern "C" int toolHostAnyOpen(void)
{
    return windows != NULL;
}

extern "C" void toolHostStart(void)
{
    /* The deck opens again if it was open when the program quit. */
    Properties* p = propGetGlobalProperties();
    if (p != NULL && p->controlDeck.open) controlDeckShow();
}

extern "C" void toolHostShutdown(void)
{
    controlDeckAppExit();
    imguiToolCloseAll();
}

extern "C" void toolHostSetModalQuery(int (*query)(void))
{
    modalQuery = query;
}

extern "C" void toolHostToggleControlDeck(void)
{
    if (controlDeckIsOpen()) controlDeckClose();
    else controlDeckShow();
}

extern "C" int toolHostControlDeckOpen(void)
{
    return controlDeckIsOpen();
}

extern "C" void toolHostShowDetailedMixer(void)
{
    detailedMixerShow();
}

extern "C" void toolHostShowVdpViewer(void)
{
    vdpViewerShow();
}

extern "C" void toolHostSnapshot(const char* path)
{
    snprintf(pendingSnap, sizeof(pendingSnap), "%s", path);
}

extern "C" void toolHostTestClick(float x, float y)
{
    ImGuiToolWindow* w = windows;
    while (w && w->kind == KIND_TIP) w = w->next;     /* a menu, else a tool */
    if (w == NULL) return;
    SDL_Event ev;
    SDL_zero(ev);
    SDL_WindowID id = SDL_GetWindowID(w->window);
    ev.type = SDL_EVENT_MOUSE_MOTION;
    ev.motion.windowID = id;
    ev.motion.x = x;
    ev.motion.y = y;
    SDL_PushEvent(&ev);
    SDL_zero(ev);
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.windowID = id;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.down = true;
    ev.button.clicks = 1;
    ev.button.x = x;
    ev.button.y = y;
    SDL_PushEvent(&ev);
    ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
    ev.button.down = false;
    SDL_PushEvent(&ev);
}

extern "C" void toolHostSetMainWindow(SDL_Window* window)
{
    mainWindow = window;
}

SDL_Renderer* toolHostRenderer(ImGuiToolWindow* w)
{
    return w ? w->renderer : NULL;
}
