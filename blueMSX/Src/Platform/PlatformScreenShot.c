/*****************************************************************************
**
** blueMSX+ platform layer: screenshots (PNG and BMP), as the Windows build
** takes them: the view frame rendered at zoom 1 (save state thumbnails) or
** 2, with no scanlines or saturation, and written to the screenshot folder,
** a chosen file or a buffer.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
******************************************************************************
*/
#include "Platform.h"
#include "PlatformInternal.h"
#include "PlatformPaths.h"
#include "ArchNotifications.h"
#include "ArchFile.h"
#include "FrameBuffer.h"
#include "VideoRender.h"
#include "Properties.h"
#include "FileHistory.h"
#include "Language.h"
#include "Crc32Calc.h"
#include "ziphelper.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A renderer of its own, so a capture from the agent's thread never changes
** the one the window draws with. */
static Video*     captureVideo;
static SDL_Mutex* captureLock;

static void put32(UInt8* p, UInt32 v)
{
    p[0] = (UInt8)(v >> 24); p[1] = (UInt8)(v >> 16); p[2] = (UInt8)(v >> 8); p[3] = (UInt8)v;
}

static int pngChunk(UInt8* dest, const char* type, const void* data, int length)
{
    put32(dest, (UInt32)length);
    memcpy(dest + 4, type, 4);
    if (length > 0) memcpy(dest + 8, data, (size_t)length);
    put32(dest + 8 + length, calcCrc32(dest + 4, length + 4));
    return length + 12;
}

static void* encodePng(const UInt32* src, int srcPitch, int width, int height, int* size)
{
    static const UInt8 signature[] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    static const char  software[]  = "Software\0blueMSX";
    int    rawSize = (3 * width + 1) * height;
    UInt8* raw = (UInt8*)malloc((size_t)rawSize);
    UInt8* dst = raw;
    unsigned long packedSize = 0;
    UInt8* packed;
    UInt8* png;
    UInt8  header[13];
    int    pngSize = 0;
    int    x, y;

    if (raw == NULL) return NULL;
    for (y = 0; y < height; y++, src += srcPitch) {
        *dst++ = 0;     /* filter: none */
        for (x = 0; x < width; x++) {
            *dst++ = (UInt8)(src[x] >> 16);
            *dst++ = (UInt8)(src[x] >> 8);
            *dst++ = (UInt8)src[x];
        }
    }
    packed = (UInt8*)zipCompress(raw, rawSize, &packedSize);
    free(raw);
    if (packed == NULL) return NULL;

    png = (UInt8*)malloc(packedSize + 200);
    if (png == NULL) {
        free(packed);
        return NULL;
    }
    put32(header, (UInt32)width);
    put32(header + 4, (UInt32)height);
    header[8] = 8;      /* bit depth */
    header[9] = 2;      /* RGB */
    header[10] = header[11] = header[12] = 0;

    memcpy(png, signature, sizeof(signature));
    pngSize = sizeof(signature);
    pngSize += pngChunk(png + pngSize, "IHDR", header, sizeof(header));
    pngSize += pngChunk(png + pngSize, "IDAT", packed, (int)packedSize);
    pngSize += pngChunk(png + pngSize, "tEXt", software, sizeof(software) - 1);
    pngSize += pngChunk(png + pngSize, "IEND", NULL, 0);
    free(packed);
    *size = pngSize;
    return png;
}

static void put32le(UInt8* p, UInt32 v)
{
    p[0] = (UInt8)v; p[1] = (UInt8)(v >> 8); p[2] = (UInt8)(v >> 16); p[3] = (UInt8)(v >> 24);
}

/* Bottom-up 24-bit BMP, as save state thumbnails have always been stored. */
static void* encodeBmp(const UInt32* src, int srcPitch, int width, int height, int* size)
{
    int    rowSize = 3 * width;
    int    total = 54 + rowSize * height;
    UInt8* bmp = (UInt8*)calloc(1, (size_t)total);
    UInt8* dst;
    int    x, y;

    if (bmp == NULL) return NULL;
    bmp[0] = 'B'; bmp[1] = 'M';
    put32le(bmp + 2, (UInt32)total);
    put32le(bmp + 10, 54);
    put32le(bmp + 14, 40);
    put32le(bmp + 18, (UInt32)width);
    put32le(bmp + 22, (UInt32)height);
    bmp[26] = 1;        /* planes */
    bmp[28] = 24;       /* bits per pixel */
    put32le(bmp + 34, (UInt32)(rowSize * height));

    dst = bmp + 54;
    for (y = height - 1; y >= 0; y--) {
        const UInt32* row = src + y * srcPitch;
        for (x = 0; x < width; x++) {
            *dst++ = (UInt8)row[x];
            *dst++ = (UInt8)(row[x] >> 8);
            *dst++ = (UInt8)(row[x] >> 16);
        }
    }
    *size = total;
    return bmp;
}

