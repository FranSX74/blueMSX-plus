/*****************************************************************************
** blueMSX+ native port - video input
**
** What Win32VideoIn.cpp does with Media Foundation, done with Video4Linux2:
** the picture of a webcam or a capture card for the NMS 8280's digitizer and
** superimpose, and for the Sony HBI-V1. A thread captures the device and keeps
** the newest frame as ARGB1555; archVideoInBufferGet hands the emulator a
** copy cropped to its aspect and scaled to the size it asks for.
**
** Sources: index 0 is none, 1 a test pattern (colour bars, nothing to plug
** in), then the capture devices. Frames come as YUYV, UYVY, RGB24, BGR24 or GREY,
** or as MJPEG when the FFmpeg libraries are there. A video file or a stream
** can be fed in through v4l2loopback.
**
** The chosen source is kept in videoIn.inputName: "pattern", or the device's
** /dev/v4l/by-id link (the same camera after replugging), or its /dev/videoN.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ArchVideoIn.h"
#include "FrameBuffer.h"
#include "Properties.h"
#include "Platform.h"
#include "PlatformInternal.h"
#include "PlatformPaths.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* FreeBSD has it from the v4l_compat package, for webcamd; without it, only
** the test pattern. */
#if (defined(__linux__) || defined(__FreeBSD__)) && __has_include(<linux/videodev2.h>)
#include <linux/videodev2.h>
#define HAVE_V4L2 1
#endif

#ifdef BLUEMSX_HAVE_FFMPEG
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#endif

#define MAX_DEVICES 16
#define PATTERN_ID  "pattern"

typedef struct {
    char path[PLATFORM_PATH_MAX];   /* what is opened and kept */
    char name[128];
} Device;

/* GUI thread: the list and the choice. */
static Device   devices[MAX_DEVICES];
static int      deviceCount;
static time_t   listedAt;
static int      active;             /* 0 none, 1 pattern, 2.. devices[active - 2] */
static int      disabled;
static char     activeId[PLATFORM_PATH_MAX];

/* The newest frame, shared with the emulation thread. */
static pthread_mutex_t frameLock = PTHREAD_MUTEX_INITIALIZER;
static UInt16*  front;
static int      frontW, frontH;
static int      haveFrame;
static int      sourceOn;           /* a source is chosen; read by the emulation thread */
static UInt16*  scaled;
static int      scaledW, scaledH;

/* The capture thread. */
static pthread_t captureThread;
static int      threadRunning;
static int      wakePipe[2] = { -1, -1 };
static char     threadPath[PLATFORM_PATH_MAX];
static UInt16*  back;
static int      backW, backH;

/* ---- Frames --------------------------------------------------------------- */

static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* BT.601, limited range, as Win32VideoIn.cpp. */
static UInt16 yuvPixel(int y, int u, int v)
{
    int c = y - 16, d = u - 128, e = v - 128;
    return (UInt16)videoGetColor(clamp8((298 * c + 409 * e + 128) >> 8),
                                 clamp8((298 * c - 100 * d - 208 * e + 128) >> 8),
                                 clamp8((298 * c + 516 * d + 128) >> 8));
}

static int backSize(int w, int h)
{
    if (w != backW || h != backH || back == NULL) {
        UInt16* grown = realloc(back, sizeof(UInt16) * (size_t)w * (size_t)h);
        if (grown == NULL) return 0;
        back = grown;
        backW = w;
        backH = h;
    }
    return 1;
}

/* The back frame becomes the one the emulator sees. */
static void publish(void)
{
    UInt16* t;
    int     tw, th;

    pthread_mutex_lock(&frameLock);
    t = front; tw = frontW; th = frontH;
    front = back; frontW = backW; frontH = backH;
    back = t; backW = tw; backH = th;
    haveFrame = 1;
    pthread_mutex_unlock(&frameLock);
}

