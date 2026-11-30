/*****************************************************************************
** blueMSX+ - Platform layer: start up, shut down and display
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "Platform.h"
#include "MidiRecorder.h"
#include "PlatformInternal.h"
#include "PlatformShortcuts.h"

#include "Actions.h"
#include "ArchEvent.h"
#include "ArchFile.h"
#include "ArchGlob.h"
#include "ArchMenu.h"
#include "ArchNotifications.h"
#include "ArchSound.h"
#include "AudioMixer.h"
#include "Board.h"
#include "Casette.h"
#include "CommandLine.h"
#include "Debugger.h"
#include "Emulator.h"
#include "FileHistory.h"
#include "FrameBuffer.h"
#include "JoystickPort.h"
#include "Language.h"
#include "LaunchFile.h"
#include "Machine.h"
#include "MediaDb.h"
#include "MidiIO.h"
#include "PrinterIO.h"
#include "Properties.h"
#include "SlotManager.h"
#include "SysRomLocator.h"
#include "UartIO.h"
#include "VideoRender.h"
#include "YM2413.h"
#include "Switches.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void applyChipMidi(const Properties* p, const Properties* old);

#define CMDLINE_MAX 8192

static FrontendHooks hooks;
static Properties* properties = NULL;
static Video*      video = NULL;
static Mixer*      mixer = NULL;
static void*       displayAckEvent = NULL;
static SDL_AtomicInt pendingDisplay;
/* Sync to the host's vertical blank: the frame asked for, and its present. */
static SDL_Semaphore* presentedSem = NULL;
static SDL_AtomicInt  presentWanted;

const FrontendHooks* platformHooks(void)          { return &hooks; }
struct Properties* platformGetProperties(void)    { return properties; }
struct Video*      platformGetVideo(void)         { return video; }
struct Mixer*      platformGetMixer(void)         { return mixer; }

void platformFrontendMouseCapture(int capture)
{
    if (hooks.mouseCapture) hooks.mouseCapture(capture);
}

void platformFrontendMessage(FrontendMessageKind kind, const char* text)
{
    if (hooks.message) hooks.message(kind, text);
    else fprintf(stderr, "blueMSX+: %s\n", text);
}

/* ---- Directories ---------------------------------------------------------- */

/* A writable folder below the configuration directory, created if missing. */
static char* userDir(char* out, const char* name)
{
    platformPathJoin(out, PLATFORM_PATH_MAX, platformPaths()->configDir, name);
    platformMakeDirs(out);
    return out;
}

/* Shipped defaults are named "*.default" so that a new release never
** overwrites edited copies: each one is copied once, without the suffix. */
static void seedTemplates(const char* srcDir, const char* dstDir)
{
    char pattern[PLATFORM_PATH_MAX];
    ArchGlob* glob;
    int i;

    platformPathJoin(pattern, sizeof(pattern), srcDir, "*.default");
    glob = archGlob(pattern, ARCH_GLOB_FILES);
    if (glob == NULL) return;
    for (i = 0; i < glob->count; i++) {
        const char* base = strrchr(glob->pathVector[i], '/');
        char dst[PLATFORM_PATH_MAX];
        FILE* in;
        FILE* out;
        size_t len;

        base = base ? base + 1 : glob->pathVector[i];
        len = strlen(base) - strlen(".default");
        snprintf(dst, sizeof(dst), "%s/%.*s", dstDir, (int)len, base);
        if (len == 0 || platformIsFile(dst)) continue;
        in = fopen(glob->pathVector[i], "rb");
        out = in ? fopen(dst, "wb") : NULL;
        if (in && out) {
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
        }
        if (out) fclose(out);
        if (in) fclose(in);
    }
    archGlobFree(glob);
}

