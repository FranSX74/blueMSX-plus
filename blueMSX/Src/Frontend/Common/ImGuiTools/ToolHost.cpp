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

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

extern "C" {
#include "Properties.h"
#include "Platform.h"
#include "Language.h"
}

#include <math.h>
#include <stdio.h>
#include <string.h>

#define FRAME_MIN_MS 16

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
    float           dpiScale;
    float           zoom;
    float           appliedZoom;
    ImFont*         fonts[UI_FONT_COUNT];
    float           fontEm[UI_FONT_COUNT];
    bool            inFrame;
    bool            closePending;
    bool            wheelTaken;
    bool            wheelTakenNext;
    ImGuiToolWindow* next;
};

static ImGuiToolWindow* windows;
static ImGuiToolWindow* drawing;
static Uint64           lastFrame;
static char             pendingSnap[1024];     /* the test harness's "toolsnap" */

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
    NULL
};
static const char* const cjkFonts[] = {
    "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/local/share/fonts/noto/NotoSansCJK-Regular.ttc",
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

/* Body first, the context's default. No icon font: the tools draw their
** own glyphs without one. */
static void loadFonts(ImGuiToolWindow* w)
{
    bool cjk = needsCjk();
    w->fonts[UI_FONT_BODY]   = addFont(bodyFonts, cjk);
    w->fonts[UI_FONT_STRONG] = addFont(strongFonts, cjk);
    w->fonts[UI_FONT_MONO]   = addFont(monoFonts, false);
    w->fonts[UI_FONT_ICON]   = NULL;
    for (int i = 0; i < UI_FONT_COUNT; i++) w->fontEm[i] = 1.0f;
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
        if (strcmp(w->id, id) == 0 && !w->closePending) return w;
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

static void destroyWindow(ImGuiToolWindow* w)
{
    ImGuiToolWindow** link = &windows;
    while (*link && *link != w) link = &(*link)->next;
    if (*link) *link = w->next;

    notePlacement(w);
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
    if (w->desc.closed) w->desc.closed(w->desc.ref);
    delete w;
}

static void renderFrame(ImGuiToolWindow* w)
{
    if (w->inFrame || w->closePending || (SDL_GetWindowFlags(w->window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN))) {
        return;
    }
    ImGuiContext* prev = ImGui::GetCurrentContext();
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
    ImGuiToolWindow* prevDrawing = drawing;
    drawing = w;
    if (w->desc.draw) w->desc.draw(w, w->desc.ref);
    drawing = prevDrawing;
    w->wheelTaken = w->wheelTakenNext;
    ImGui::SetCurrentContext(w->ctx);
    ImGui::End();
    ImGui::Render();

    const ImVec4 bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
    ImGuiIO& io = ImGui::GetIO();
    SDL_SetRenderScale(w->renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColorFloat(w->renderer, bg.x, bg.y, bg.z, 1.0f);
    SDL_RenderClear(w->renderer);
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), w->renderer);
    if (pendingSnap[0]) {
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
    /* Not OpenGL: QblueMSX's screen changes the current GL context behind
    ** SDL's back, and SDL's GL renderer would draw with the wrong one. */
    static const char* const drivers[] = { "vulkan", "gpu", "software" };
    w->window = SDL_CreateWindow(w->title, width, height, flags);
    for (size_t i = 0; w->window != NULL && w->renderer == NULL && i < SDL_arraysize(drivers); i++) {
        w->renderer = SDL_CreateRenderer(w->window, drivers[i]);
    }
    if (w->renderer == NULL) {
        fprintf(stderr, "blueMSX+: no window for %s: %s\n", desc->id, SDL_GetError());
        if (w->window) SDL_DestroyWindow(w->window);
        delete w;
        return NULL;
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
    ImGui_ImplSDL3_InitForSDLRenderer(w->window, w->renderer);
    ImGui_ImplSDLRenderer3_Init(w->renderer);
    applyDpi(w, windowScale(w->window));
    ImGui::SetCurrentContext(prev);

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

/* No tooltips outside the window: the caller shows ImGui's own. */
extern "C" int imguiToolTipOutside(const char*)
{
    return 0;
}

extern "C" void imguiToolHideTip(void)
{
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
    if (ev->type == SDL_EVENT_WINDOW_MOVED || ev->type == SDL_EVENT_WINDOW_RESIZED) {
        notePlacement(w);
    }
    if (ev->type == SDL_EVENT_MOUSE_WHEEL && (SDL_GetModState() & SDL_KMOD_CTRL) && !w->wheelTaken) {
        stepZoom(w, ev->wheel.y > 0 ? 1 : -1);
        return 1;
    }
    if (ev->type == SDL_EVENT_KEY_DOWN && (ev->key.mod & SDL_KMOD_CTRL)) {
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
    for (ImGuiToolWindow* w = windows; w; ) {
        ImGuiToolWindow* next = w->next;
        renderFrame(w);
        if (w->closePending) destroyWindow(w);
        w = next;
    }
}

extern "C" int toolHostAnyOpen(void)
{
    return windows != NULL;
}

extern "C" void toolHostShutdown(void)
{
    imguiToolCloseAll();
}

extern "C" void toolHostShowDetailedMixer(void)
{
    detailedMixerShow();
}

extern "C" void toolHostSnapshot(const char* path)
{
    snprintf(pendingSnap, sizeof(pendingSnap), "%s", path);
}

extern "C" void toolHostTestClick(float x, float y)
{
    if (windows == NULL) return;
    SDL_Event ev;
    SDL_zero(ev);
    SDL_WindowID id = SDL_GetWindowID(windows->window);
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