static void dropFrame(void)
{
    pthread_mutex_lock(&frameLock);
    haveFrame = 0;
    pthread_mutex_unlock(&frameLock);
}

/* 75 % colour bars over a grey ramp and a black and white strip, 720x576. */
static void makePattern(void)
{
    static const UInt8 bars[8][3] = {
        { 191, 191, 191 }, { 191, 191, 0 }, { 0, 191, 191 }, { 0, 191, 0 },
        { 191, 0, 191 },   { 191, 0, 0 },   { 0, 0, 191 },   { 0, 0, 0 }
    };
    const int w = 720, h = 576;
    int x, y;

    if (!backSize(w, h)) return;
    for (y = 0; y < h; y++) {
        UInt16* row = back + (size_t)y * w;
        for (x = 0; x < w; x++) {
            if (y < h * 2 / 3) {
                const UInt8* c = bars[x * 8 / w];
                row[x] = (UInt16)videoGetColor(c[0], c[1], c[2]);
            }
            else if (y < h * 5 / 6) {
                int g = x * 255 / (w - 1);
                row[x] = (UInt16)videoGetColor(g, g, g);
            }
            else {
                int g = (x / (w / 8)) & 1 ? 255 : 0;
                row[x] = (UInt16)videoGetColor(g, g, g);
            }
        }
    }
    publish();
}

#ifdef HAVE_V4L2

/* ---- Devices -------------------------------------------------------------- */

static int xioctl(int fd, unsigned long request, void* arg)
{
    int r;
    do r = ioctl(fd, request, arg); while (r < 0 && errno == EINTR);
    return r;
}

/* Only the nodes that capture pictures; a camera's metadata node does not. */
static int captureNode(const char* path, char* name, int nameSize)
{
    struct v4l2_capability cap;
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    int ok = 0;

    if (fd < 0) return 0;
    if (xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
        UInt32 caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
        ok = (caps & V4L2_CAP_VIDEO_CAPTURE) && (caps & V4L2_CAP_STREAMING);
        if (ok && name) snprintf(name, nameSize, "%s", (const char*)cap.card);
    }
    close(fd);
    return ok;
}

/* The /dev/v4l/by-id link to node, if there is one. */
static void stableName(const char* node, char* out, int outSize)
{
    DIR* dir = opendir("/dev/v4l/by-id");
    struct dirent* e;
    char real[PATH_MAX];

    snprintf(out, outSize, "%s", node);
    if (dir == NULL) return;
    while ((e = readdir(dir)) != NULL) {
        char link[PLATFORM_PATH_MAX];
        if (e->d_name[0] == '.') continue;
        snprintf(link, sizeof(link), "/dev/v4l/by-id/%s", e->d_name);
        if (realpath(link, real) && strcmp(real, node) == 0) {
            snprintf(out, outSize, "%s", link);
            break;
        }
    }
    closedir(dir);
}

static int compareDevices(const void* a, const void* b)
{
    return strcmp(((const Device*)a)->name, ((const Device*)b)->name);
}

static void listDevices(void)
{
    DIR* dir = opendir("/dev");
    struct dirent* e;
    Device found[MAX_DEVICES];
    char   nodes[MAX_DEVICES][64];
    int    count = 0, i, j;

    if (dir == NULL) {
        deviceCount = 0;
        return;
    }
    while ((e = readdir(dir)) != NULL && count < MAX_DEVICES) {
        if (strncmp(e->d_name, "video", 5) != 0 || e->d_name[5] < '0' || e->d_name[5] > '9') continue;
        snprintf(nodes[count], sizeof(nodes[count]), "/dev/%.56s", e->d_name);
        if (!captureNode(nodes[count], found[count].name, sizeof(found[count].name))) continue;
        stableName(nodes[count], found[count].path, sizeof(found[count].path));
        count++;
    }
    closedir(dir);
    qsort(found, (size_t)count, sizeof(Device), compareDevices);

    /* Two cameras of the same model: tell them apart by node. */
    for (i = 0; i < count; i++) {
        for (j = 0; j < count; j++) {
            if (i != j && strcmp(found[i].name, found[j].name) == 0) {
                char real[PATH_MAX];
                char named[128];
                const char* node = realpath(found[i].path, real) ? real : found[i].path;
                snprintf(named, sizeof(named), "%.100s (%s)", found[i].name, strrchr(node, '/') + 1);
                snprintf(found[i].name, sizeof(found[i].name), "%s", named);
                break;
            }
        }
    }
    memcpy(devices, found, sizeof(Device) * (size_t)count);
    deviceCount = count;
}