static void setupDirectories(void)
{
    const PlatformPaths* p = platformPaths();
    char dir[PLATFORM_PATH_MAX];
    char file[PLATFORM_PATH_MAX];
    int i;

    propertiesSetDirectory(p->configDir, p->configDir);

    /* Machines: the user's own tree first (writable, used by the machine
    ** editor), then the classic ~/.blueMSX one, then the shipped one. */
    machineSetDirectory(userDir(dir, "Machines"));
    if (p->legacyDir[0]) {
        sysRomAddMachineDir(platformPathJoin(dir, sizeof(dir), p->legacyDir, "Machines"));
    }
    if (p->dataDir[0]) {
        sysRomAddMachineDir(platformPathJoin(dir, sizeof(dir), p->dataDir, "Machines"));
    }

    /* System ROMs with any file name: the user's systemroms folders and
    ** openMSX's, matched by SHA1 or by name. */
    sysRomAddSearchDir(userDir(dir, "systemroms"));
    if (p->legacyDir[0]) {
        platformPathJoin(dir, sizeof(dir), p->legacyDir, "systemroms");
        if (platformIsDir(dir)) sysRomAddSearchDir(dir);
    }
    for (i = 0; i < 2; i++) {
        if (p->openMsxRomDirs[i][0]) sysRomAddSearchDir(p->openMsxRomDirs[i]);
    }
    sysRomSetCacheFile(platformPathJoin(file, sizeof(file), p->configDir, "sysromcache.txt"));

    /* Databases: a user copy wins over the shipped one. */
    platformPathJoin(dir, sizeof(dir), p->configDir, "Databases");
    if (!platformIsDir(dir) && p->dataDir[0]) {
        platformPathJoin(dir, sizeof(dir), p->dataDir, "Databases");
    }
    sysRomSetHashTable(platformPathJoin(file, sizeof(file), dir, "sysromsha1.txt"));
    mediaDbLoad(dir);
    mediaDbCreateRomdb();
    mediaDbCreateDiskdb();
    mediaDbCreateCasdb();

    actionSetAudioCaptureSetDirectory(userDir(dir, "Audio Capture"), "");
    actionSetVideoCaptureSetDirectory(userDir(dir, "Video Capture"), "");
    actionSetQuickSaveSetDirectory(userDir(dir, "QuickSave"), "");
    boardSetDirectory(userDir(dir, "SRAM"));
    tapeSetDirectory(userDir(dir, "Casinfo"), "");
    shortcutsSetDirectory(userDir(dir, "Shortcut Profiles"));
    {
        char keymaps[PLATFORM_PATH_MAX];     /* shortcuts keep dir itself */
        platformKeymapSetDirectory(userDir(keymaps, "Keyboard Config"));
    }
    if (p->dataDir[0]) {
        char src[PLATFORM_PATH_MAX];
        seedTemplates(platformPathJoin(src, sizeof(src), p->dataDir, "Shortcut Profiles"), dir);
    }
}

/* ---- Start and stop ------------------------------------------------------- */

/* The frontend draws scanlines itself (GPU), at the output resolution. */
static int gpuScanlines = 0;

static void buildCommandLine(int argc, char** argv, char* out, int outSize)
{
    int i;
    out[0] = 0;
    for (i = 1; i < argc; i++) {
        int quote = strchr(argv[i], ' ') != NULL && argv[i][0] != '"';
        size_t len = strlen(out);
        snprintf(out + len, outSize - len, "%s%s%s ", quote ? "\"" : "", argv[i], quote ? "\"" : "");
    }
}

/* The first of the desktop's preferred languages blueMSX has, else English. */
static int systemLanguage(void)
{
    static const struct { const char* code; const char* country; int lang; } map[] = {
        { "sv", NULL, EMU_LANG_SWEDISH },    { "ja", NULL, EMU_LANG_JAPANESE },
        { "pt", NULL, EMU_LANG_PORTUGUESE }, { "fr", NULL, EMU_LANG_FRENCH },
        { "nl", NULL, EMU_LANG_DUTCH },      { "es", NULL, EMU_LANG_SPANISH },
        { "it", NULL, EMU_LANG_ITALIAN },    { "fi", NULL, EMU_LANG_FINNISH },
        { "ko", NULL, EMU_LANG_KOREAN },     { "de", NULL, EMU_LANG_GERMAN },
        { "pl", NULL, EMU_LANG_POLISH },     { "ru", NULL, EMU_LANG_RUSSIAN },
        { "ca", NULL, EMU_LANG_CATALAN },    { "zh", "TW", EMU_LANG_CHINESETRAD },
        { "zh", "HK", EMU_LANG_CHINESETRAD },{ "zh", NULL, EMU_LANG_CHINESESIMP },
        { "en", NULL, EMU_LANG_ENGLISH },
    };
    int count = 0;
    int lang = EMU_LANG_ENGLISH;
    SDL_Locale** locales = SDL_GetPreferredLocales(&count);
    int i, j;

    for (i = 0; locales != NULL && i < count; i++) {
        for (j = 0; j < (int)(sizeof(map) / sizeof(map[0])); j++) {
            if (strcmp(locales[i]->language, map[j].code) != 0) continue;
            if (map[j].country != NULL &&
                (locales[i]->country == NULL || strcmp(locales[i]->country, map[j].country) != 0)) continue;
            lang = map[j].lang;
            goto found;
        }
    }
found:
    SDL_free(locales);
    return lang;
}