/* The view frame as an encoded image, or NULL when there is none yet. */
static void* capture(int large, int png, int* size)
{
    Properties*  properties = platformGetProperties();
    int          zoom = large ? 2 : 1;
    int          pitch = PLATFORM_SCREEN_WIDTH * zoom;
    UInt32*      pixels;
    FrameBuffer* frameBuffer;
    void*        image = NULL;
    int          width;

    *size = 0;
    if (properties == NULL) return NULL;
    if (captureLock == NULL) captureLock = SDL_CreateMutex();

    SDL_LockMutex(captureLock);
    frameBuffer = frameBufferGetViewFrame();
    if (frameBuffer == NULL || frameBuffer->maxWidth <= 0 || frameBuffer->lines <= 0) {
        SDL_UnlockMutex(captureLock);
        return NULL;
    }
    if (captureVideo == NULL) {
        captureVideo = videoCreate();
    }
    videoSetColors(captureVideo, properties->video.saturation, properties->video.brightness,
                   properties->video.contrast, properties->video.gamma);
    videoSetPalMode(captureVideo, VIDEO_PAL_FAST);
    videoSetScanLines(captureVideo, 0, 0);
    videoSetColorSaturation(captureVideo, 0, 0);

    pixels = (UInt32*)calloc((size_t)(pitch * PLATFORM_SCREEN_HEIGHT * zoom), sizeof(UInt32));
    if (pixels != NULL) {
        videoRender(captureVideo, frameBuffer, 32, zoom, pixels, 0, pitch * (int)sizeof(UInt32), 0);
        width = frameBuffer->maxWidth * zoom;
        if (width > pitch) width = pitch;
        image = png ? encodePng(pixels, pitch, width, PLATFORM_SCREEN_HEIGHT * zoom, size)
                    : encodeBmp(pixels, pitch, width, PLATFORM_SCREEN_HEIGHT * zoom, size);
        free(pixels);
    }
    SDL_UnlockMutex(captureLock);
    return image;
}

static int writeImage(const char* path, int large, int png)
{
    int    size;
    void*  image = capture(large, png, &size);
    FILE*  file;
    size_t written = 0;

    if (image == NULL) return 0;
    file = fopen(path, "wb");
    if (file != NULL) {
        written = fwrite(image, 1, (size_t)size, file);
        if (fclose(file) != 0) written = 0;
    }
    free(image);
    return written == (size_t)size;
}

static const char* screenshotDir(char* out)
{
    Properties* properties = platformGetProperties();

    if (properties->capture.screenshotDir[0]) {
        return properties->capture.screenshotDir;
    }
    platformPathJoin(out, PLATFORM_PATH_MAX, platformPaths()->configDir, "Screenshots");
    platformMakeDirs(out);
    return out;
}

static void saveAndTell(const char* path, int png)
{
    Properties* properties = platformGetProperties();
    char        text[PLATFORM_PATH_MAX + 64];

    if (!writeImage(path, 1, png)) {
        snprintf(text, sizeof(text), "Could not write %s", path);
        platformFrontendMessage(FRONTEND_MESSAGE_WARNING, text);
        return;
    }
    if (properties->capture.showCompletionToast) {
        snprintf(text, sizeof(text), "Screenshot saved: %s", path);
        platformFrontendMessage(FRONTEND_MESSAGE_INFO, text);
    }
}

/* Offers the save dialog with the next free automatic name; NULL when cancelled. */
static const char* askPath(void)
{
    Properties* properties = platformGetProperties();
    char        dirBuf[PLATFORM_PATH_MAX];
    const char* dir = screenshotDir(dirBuf);
    const char* autoName = generateSaveFilename(properties, (char*)dir, "", ".png", 4);
    const char* base = strrchr(autoName, '/');

    return archFilenameGetSaveCapture(properties, langDlgSaveCaptureScreenshot(), dir,
                                      base ? base + 1 : autoName, ".png", "PNG Image");
}

void* archScreenCapture(ScreenCaptureType type, int* bitmapSize, int onlyBmp)
{
    Properties* properties = platformGetProperties();
    int         png = onlyBmp ? 0 : properties->settings.usePngScreenshots;
    int         size = 0;
    void*       image = NULL;

    switch (type) {
    case SC_NORMAL: {
        char        dirBuf[PLATFORM_PATH_MAX];
        const char* path;

        if (properties->capture.screenshotPromptFilename) {
            path = askPath();
            if (path == NULL) break;
            png = 1;
        }
        else {
            path = generateSaveFilename(properties, (char*)screenshotDir(dirBuf), "",
                                        (char*)(png ? ".png" : ".bmp"), 4);
        }
        saveAndTell(path, png);
        break;
    }
    case SC_SMALL:
        image = capture(0, png, &size);
        break;
    case SC_LARGE:
        image = capture(1, png, &size);
        break;
    }
    if (bitmapSize != NULL) *bitmapSize = size;
    return image;
}

void archScreenCaptureAs(void)
{
    const char* path = askPath();

    if (path != NULL) saveAndTell(path, 1);
}

int archScreenCaptureToFile(ScreenCaptureType type, const char* fname)
{
    const char* dot;

    if (fname == NULL || fname[0] == 0) return 0;
    dot = strrchr(fname, '.');
    return writeImage(fname, type != SC_SMALL, !(dot && strcasecmp(dot, ".bmp") == 0));
}