/* ---- Capture -------------------------------------------------------------- */

typedef struct {
    void*  start;
    size_t length;
} MappedBuffer;

#define BUFFERS 4

static void convertPacked(const UInt8* src, int stride, int w, int h, UInt32 fourcc)
{
    int x, y;

    if (!backSize(w, h)) return;
    for (y = 0; y < h; y++) {
        const UInt8* s = src + (size_t)y * stride;
        UInt16* d = back + (size_t)y * w;
        switch (fourcc) {
        case V4L2_PIX_FMT_YUYV:
            for (x = 0; x + 1 < w; x += 2, s += 4) {
                d[x]     = yuvPixel(s[0], s[1], s[3]);
                d[x + 1] = yuvPixel(s[2], s[1], s[3]);
            }
            break;
        case V4L2_PIX_FMT_UYVY:
            for (x = 0; x + 1 < w; x += 2, s += 4) {
                d[x]     = yuvPixel(s[1], s[0], s[2]);
                d[x + 1] = yuvPixel(s[3], s[0], s[2]);
            }
            break;
        case V4L2_PIX_FMT_RGB24:
            for (x = 0; x < w; x++, s += 3) d[x] = (UInt16)videoGetColor(s[0], s[1], s[2]);
            break;
        case V4L2_PIX_FMT_BGR24:
            for (x = 0; x < w; x++, s += 3) d[x] = (UInt16)videoGetColor(s[2], s[1], s[0]);
            break;
        case V4L2_PIX_FMT_GREY:     /* infrared cameras */
            for (x = 0; x < w; x++) d[x] = (UInt16)videoGetColor(s[x], s[x], s[x]);
            break;
        }
    }
    publish();
}

#ifdef BLUEMSX_HAVE_FFMPEG
typedef struct {
    AVCodecContext*    codec;
    AVPacket*          packet;
    AVFrame*           frame;
    struct SwsContext* sws;
} Jpeg;

static int jpegOpen(Jpeg* j)
{
    const AVCodec* c = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    memset(j, 0, sizeof(*j));
    if (c == NULL || (j->codec = avcodec_alloc_context3(c)) == NULL) return 0;
    if (avcodec_open2(j->codec, c, NULL) < 0) return 0;
    j->packet = av_packet_alloc();
    j->frame = av_frame_alloc();
    return j->packet && j->frame;
}

static void jpegClose(Jpeg* j)
{
    sws_freeContext(j->sws);
    av_frame_free(&j->frame);
    av_packet_free(&j->packet);
    avcodec_free_context(&j->codec);
}

static void convertJpeg(Jpeg* j, const UInt8* data, size_t size)
{
    UInt8* planes[1];
    int    strides[1];

    j->packet->data = (UInt8*)data;
    j->packet->size = (int)size;
    if (avcodec_send_packet(j->codec, j->packet) < 0) return;
    if (avcodec_receive_frame(j->codec, j->frame) < 0) return;
    if (!backSize(j->frame->width, j->frame->height)) return;
    /* RGB555LE is ARGB1555 with the top bit clear. */
    j->sws = sws_getCachedContext(j->sws, j->frame->width, j->frame->height, j->frame->format,
                                  backW, backH, AV_PIX_FMT_RGB555LE, SWS_POINT, NULL, NULL, NULL);
    if (j->sws == NULL) return;
    planes[0] = (UInt8*)back;
    strides[0] = backW * 2;
    sws_scale(j->sws, (const UInt8* const*)j->frame->data, j->frame->linesize, 0, backH, planes, strides);
    publish();
}
#endif