int platformInit(int argc, char** argv, const FrontendHooks* frontendHooks)
{
    static char cmdLine[CMDLINE_MAX];
    int resetProperties;
    int i;

    memset(&hooks, 0, sizeof(hooks));
    if (frontendHooks != NULL) hooks = *frontendHooks;
    SDL_SetAtomicInt(&pendingDisplay, 0);

    buildCommandLine(argc, argv, cmdLine, sizeof(cmdLine));

    if (emuCheckHelpArgument(cmdLine)) {
        static char help[16384];
        emuCommandLineGetHelpText(help, sizeof(help));
        for (i = 0; help[i]; i++) if (help[i] != '\r') fputc(help[i], stdout);
        return 1;
    }

    if (platformPathsInit(argc > 0 ? argv[0] : NULL) != 0) {
        return -1;
    }
    setupDirectories();

    resetProperties = emuCheckResetArgument(cmdLine);
    /* As on Windows: a new configuration syncs to the PC vblank, and starts in
    ** the desktop's language. */
    properties = propCreate(resetProperties, systemLanguage(), P_KBD_EUROPEAN, 1, "");
    if (resetProperties == 2) {
        propDestroy(properties);
        properties = NULL;
        return 1;
    }

    /* Sync on the MSX refresh, or to the host's vertical blank: the other
    ** Windows modes (auto, none, asynchronous) have no frontend here, and
    ** take the default. */
    if (properties->emulation.syncMethod != P_EMU_SYNCFRAMES) {
        properties->emulation.syncMethod = P_EMU_SYNCTOVBLANK;
    }

    if (cmdLine[0] && !emuCheckSettingArguments(properties, cmdLine)) {
        platformFrontendMessage(FRONTEND_MESSAGE_ERROR, emuCommandLineGetError());
        return -1;
    }

    video = videoCreate();
    videoSetColors(video, properties->video.saturation, properties->video.brightness,
                   properties->video.contrast, properties->video.gamma);
    videoSetScanLines(video, properties->video.scanlinesEnable, properties->video.scanlinesPct);
    videoSetColorSaturation(video, properties->video.colorSaturationEnable,
                            properties->video.colorSaturationWidth);

    displayAckEvent = archEventCreate(0);
    presentedSem = SDL_CreateSemaphore(0);
    SDL_SetAtomicInt(&presentWanted, 0);
    platformInputInit();

    /* Before anything can pause or run the machine, as Win32 does. */
    emulatorCreateLocks();
    debuggerCreateLocks();
    dbgMarkGuiThread();
    platformControlInit();

    mixer = mixerCreate();
    emulatorInit(properties, mixer);
    actionInit(video, properties, mixer);
    platformControlStart();
    langInit();
    tapeSetReadOnly(properties->cassette.readOnly);
    langSetLanguage(properties->language);

    joystickPortSetType(0, properties->joy1.typeId);
    joystickPortSetType(1, properties->joy2.typeId);

    printerIoSetType(properties->ports.Lpt.type, properties->ports.Lpt.fileName);
    uartIoSetType(properties->ports.Com.type, properties->ports.Com.fileName);
    midiIoSetMidiOutType(properties->sound.MidiOut.type, properties->sound.MidiOut.fileName);
    midiIoSetMidiInType(properties->sound.MidiIn.type, properties->sound.MidiIn.fileName);
    ykIoSetMidiInType(properties->sound.YkIn.type, properties->sound.YkIn.fileName);
    platformMidiSetMt32ToGm(properties->sound.MidiOut.mt32ToGm);
    platformMidiSetChannelFilter(properties->sound.YkIn.channel);
    applyChipMidi(properties, NULL);
    platformVideoInInit();

    emulatorRestartSound();

    for (i = 0; i < MIXER_CHANNEL_TYPE_COUNT; i++) {
        mixerSetChannelTypeVolume(mixer, i, properties->sound.mixerChannel[i].volume);
        mixerSetChannelTypePan(mixer, i, properties->sound.mixerChannel[i].pan);
        mixerEnableChannelType(mixer, i, properties->sound.mixerChannel[i].enable);
    }
    mixerSetMasterVolume(mixer, properties->sound.masterVolume);
    mixerEnableMaster(mixer, properties->sound.masterEnable);

    videoUpdateAll(video, properties);
    platformShortcutsLoad(properties->emulation.shortcutProfile);
    mediaDbSetDefaultRomType(properties->cartridge.defaultType);

    for (i = 0; i < PROP_MAX_CARTS; i++) {
        if (properties->media.carts[i].fileName[0]) {
            insertCartridge(properties, i, properties->media.carts[i].fileName,
                            properties->media.carts[i].fileNameInZip,
                            properties->media.carts[i].type, -1);
        }
        updateExtendedRomName(i, properties->media.carts[i].fileName,
                              properties->media.carts[i].fileNameInZip);
    }
    for (i = 0; i < PROP_MAX_DISKS; i++) {
        if (properties->media.disks[i].fileName[0]) {
            insertDiskette(properties, i, properties->media.disks[i].fileName,
                           properties->media.disks[i].fileNameInZip, -1);
        }
        updateExtendedDiskName(i, properties->media.disks[i].fileName,
                               properties->media.disks[i].fileNameInZip);
    }
    for (i = 0; i < PROP_MAX_TAPES; i++) {
        if (properties->media.tapes[i].fileName[0]) {
            insertCassette(properties, i, properties->media.tapes[i].fileName,
                           properties->media.tapes[i].fileNameInZip, 0);
        }
        updateExtendedCasName(i, properties->media.tapes[i].fileName,
                              properties->media.tapes[i].fileNameInZip);
    }

    {
        Machine* machine = machineCreate(properties->emulation.machineName);
        if (machine != NULL) {
            boardSetMachine(machine);
            machineDestroy(machine);
        }
    }
    boardSetFdcTimingEnable(properties->emulation.enableFdcTiming);
    boardSetY8950Enable(properties->sound.chip.enableY8950);
    boardSetYm2413Enable(properties->sound.chip.enableYM2413);
    boardSetMoonsoundEnable(properties->sound.chip.enableMoonsound);
    boardSetVideoAutodetect(properties->video.detectActiveMonitor);

    i = emuTryStartWithArguments(properties, cmdLine, NULL);
    if (i < 0) {
        char msg[1024];
        snprintf(msg, sizeof(msg), "Command line: %s", emuCommandLineGetError());
        platformFrontendMessage(FRONTEND_MESSAGE_ERROR, msg);
        return -1;
    }
    if (i == 0) {
        emulatorStart(NULL);
    }
    return 0;
}

