/*****************************************************************************
** blueMSX+ native port - ImGuiDynamicTexture over SDL
**
** Windows has one D3D11 device for every tool window; here each window has
** its own renderer, so a texture is remade when another window draws it.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include <SDL3/SDL.h>
#include "ImGuiTexture.h"
#include "ImGuiHost.h"

SDL_Renderer* toolHostRenderer(ImGuiToolWindow* w);
extern "C" void toolHostGlEnter(void);
extern "C" void toolHostGlLeave(void);

void ImGuiDynamicTexture::release()
{
    if (tex) {
        toolHostGlEnter();
        SDL_DestroyTexture(tex);
        toolHostGlLeave();
    }
    tex = nullptr;
    owner = nullptr;
    w = h = 0;
    generation = 0;
}

ImTextureID ImGuiDynamicTexture::id() const
{
    if (tex == nullptr || owner != toolHostRenderer(imguiHostCurrentWindow())) return (ImTextureID)0;
    return (ImTextureID)(intptr_t)tex;
}

bool ImGuiDynamicTexture::update(const uint32_t* rgba, int width, int height)
{
    SDL_Renderer* renderer = toolHostRenderer(imguiHostCurrentWindow());
    if (renderer == nullptr || rgba == nullptr || width <= 0 || height <= 0) return false;
    if (tex && (width != w || height != h || owner != renderer)) release();
    if (tex == nullptr) {
        /* R, G, B, A in memory, as DXGI_FORMAT_R8G8B8A8_UNORM. */
        tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, width, height);
        if (tex == nullptr) return false;
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        owner = renderer;
        w = width;
        h = height;
    }
    return SDL_UpdateTexture(tex, NULL, rgba, width * 4);
}