static void captureFailed(const char* what)
{
    char text[PLATFORM_PATH_MAX + 160];
    snprintf(text, sizeof(text), "Video input %s: %s (%s)", threadPath, what, strerror(errno));
    platformFrontendMessage(FRONTEND_MESSAGE_WARNING, text);
}

/* The first of these the device offers, at the size nearest PAL's. */
static int chooseFormat(int fd, struct v4l2_format* fmt)
{
    static const UInt32 wanted[] = {
        V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_UYVY,
#ifdef BLUEMSX_HAVE_FFMPEG
        V4L2_PIX_FMT_MJPEG,
#endif
        V4L2_PIX_FMT_RGB24, V4L2_PIX_FMT_BGR24, V4L2_PIX_FMT_GREY
    };
    int k;

    for (k = 0; k < (int)(sizeof(wanted) / sizeof(wanted[0])); k++) {
        struct v4l2_fmtdesc d;
        int offered = 0;

        memset(&d, 0, sizeof(d));
        d.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        for (d.index = 0; xioctl(fd, VIDIOC_ENUM_FMT, &d) == 0; d.index++) {
            if (d.pixelformat == wanted[k]) offered = 1;
        }
        if (!offered) continue;

        memset(fmt, 0, sizeof(*fmt));
        fmt->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt->fmt.pix.width = 720;
        fmt->fmt.pix.height = 576;
        fmt->fmt.pix.pixelformat = wanted[k];
        fmt->fmt.pix.field = V4L2_FIELD_ANY;
        if (xioctl(fd, VIDIOC_S_FMT, fmt) == 0 && fmt->fmt.pix.pixelformat == wanted[k]) {
            return 1;
        }
    }
    return 0;
}

static void* captureLoop(void* arg)
{
    MappedBuffer bufs[BUFFERS];
    struct v4l2_requestbuffers req;
    struct v4l2_format fmt;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    int    fd, n = 0, i, streaming = 0;
#ifdef BLUEMSX_HAVE_FFMPEG
    Jpeg   jpeg;
    int    jpegReady = 0;
#endif

    (void)arg;
    memset(bufs, 0, sizeof(bufs));
    fd = open(threadPath, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        captureFailed(errno == EACCES ? "no permission (is the user in the video group?)" : "could not open it");
        return NULL;
    }
    if (!chooseFormat(fd, &fmt)) {
        errno = ENOTSUP;
        captureFailed("offers no picture format blueMSX+ reads");
        goto done;
    }
#ifdef BLUEMSX_HAVE_FFMPEG
    if (fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_MJPEG) {
        jpegReady = jpegOpen(&jpeg);
        if (!jpegReady) {
            errno = ENOTSUP;
            captureFailed("could not start the MJPEG decoder");
            goto done;
        }
    }
#endif

    memset(&req, 0, sizeof(req));
    req.count = BUFFERS;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        captureFailed("could not get capture buffers");
        goto done;
    }
    for (n = 0; n < (int)req.count && n < BUFFERS; n++) {
        struct v4l2_buffer b;
        memset(&b, 0, sizeof(b));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = n;
        if (xioctl(fd, VIDIOC_QUERYBUF, &b) < 0) break;
        bufs[n].length = b.length;
        bufs[n].start = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
        if (bufs[n].start == MAP_FAILED) { bufs[n].start = NULL; break; }
        if (xioctl(fd, VIDIOC_QBUF, &b) < 0) { n++; break; }
    }
    if (n < 2 || xioctl(fd, VIDIOC_STREAMON, &type) < 0) {
        captureFailed("could not start capturing");
        goto done;
    }
    streaming = 1;

    for (;;) {
        struct pollfd fds[2] = { { fd, POLLIN, 0 }, { wakePipe[0], POLLIN, 0 } };
        struct v4l2_buffer b;
        int r = poll(fds, 2, 2000);

        if (r < 0 && errno == EINTR) continue;
        if (r < 0 || fds[1].revents) break;
        if (r == 0) continue;                   /* no signal on a capture card: keep waiting */
        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            errno = ENODEV;
            captureFailed("went away");
            break;
        }
        memset(&b, 0, sizeof(b));
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd, VIDIOC_DQBUF, &b) < 0) {
            if (errno == EAGAIN) continue;
            captureFailed("stopped sending pictures");
            break;
        }
        if (b.index < (UInt32)n && !(b.flags & V4L2_BUF_FLAG_ERROR)) {
            const UInt8* data = (const UInt8*)bufs[b.index].start;
#ifdef BLUEMSX_HAVE_FFMPEG
            if (jpegReady) convertJpeg(&jpeg, data, b.bytesused);
            else
#endif
            convertPacked(data, (int)fmt.fmt.pix.bytesperline, (int)fmt.fmt.pix.width,
                          (int)fmt.fmt.pix.height, fmt.fmt.pix.pixelformat);
        }
        xioctl(fd, VIDIOC_QBUF, &b);
    }