/* ---- Settings changed by a frontend dialog -------------------------------- */

static int soundNeedsRestart(const Properties* a, const Properties* b)
{
    return a->sound.bufSize              != b->sound.bufSize
        || a->sound.chip.enableY8950     != b->sound.chip.enableY8950
        || a->sound.chip.enableYM2413    != b->sound.chip.enableYM2413
        || a->sound.chip.enableMoonsound != b->sound.chip.enableMoonsound
        || a->sound.stereo               != b->sound.stereo;
}

void platformSaveProperties(void)
{
    if (properties != NULL) propSave(properties);
}

/* The sound chips as live MIDI (MidiRecorder), and the volumes of their
** voices. Called with the emulator suspended. */
static void applyChipMidi(const Properties* p, const Properties* old)
{
    midiRecSetVolume(MIDIREC_PSG, p->sound.ChipMidi.volumePsg);
    midiRecSetVolume(MIDIREC_SCC, p->sound.ChipMidi.volumeScc);
    midiRecSetVolume(MIDIREC_OPLL, p->sound.ChipMidi.volumeMsxMusic);
    midiRecLiveSetClock(p->sound.ChipMidi.clock);
    if (p->sound.ChipMidi.type != P_MIDI_HOST || p->sound.ChipMidi.name[0] == 0) {
        midiRecLiveStop();
        platformMidiTapClose();
        return;
    }
    if (old == NULL || old->sound.ChipMidi.type != P_MIDI_HOST ||
        strcmp(old->sound.ChipMidi.name, p->sound.ChipMidi.name) != 0 || !midiRecLiveIsOn()) {
        midiRecLiveStop();
        if (!platformMidiTapOpen(p->sound.ChipMidi.name)) return;
    }
    midiRecLiveStart(platformMidiTapSend, p->sound.ChipMidi.clean,
                     p->capture.midiArpeggioChords);
}

static void applyMidi(Properties* p, const Properties* old)
{
    if (p->sound.MidiOut.type != old->sound.MidiOut.type ||
        strcmp(p->sound.MidiOut.name, old->sound.MidiOut.name) != 0 ||
        strcmp(p->sound.MidiOut.fileName, old->sound.MidiOut.fileName) != 0) {
        midiIoSetMidiOutType(p->sound.MidiOut.type, p->sound.MidiOut.fileName);
    }
    if (p->sound.MidiIn.type != old->sound.MidiIn.type ||
        strcmp(p->sound.MidiIn.name, old->sound.MidiIn.name) != 0 ||
        strcmp(p->sound.MidiIn.fileName, old->sound.MidiIn.fileName) != 0) {
        midiIoSetMidiInType(p->sound.MidiIn.type, p->sound.MidiIn.fileName);
    }
    if (p->sound.YkIn.type != old->sound.YkIn.type ||
        strcmp(p->sound.YkIn.name, old->sound.YkIn.name) != 0 ||
        strcmp(p->sound.YkIn.fileName, old->sound.YkIn.fileName) != 0) {
        ykIoSetMidiInType(p->sound.YkIn.type, p->sound.YkIn.fileName);
    }
    if (p->sound.MidiOut.mt32ToGm != old->sound.MidiOut.mt32ToGm) {
        platformMidiSetMt32ToGm(p->sound.MidiOut.mt32ToGm);
    }
    if (p->sound.YkIn.channel != old->sound.YkIn.channel) {
        platformMidiSetChannelFilter(p->sound.YkIn.channel);
    }
}