done:
    if (streaming) xioctl(fd, VIDIOC_STREAMOFF, &type);
    for (i = 0; i < BUFFERS; i++) {
        if (bufs[i].start) munmap(bufs[i].start, bufs[i].length);
    }
#ifdef BLUEMSX_HAVE_FFMPEG
    if (jpegReady) jpegClose(&jpeg);
#endif
    close(fd);
    dropFrame();
    return NULL;
}

#else   /* no V4L2 */

static void listDevices(void) { deviceCount = 0; }
static void* captureLoop(void* arg) { (void)arg; return NULL; }

#endif

/* ---- Choosing ------------------------------------------------------------- */

static void stopCapture(void)
{
    if (threadRunning) {
        UInt8 b = 1;
        while (write(wakePipe[1], &b, 1) < 0 && errno == EINTR) {}
        pthread_join(captureThread, NULL);
        threadRunning = 0;
    }
    if (wakePipe[0] >= 0) { close(wakePipe[0]); wakePipe[0] = -1; }
    if (wakePipe[1] >= 0) { close(wakePipe[1]); wakePipe[1] = -1; }
    dropFrame();
}

static void startCapture(const char* path)
{
    snprintf(threadPath, sizeof(threadPath), "%s", path);
    if (pipe(wakePipe) != 0) return;
    fcntl(wakePipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(wakePipe[1], F_SETFD, FD_CLOEXEC);
    if (pthread_create(&captureThread, NULL, captureLoop, NULL) == 0) {
        threadRunning = 1;
    }
}

static void refreshList(int force)
{
    time_t now = time(NULL);
    if (!force && deviceCount >= 0 && now - listedAt < 2) return;
    listedAt = now;
    listDevices();
    /* Keep pointing at the same device if the list moved. */
    if (active >= 2) {
        int i;
        active = 0;
        for (i = 0; i < deviceCount; i++) {
            if (strcmp(devices[i].path, activeId) == 0) active = i + 2;
        }
        if (active == 0) {
            stopCapture();
            activeId[0] = 0;
            pthread_mutex_lock(&frameLock);
            sourceOn = 0;
            pthread_mutex_unlock(&frameLock);
        }
    }
}

void platformVideoInSelect(int index)
{
    if (disabled) return;
    refreshList(0);
    if (index < 0 || index >= 2 + deviceCount) index = 0;
    if (index == active && threadRunning == (index >= 2)) return;

    stopCapture();
    active = index;
    activeId[0] = 0;
    if (index == 1) {
        snprintf(activeId, sizeof(activeId), "%s", PATTERN_ID);
        makePattern();
    }
    else if (index >= 2) {
        snprintf(activeId, sizeof(activeId), "%s", devices[index - 2].path);
        startCapture(activeId);
    }
    pthread_mutex_lock(&frameLock);
    sourceOn = index != 0;
    pthread_mutex_unlock(&frameLock);

    snprintf(platformGetProperties()->videoIn.inputName,
             sizeof(platformGetProperties()->videoIn.inputName), "%s", activeId);
    platformGetProperties()->videoIn.inputIndex = index;
}

int platformVideoInCount(void)
{
    if (disabled) return 1;
    refreshList(0);
    return 2 + deviceCount;
}

/* NULL for none and the pattern: the frontend names those in its language. */
const char* platformVideoInName(int index)
{
    if (index < 2 || index >= 2 + deviceCount) return NULL;
    return devices[index - 2].name;
}

int platformVideoInActive(void)
{
    return active;
}

void platformVideoInInit(void)
{
    Properties* p = platformGetProperties();
    int i;

    disabled = p->videoIn.disabled;
    deviceCount = -1;
    if (disabled) return;
    refreshList(1);
    if (strcmp(p->videoIn.inputName, PATTERN_ID) == 0) {
        platformVideoInSelect(1);
        return;
    }
    for (i = 0; p->videoIn.inputName[0] && i < deviceCount; i++) {
        if (strcmp(devices[i].path, p->videoIn.inputName) == 0) {
            platformVideoInSelect(i + 2);
            return;
        }
    }
    /* Not plugged in now: keep the choice for next time. */
}

void platformVideoInShutdown(void)
{
    stopCapture();
    pthread_mutex_lock(&frameLock);
    sourceOn = 0;
    free(front); front = NULL;
    free(scaled); scaled = NULL;
    frontW = frontH = scaledW = scaledH = 0;
    pthread_mutex_unlock(&frameLock);
    free(back); back = NULL;
    backW = backH = 0;
}

/* ---- The emulator's side -------------------------------------------------- */

int archVideoInIsVideoConnected(void)
{
    int on;
    pthread_mutex_lock(&frameLock);
    on = sourceOn && haveFrame;
    pthread_mutex_unlock(&frameLock);
    return on;
}

/* As Win32VideoIn.cpp: crop to the asked aspect around the centre, then nearest neighbour. */
UInt16* archVideoInBufferGet(int width, int height)
{
    UInt16* out = NULL;
    int cropW, cropH, offX = 0, offY = 0, x, y;

    if (width <= 0 || height <= 0) return NULL;
    pthread_mutex_lock(&frameLock);
    if (!sourceOn || !haveFrame || front == NULL) goto done;

    if (width != scaledW || height != scaledH || scaled == NULL) {
        UInt16* grown = realloc(scaled, sizeof(UInt16) * (size_t)width * (size_t)height);
        if (grown == NULL) goto done;
        scaled = grown;
        scaledW = width;
        scaledH = height;
    }
    cropW = frontW;
    cropH = frontH;
    if ((long long)frontW * height > (long long)frontH * width) {
        cropW = (int)((long long)frontH * width / height);
        if (cropW < 1) cropW = 1;
        offX = (frontW - cropW) / 2;
    }
    else {
        cropH = (int)((long long)frontW * height / width);
        if (cropH < 1) cropH = 1;
        offY = (frontH - cropH) / 2;
    }
    for (y = 0; y < height; y++) {
        const UInt16* s = front + (size_t)(offY + (int)((long long)y * cropH / height)) * frontW;
        UInt16* d = scaled + (size_t)y * width;
        for (x = 0; x < width; x++) {
            d[x] = s[offX + (int)((long long)x * cropW / width)];
        }
    }
    out = scaled;
done:
    pthread_mutex_unlock(&frameLock);
    return out;
}