void platformApplyProperties(const Properties* old)
{
    Properties* p = properties;
    int i;

    if (p == NULL || old == NULL) return;

    /* An explicit change makes command line values permanent. */
    emuCommandLineDropOverrides();

    videoSetColors(video, p->video.saturation, p->video.brightness,
                   p->video.contrast, p->video.gamma);
    videoSetScanLines(video, p->video.scanlinesEnable, p->video.scanlinesPct);
    videoSetColorSaturation(video, p->video.colorSaturationEnable,
                            p->video.colorSaturationWidth);
    videoUpdateAll(video, p);
    mediaDbSetDefaultRomType(p->cartridge.defaultType);

    /* The host printer is written from the emulator thread: pause while it
    ** is torn down and made again. */
    if (p->ports.Lpt.type != old->ports.Lpt.type ||
        strcmp(p->ports.Lpt.fileName, old->ports.Lpt.fileName) != 0 ||
        (p->ports.Lpt.type == P_LPT_HOST &&
         (p->ports.Lpt.emulation != old->ports.Lpt.emulation ||
          strcmp(p->ports.Lpt.name, old->ports.Lpt.name) != 0 ||
          strcmp(p->ports.Lpt.portName, old->ports.Lpt.portName) != 0))) {
        int running = emulatorGetState() == EMU_RUNNING;
        if (running) emulatorSuspend();
        printerIoSetType(p->ports.Lpt.type, p->ports.Lpt.fileName);
        if (running) emulatorResume();
    }
    if (p->ports.Com.type != old->ports.Com.type ||
        strcmp(p->ports.Com.fileName, old->ports.Com.fileName) != 0 ||
        (p->ports.Com.type == P_COM_HOST && strcmp(p->ports.Com.portName, old->ports.Com.portName) != 0)) {
        int running = emulatorGetState() == EMU_RUNNING;
        if (running) emulatorSuspend();
        uartIoSetType(p->ports.Com.type, p->ports.Com.fileName);
        if (running) emulatorResume();
    }
    if (strcmp(p->ports.Eth.hostIf, old->ports.Eth.hostIf) != 0 ||
        strcmp(p->ports.Eth.hostFwd, old->ports.Eth.hostFwd) != 0 ||
        p->ports.Eth.disabled != old->ports.Eth.disabled) {
        int running = emulatorGetState() == EMU_RUNNING;
        if (running) emulatorSuspend();
        platformEthRestart();
        if (running) emulatorResume();
    }
    /* Reopening a MIDI device under the emulator thread would free the
    ** handle it is transmitting through: pause around the change. */
    if (memcmp(&p->sound.MidiIn, &old->sound.MidiIn, sizeof(p->sound.MidiIn)) != 0 ||
        memcmp(&p->sound.MidiOut, &old->sound.MidiOut, sizeof(p->sound.MidiOut)) != 0 ||
        memcmp(&p->sound.YkIn, &old->sound.YkIn, sizeof(p->sound.YkIn)) != 0) {
        int running = emulatorGetState() == EMU_RUNNING;
        if (running) emulatorSuspend();
        applyMidi(p, old);
        if (running) emulatorResume();
    }
    if (memcmp(&p->sound.ChipMidi, &old->sound.ChipMidi, sizeof(p->sound.ChipMidi)) != 0 ||
        p->capture.midiArpeggioChords != old->capture.midiArpeggioChords) {
        int running = emulatorGetState() == EMU_RUNNING;
        if (running) emulatorSuspend();
        applyChipMidi(p, old);
        if (running) emulatorResume();
    }

    boardSetFdcTimingEnable(p->emulation.enableFdcTiming);
    boardSetHddSdBoostEnable(p->emulation.enableHddSdBoost);
    boardSetCasBoostEnable(p->emulation.enableCasBoost);
    boardSetNoSpriteLimits(p->emulation.noSpriteLimits);
    boardSetVdpCmdSpeed(p->emulation.vdpCmdSpeed);
    boardSetVideoAutodetect(p->video.detectActiveMonitor);
    switchSetAudio(p->emulation.audioSwitch);
    switchSetFront(p->emulation.frontSwitch);
    switchSetPause(p->emulation.pauseSwitch);
    emulatorSetFrequency(p->emulation.speed, NULL);

    if (soundNeedsRestart(old, p)) {
        emulatorRestartSound();
    }
    if (old->sound.chip.enableY8950     != p->sound.chip.enableY8950 ||
        old->sound.chip.enableYM2413    != p->sound.chip.enableYM2413 ||
        old->sound.chip.enableMoonsound != p->sound.chip.enableMoonsound) {
        boardSetY8950Enable(p->sound.chip.enableY8950);
        boardSetYm2413Enable(p->sound.chip.enableYM2413);
        boardSetMoonsoundEnable(p->sound.chip.enableMoonsound);
    }

    /* OPLL analog filter: a preset overwrites the stored cutoffs, Custom keeps
    ** the slider value; the live YM2413 picks the change up at once. */
    if (old->sound.chip.ym2413AnalogFilterMode  != p->sound.chip.ym2413AnalogFilterMode ||
        old->sound.chip.ym2413AnalogFilterLpfHz != p->sound.chip.ym2413AnalogFilterLpfHz ||
        old->sound.chip.ym2413AnalogFilterHpfHz != p->sound.chip.ym2413AnalogFilterHpfHz) {
        int lpf = 0, hpf = 0;
        propertiesGetOpllFilterHz(p->sound.chip.ym2413AnalogFilterMode, &p->sound.chip, &lpf, &hpf);
        if (p->sound.chip.ym2413AnalogFilterMode != PROP_OPLL_FILTER_CUSTOM) {
            p->sound.chip.ym2413AnalogFilterLpfHz = lpf;
            p->sound.chip.ym2413AnalogFilterHpfHz = hpf;
        }
        ym2413AnalogFilterSet(lpf, hpf);
    }

    for (i = 0; i < MIXER_CHANNEL_TYPE_COUNT; i++) {
        mixerSetChannelTypeVolume(mixer, i, p->sound.mixerChannel[i].volume);
        mixerSetChannelTypePan(mixer, i, p->sound.mixerChannel[i].pan);
        mixerEnableChannelType(mixer, i, p->sound.mixerChannel[i].enable);
    }
    mixerSetMasterVolume(mixer, p->sound.masterVolume);
    mixerEnableMaster(mixer, p->sound.masterEnable);

    if (p->language != old->language) {
        langSetLanguage(p->language);
    }
    if (strcmp(p->emulation.shortcutProfile, old->emulation.shortcutProfile) != 0) {
        platformShortcutsLoad(p->emulation.shortcutProfile);
    }

    if (p->video.windowSize != old->video.windowSize ||
        p->video.horizontalStretch != old->video.horizontalStretch ||
        p->video.verticalStretch != old->video.verticalStretch) {
        archUpdateWindow();
    }
    archUpdateMenu(0);
}

int platformConfirmQuit(void)
{
    if (!actionDirAnyPending()) {
        return 1;
    }
    emulatorSuspend();
    if (!actionDirWriteBack(-1)) {
        emulatorResume();
        return 0;
    }
    /* The directories are written and let go; the MSX must not go on with them. */
    emulatorStop();
    return 1;
}

void platformShutdown(void)
{
    if (properties == NULL) {
        return;
    }
    /* First, so no agent request runs against what follows. */
    platformControlShutdown();
    archRecordVideoStop();      /* finish the MP4 before the mixer goes */
    emulatorStop();
    emulatorExit();
    midiRecStop(NULL);          /* a MIDI capture still going is written */
    midiRecLiveStop();
    platformMidiShutdown();
    platformVideoInShutdown();

    /* Wake a frame wait that may still be pending. */
    if (displayAckEvent != NULL) archEventSet(displayAckEvent);
    if (presentedSem != NULL) SDL_SignalSemaphore(presentedSem);

    propSave(properties);
    platformShortcutsFree();
    platformInputShutdown();
    archSoundDestroy();
    videoDestroy(video);
    mixerDestroy(mixer);
    propDestroy(properties);
    archEventDestroy(displayAckEvent);
    SDL_DestroySemaphore(presentedSem);
    presentedSem = NULL;
    properties = NULL;
    video = NULL;
    mixer = NULL;
    displayAckEvent = NULL;
}

/* ---- Display -------------------------------------------------------------- */

static int lastMaxWidth = PLATFORM_SCREEN_WIDTH;
static int lastInterlaced = 0;

int platformRenderFrame(void* dst, int pitch, int zoom)
{
    FrameBuffer* frameBuffer;
    int borderWidth;

    frameBuffer = frameBufferFlipViewFrame(properties->emulation.syncMethod == P_EMU_SYNCTOVBLANKASYNC);
    if (frameBuffer == NULL) {
        frameBuffer = frameBufferGetWhiteNoiseFrame();
    }

    /* Menu actions reset the renderer from the properties: with GPU
    ** scanlines the software ones stay off. */
    if (gpuScanlines) {
        videoSetScanLines(video, 0, properties->video.scanlinesPct);
    }

    /* videoRender takes the unzoomed border in bytes and clears it itself. */
    lastMaxWidth = frameBuffer->maxWidth;
    lastInterlaced = frameBuffer->interlace != INTERLACE_NONE || frameBuffer->interlaceRaster;
    borderWidth = (PLATFORM_SCREEN_WIDTH - frameBuffer->maxWidth) / 2;
    zoom = videoRender(video, frameBuffer, 32, zoom, dst,
                       borderWidth > 0 ? borderWidth * 4 : 0, pitch, -1);
    if (platformRecorderActive() && !platformRecorderPostRender()) {
        platformRecorderAddFrame(dst, PLATFORM_SCREEN_WIDTH * zoom, PLATFORM_SCREEN_HEIGHT * zoom,
                                 pitch, PLATFORM_PIXELS_BGRA);
    }
    return zoom;
}

void platformScreenSourceRect(int zoom, int* x, int* y, int* w, int* h)
{
    int border = 0;
    int crop = 0;

    if (properties != NULL && properties->video.horizontalStretch &&
        lastMaxWidth > 0 && lastMaxWidth < PLATFORM_SCREEN_WIDTH) {
        border = (PLATFORM_SCREEN_WIDTH - lastMaxWidth) / 2;
    }
    if (properties != NULL && properties->video.verticalStretch) {
        crop = 7;
    }
    *x = border * zoom;
    *y = crop * zoom;
    *w = (PLATFORM_SCREEN_WIDTH - 2 * border) * zoom;
    *h = (PLATFORM_SCREEN_HEIGHT - 2 * crop) * zoom;
}

int platformLastFrameInterlaced(void)
{
    return lastInterlaced;
}

void platformSetGpuScanlines(int on)
{
    gpuScanlines = on ? 1 : 0;
    if (video != NULL && properties != NULL) {
        videoSetScanLines(video, properties->video.scanlinesEnable && !gpuScanlines,
                          properties->video.scanlinesPct);
    }
}

void platformDisplayDone(void)
{
    SDL_AddAtomicInt(&pendingDisplay, -1);
    archEventSet(displayAckEvent);
}

void platformDisplayPresented(void)
{
    if (SDL_CompareAndSwapAtomicInt(&presentWanted, 1, 0)) {
        SDL_SignalSemaphore(presentedSem);
    }
}

/* As Windows does: a present that misses the timeout is left pending and the
** emulation runs on its own timer until it comes, so a stalled present (a
** hidden window the compositor stops drawing) freezes the screen but not the
** emulation or the sound. */
#define PRESENT_TIMEOUT_MS  50      /* below the 100 ms Emulator.c discards */
#define PRESENT_GIVE_UP_MS  5000    /* a lost present */

static int requestPresentAndWait(void)
{
    static int    pending = 0;
    static Uint64 pendingSince;

    if (hooks.displayUpdate == NULL) {
        return 0;
    }
    if (pending) {
        if (!SDL_TryWaitSemaphore(presentedSem) && SDL_GetTicks() - pendingSince < PRESENT_GIVE_UP_MS) {
            return 0;
        }
        pending = 0;
        SDL_SetAtomicInt(&presentWanted, 0);
    }
    while (SDL_TryWaitSemaphore(presentedSem)) {}
    SDL_SetAtomicInt(&presentWanted, 1);
    SDL_AddAtomicInt(&pendingDisplay, 1);
    hooks.displayUpdate();
    if (!SDL_WaitSemaphoreTimeout(presentedSem, PRESENT_TIMEOUT_MS)) {
        pending = 1;
        pendingSince = SDL_GetTicks();
        return 0;
    }
    return 1;
}

int archUpdateEmuDisplay(int synchronous)
{
    platformTrainerFrame();
    /* A replay rendering to video takes the frames itself. */
    if (platformReplayRendering()) {
        return 1;
    }
    /* Each slice of the emulation shows its frame at the next vertical blank
    ** and waits for it: the host's refresh paces the emulator. */
    if (synchronous == P_EMU_SYNCTOVBLANK) {
        return requestPresentAndWait();
    }
    if (SDL_GetAtomicInt(&pendingDisplay) > 1 || hooks.displayUpdate == NULL) {
        return 1;
    }
    SDL_AddAtomicInt(&pendingDisplay, 1);
    hooks.displayUpdate();

    if (properties != NULL && properties->emulation.syncMethod == P_EMU_SYNCFRAMES) {
        archEventWait(displayAckEvent, 500);
    }
    return 1;
}

void archUpdateEmuDisplayConfig(void) {}
void archPumpEmuDisplay(void) {}
int  archGetFramesPerSecond(void) { return 60; }

void archUpdateWindow(void)
{
    if (hooks.windowUpdate) hooks.windowUpdate();
}

void archVideoOutputChange(void)
{
    if (hooks.windowUpdate) hooks.windowUpdate();
}

/* ---- Tools > Load Memory ---------------------------------------------------- */

int platformLoadMemory(const char* path, int address, char* err, int errLen)
{
    FILE* f;
    int   written = 0;
    int   ch;
    int   suspended = 0;

    if (emulatorGetState() == EMU_STOPPED) {
        snprintf(err, errLen, "%s", "The machine is not running.");
        return -1;
    }
    if (address < 0 || address > 0xffff) {
        snprintf(err, errLen, "%s", "The address must be between 0000 and FFFF.");
        return -1;
    }
    f = fopen(path, "rb");
    if (f == NULL) {
        snprintf(err, errLen, "Could not open %s.", path);
        return -1;
    }
    if (emulatorGetState() == EMU_RUNNING) {
        emulatorSuspend();
        suspended = 1;
    }
    while (address + written <= 0xffff && (ch = fgetc(f)) != EOF) {
        slotWrite(NULL, (UInt16)(address + written), (UInt8)ch);
        written++;
    }
    if (suspended) emulatorResume();
    fclose(f);
    return written;
}
