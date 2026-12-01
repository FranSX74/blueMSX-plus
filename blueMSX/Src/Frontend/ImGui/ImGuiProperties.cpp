/*****************************************************************************
** blueMSX+ - Dear ImGui frontend: properties
**
** Changes apply as they are made, as in openMSX; settings are saved when the
** window closes. Labels come from the blueMSX language tables.
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "ImGuiApp.h"
#include "FrontendText.h"
#include "FrontendMidi.h"
#include "FrontendPorts.h"

extern "C" {
#include "PlatformShortcuts.h"
#include "Actions.h"
#include "ArrayList.h"
#include "Emulator.h"
#include "FileHistory.h"
#include "Language.h"
#include "Machine.h"
#include "MidiRecorder.h"
#include "PrinterIO.h"
}

#include "imgui.h"
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace app {

static bool open;
static int  requestedTab = -1;
static std::vector<std::string> machines;
static std::unique_ptr<Properties> before;

void openProperties(int page)
{
    open = true;
    switch (page) {
    case PROP_EMULATION:                  requestedTab = 0; break;
    /* blueMSX opens its Video page as PROP_PERFORMANCE and the effects
    ** as PROP_VIDEO; both live on the Video tab here. */
    case PROP_VIDEO: case PROP_D3D:
    case PROP_PERFORMANCE:                requestedTab = 1; break;
    case PROP_SOUND:                      requestedTab = 2; break;
    case PROP_PORTS: case PROP_MIDI:      requestedTab = 3; break;
    default:                              requestedTab = 4; break;
    }
    machines.clear();
    ArrayList* list = arrayListCreate();
    machineFillAvailable(list, 1);
    for (int i = 0; i < arrayListGetSize(list); i++) {
        machines.push_back((const char*)arrayListGetObject(list, i));
    }
    arrayListDestroy(list);
}

/* ---- Small widgets -------------------------------------------------------- */

static bool check(const char* label, int* value)
{
    bool v = *value != 0;
    if (!ImGui::Checkbox(label, &v)) return false;
    *value = v;
    return true;
}

static bool combo(const char* label, int* value, const char* const* items, int count)
{
    int v = *value;
    if (v < 0 || v >= count) v = 0;
    if (!ImGui::Combo(label, &v, items, count)) return false;
    *value = v;
    return true;
}

static void heading(const char* text)
{
    ImGui::Spacing();
    ImGui::SeparatorText(text);
}

static bool tab(const char* label, int index)
{
    ImGuiTabItemFlags flags = requestedTab == index ? ImGuiTabItemFlags_SetSelected : 0;
    return ImGui::BeginTabItem(label, NULL, flags);
}

static void hint(const char* text)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 25);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

/* ---- Pages ---------------------------------------------------------------- */

static void pageEmulation(Properties* p)
{
    heading(langPropEmuGeneralGB());
    if (ImGui::BeginCombo(langPropEmuFamilyText(), p->emulation.machineName)) {
        for (const auto& m : machines) {
            if (ImGui::Selectable(m.c_str(), m == p->emulation.machineName)) {
                snprintf(p->emulation.machineName, sizeof(p->emulation.machineName), "%s", m.c_str());
            }
        }
        ImGui::EndCombo();
    }
    if (emulatorGetState() != EMU_STOPPED) {
        ImGui::SameLine();
        if (ImGui::SmallButton(langMenuRunHardReset())) defer([]() { actionEmuResetHard(); });
        hint(tx("The machine changes on the next hard reset."));
    }

    heading(langPropEmuSpeedGB());
    {
        int hz = emulatorLogFrequencyToHz(p->emulation.speed);
        char text[64];
        snprintf(text, sizeof(text), "%d.%03d MHz (%d%%%%)", hz / 1000000, (hz / 1000) % 1000, hz * 10 / 357954);
        ImGui::SliderInt(langPropEmuSpeedText(), &p->emulation.speed, 0, 100, text);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) p->emulation.speed = 50;
    }
    ImGui::SliderInt(langPropEmuVdpCmdSpeedText(), &p->emulation.vdpCmdSpeed, 0, 100, "%d%%");
    const char* vdpFreq[] = { langPropVideoFreqAuto(), "50 Hz", "60 Hz" };
    combo(langPropVideoFreqText(), &p->emulation.vdpSyncMode, vdpFreq, 3);

    heading(langPropEmuBoostText());
    check(langPropEmuFdcTiming(), &p->emulation.enableFdcTiming);
    check(langPropEmuHddSdBoost(), &p->emulation.enableHddSdBoost);
    check(langPropEmuCasBoost(), &p->emulation.enableCasBoost);
    check(langPropEmuNoSpriteLimits(), &p->emulation.noSpriteLimits);
    check(langPropEmuReversePlay(), &p->emulation.reverseEnable);

    heading(langPropEmuFrontSwitchGB());
    check(langPropEmuFrontSwitch(), &p->emulation.frontSwitch);
    check(langPropEmuPauseSwitch(), &p->emulation.pauseSwitch);
    check(langPropEmuAudioSwitch(), &p->emulation.audioSwitch);

    heading(tx("Keyboard"));
    check(langShortcutEnableMsxKeyboardQuirk(), &p->keyboard.enableKeyboardQuirk);
    const char* mapping[] = { tx("By key position"), tx("Translate host characters") };
    combo(tx("Keyboard mapping:"), &p->keyboard.characterMapping, mapping, 2);
}

static void pageVideo(Properties* p)
{
    heading(langPropMonMonGB());
    const char* mon[] = { langEnumVideoMonColor(), langEnumVideoMonGrey(), langEnumVideoMonGreen(),
                          langEnumVideoMonAmber() };
    combo(langPropMonTypeText(), &p->video.monitorColor, mon, 4);
    const char* emu[] = { langEnumVideoEmuNone(), langEnumVideoEmuMonitor(), langEnumVideoEmuYc(),
                          langEnumVideoEmuYcBlur(), langEnumVideoEmuComp(), langEnumVideoEmuCompBlur(),
                          langEnumVideoEmuScale2x(), langEnumVideoEmuHq2x() };
    combo(langPropMonEmuText(), &p->video.monitorType, emu, 8);
    const char* skip[] = { langEnumVideoFrameskip0(), langEnumVideoFrameskip1(), langEnumVideoFrameskip2(),
                           langEnumVideoFrameskip3(), langEnumVideoFrameskip4(), langEnumVideoFrameskip5() };
    combo(langPropPerfFrameSkipText(), &p->video.frameSkip, skip, 6);
    const char* sync[] = { langEnumEmuSync1ms(), langEnumEmuSyncVblank() };
    int vblank = p->emulation.syncMethod == P_EMU_SYNCTOVBLANK;
    if (combo(langPropPerfSyncModeText(), &vblank, sync, 2)) {
        p->emulation.syncMethod = vblank ? P_EMU_SYNCTOVBLANK : P_EMU_SYNCFRAMES;
    }

    heading(langPropMonEffectsGB());
    check(langPropMonHorizStretch(), &p->video.horizontalStretch);
    check(langPropMonVertStretch(), &p->video.verticalStretch);
    check(langPropMonDeInterlace(), &p->video.deInterlace);
    check(langPropMonBlendFrames(), &p->video.blendFrames);
    check(langPropMonScanlines(), &p->video.scanlinesEnable);
    if (p->video.scanlinesEnable) {
        ImGui::Indent();
        ImGui::SliderInt(langPropMonScanlinesDepth(), &p->video.scanlinesPct, 0, 100, "%d%%");
        ImGui::Unindent();
    }
    check(langPropMonColorGhosting(), &p->video.colorSaturationEnable);
    if (p->video.colorSaturationEnable) {
        ImGui::Indent();
        ImGui::SliderInt("##ghost", &p->video.colorSaturationWidth, 0, 4);
        ImGui::Unindent();
    }

    heading(langPropVideo());
    struct { const char* label; int* value; } sliders[] = {
        { langPropMonBrightness(), &p->video.brightness }, { langPropMonContrast(), &p->video.contrast },
        { langPropMonSaturation(), &p->video.saturation }, { langPropMonGamma(), &p->video.gamma },
    };
    for (auto& s : sliders) {
        ImGui::SliderInt(s.label, s.value, 0, 200);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) *s.value = 100;
    }
    ImGui::TextDisabled(tx("Right click a slider to reset it."));
}

static void pageSound(Properties* p)
{
    static const int bufSizes[] = { 5, 10, 15, 25, 50, 75, 100, 150, 200 };
    static const char* const bufLabels[] = { "5 ms", "10 ms", "15 ms", "25 ms", "50 ms", "75 ms",
                                             "100 ms", "150 ms", "200 ms" };
    bool stopped = emulatorGetState() == EMU_STOPPED;

    heading(langPropPerfAudioDrvGB());
    int idx = 0;
    while (idx < 8 && p->sound.bufSize > bufSizes[idx]) idx++;
    if (ImGui::Combo(langPropPerfAudioBufSzText(), &idx, bufLabels, 9)) p->sound.bufSize = bufSizes[idx];
    check(tx("Stereo"), &p->sound.stereo);
    check("##master", &p->sound.masterEnable);
    ImGui::SameLine();
    ImGui::SliderInt(tx("Master"), &p->sound.masterVolume, 0, 100);
    if (ImGui::Button(langMenuToolsMixer())) defer([]() { actionToolsShowMixer(); });

    heading(langPropSndChipEmuGB());
    ImGui::BeginDisabled(!stopped);
    check(langPropSndMsxMusic(), &p->sound.chip.enableYM2413);
    check(langPropSndMsxAudio(), &p->sound.chip.enableY8950);
    check(langPropSndMoonsound(), &p->sound.chip.enableMoonsound);
    ImGui::EndDisabled();
    if (!stopped) ImGui::TextDisabled("%s", langPropSoundChipsHint());

    heading(langPropSoundChipsActive());
    /* Same labels as the Win32 dialog, indexed by PROP_YM2413_BACKEND_*. */
    const char* const ym[] = { "openMSX", tx("original blueMSX"), "emu2413", "Nuked OPLL" };
    const char* const y8950[] = { tx("original blueMSX"), "emu8950", "openMSX" };
    int ya = p->sound.chip.ym2413BackendActive, yb = p->sound.chip.y8950BackendActive;
    ImGui::Text("MSX-MUSIC: %s", ya >= 0 && ya < 4 ? ym[ya] : "?");
    ImGui::SameLine();
    if (ImGui::SmallButton(">##ym")) defer([]() { actionYm2413BackendCycle(); });
    ImGui::Text("MSX-AUDIO: %s", yb >= 0 && yb < 3 ? y8950[yb] : "?");
    ImGui::SameLine();
    if (ImGui::SmallButton(">##y8950")) defer([]() { actionY8950BackendCycle(); });

    const char* filters[] = { langEnumOpllFilterOff(), langEnumOpllFilterBright(), langEnumOpllFilterClear(),
                              langEnumOpllFilterStandard(), langEnumOpllFilterSoft(),
                              langEnumOpllFilterMellow(), langEnumOpllFilterCustom() };
    /* The original blueMSX OPLL has its own output filter, so the analog
    ** filter is bypassed with it (YM2413.cpp), as the Win32 dialog shows. */
    bool filterUsed = ya != PROP_YM2413_BACKEND_OPENMSX_2;
    ImGui::BeginDisabled(!filterUsed);
    combo(langPropSndOpllAnalogText(), &p->sound.chip.ym2413AnalogFilterMode, filters, PROP_OPLL_FILTER_COUNT);
    if (p->sound.chip.ym2413AnalogFilterMode == PROP_OPLL_FILTER_CUSTOM) {
        ImGui::SliderInt(langPropSndOpllAnalogLpfText(), &p->sound.chip.ym2413AnalogFilterLpfHz, 1000, 15000, "%d Hz");
    }
    ImGui::EndDisabled();
    if (!filterUsed) {
        ImGui::SetItemTooltip(tx("Not used with the %s MSX-MUSIC backend."), ym[ya]);
    }
}

/* A MIDI device selector (FrontendMidi.h). The sequencer is asked for its
** ports only while the list is open. */
static void midiCombo(const char* id, int* type, char* name, char* desc, bool output, bool withFile)
{
    std::string preview = langPropPortsNone();
    if (*type == P_MIDI_FILE) preview = langPropPortsFile();
    else if (*type == P_MIDI_HOST) {
        preview = strcmp(name, "virtual") == 0 ? tx("blueMSX port (connect it yourself)")
                                               : (desc[0] ? desc : name);
    }
    std::string label = std::string(langTextDevice()) + id;
    if (!ImGui::BeginCombo(label.c_str(), preview.c_str())) return;
    int selected;
    std::vector<MidiChoice> list = midiChoices(output, withFile, *type, name, &selected);
    for (int i = 0; i < (int)list.size(); i++) {
        ImGui::PushID(i);
        if (ImGui::Selectable(list[i].label.c_str(), i == selected)) {
            midiSelect(list[i], type, name, 256, desc, 256);
        }
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

/* The printer port selector (FrontendPorts.h). CUPS is asked for its
** queues when the list opens, not every frame. */
static void lptCombo(Properties* p)
{
    static std::vector<std::string> queues;
    std::string preview = lptCurrentLabel(p->ports.Lpt.type, p->ports.Lpt.name);
    if (!ImGui::BeginCombo(langPropPortsLptText(), preview.c_str())) return;
    if (ImGui::IsWindowAppearing()) queues = lptQueues();
    int selected;
    std::vector<LptChoice> list = lptChoices(queues, p->ports.Lpt.type, p->ports.Lpt.name, &selected);
    for (int i = 0; i < (int)list.size(); i++) {
        ImGui::PushID(i);
        if (ImGui::Selectable(list[i].label.c_str(), i == selected)) lptSelect(list[i], p);
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

static void comCombo(Properties* p)
{
    static std::vector<std::string> ports;
    std::string preview = comCurrentLabel(p->ports.Com.type, p->ports.Com.portName);
    if (!ImGui::BeginCombo(langPropPortsCom1Text(), preview.c_str())) return;
    if (ImGui::IsWindowAppearing()) ports = comPorts();
    int selected;
    std::vector<ComChoice> list = comChoices(ports, p->ports.Com.type, p->ports.Com.portName, &selected);
    for (int i = 0; i < (int)list.size(); i++) {
        ImGui::PushID(i);
        if (ImGui::Selectable(list[i].label.c_str(), i == selected)) comSelect(list[i], p);
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

static void pagePorts(Properties* p)
{
    heading(langPropPortsLptGB());
    lptCombo(p);
    if (p->ports.Lpt.type == P_LPT_FILE) {
        ImGui::InputText("##lptfile", p->ports.Lpt.fileName, sizeof(p->ports.Lpt.fileName),
                         ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (ImGui::Button("...##lpt")) {
            defer([]() {
                FrontendFileRequest req = {};
                char out[512];
                req.kind = FRONTEND_FILE_SAVE_GENERIC;
                req.save = 1;
                req.allowCreate = 1;
                req.title = langPropPortsOpenLogFile();
                if (chooseFile(&req, out, sizeof(out))) {
                    Properties* q = platformGetProperties();
                    Properties old = *q;
                    snprintf(q->ports.Lpt.fileName, sizeof(q->ports.Lpt.fileName), "%s", out);
                    platformApplyProperties(&old);
                }
            });
        }
    }
    if (p->ports.Lpt.type == P_LPT_HOST) {
        const char* emu[] = { tx("Raw"), tx("MSX printer"), tx("SVI printer"), "Epson FX-80" };
        combo(langPropPortsEmulateMsxPrn(), &p->ports.Lpt.emulation, emu, 4);
        if (p->ports.Lpt.emulation == P_LPT_RAW) {
            ImGui::InputTextWithHint(lptDeviceLabel(), "/dev/usb/lp0", p->ports.Lpt.portName,
                                     sizeof(p->ports.Lpt.portName));
        }
    }

    heading(langPropPortsComGB());
    comCombo(p);
    if (p->ports.Com.type == P_COM_FILE) {
        ImGui::InputText("##comfile", p->ports.Com.fileName, sizeof(p->ports.Com.fileName));
    }

    heading(langMenuEthInterface());
    ImGui::TextUnformatted(ethCurrentLabel(p->ports.Eth.hostIf).c_str());
    if (strcmp(p->ports.Eth.hostIf, "user") == 0) {
        ImGui::InputTextWithHint(ethForwardLabel(), "tcp:2323-23", p->ports.Eth.hostFwd,
                                 sizeof(p->ports.Eth.hostFwd), ImGuiInputTextFlags_EnterReturnsTrue);
    }
    ImGui::InputText(ethMacLabel(), p->ports.Eth.macAddress, sizeof(p->ports.Eth.macAddress),
                     ImGuiInputTextFlags_EnterReturnsTrue);

    heading(langPropSndMidiOutGB());
    midiCombo("##midiout", &p->sound.MidiOut.type, p->sound.MidiOut.name, p->sound.MidiOut.desc, true, true);
    if (p->sound.MidiOut.type == P_MIDI_FILE) {
        ImGui::InputText("##midifile", p->sound.MidiOut.fileName, sizeof(p->sound.MidiOut.fileName));
    }
    if (p->sound.MidiOut.type == P_MIDI_HOST) {
        bool on = p->sound.MidiOut.mt32ToGm != 0;
        if (ImGui::Checkbox(langPropSndMt32ToGm(), &on)) p->sound.MidiOut.mt32ToGm = on ? 1 : 0;
    }

    /* The PSG, SCC and MSX-MUSIC as MIDI (MidiRecorder); the volumes are also
    ** those of File > Capture MIDI. */
    heading(tx("Sound Chips as MIDI"));
    midiCombo("##chipmidi", &p->sound.ChipMidi.type, p->sound.ChipMidi.name, p->sound.ChipMidi.desc, true, false);
    if (p->sound.ChipMidi.type == P_MIDI_HOST) {
        bool on = p->sound.ChipMidi.clean != 0;
        if (ImGui::Checkbox(tx("Clean (0.3 s late, without glitches)"), &on)) p->sound.ChipMidi.clean = on ? 1 : 0;
        bool clock = p->sound.ChipMidi.clock != 0;
        if (ImGui::Checkbox(tx("Send MIDI clock (tempo found in the music)"), &clock)) p->sound.ChipMidi.clock = clock ? 1 : 0;
    }
    ImGui::SliderInt(tx("PSG volume"), &p->sound.ChipMidi.volumePsg, 0, 127);
    ImGui::SliderInt(tx("SCC volume"), &p->sound.ChipMidi.volumeScc, 0, 127);
    ImGui::SliderInt(tx("MSX-MUSIC volume"), &p->sound.ChipMidi.volumeMsxMusic, 0, 127);

    heading(langPropSndMidiInGB());
    midiCombo("##midiin", &p->sound.MidiIn.type, p->sound.MidiIn.name, p->sound.MidiIn.desc, false, false);

    heading(langPropSndYkInGB());
    midiCombo("##ykin", &p->sound.YkIn.type, p->sound.YkIn.name, p->sound.YkIn.desc, false, false);
    if (p->sound.YkIn.type == P_MIDI_HOST) {
        static char numbers[16][4];
        const char* channels[17] = { langPropSndMidiAll() };
        for (int i = 0; i < 16; i++) {
            snprintf(numbers[i], sizeof(numbers[i]), "%d", i + 1);
            channels[i + 1] = numbers[i];
        }
        combo(langPropSndMidiChannel(), &p->sound.YkIn.channel, channels, 17);
    }
}

static void pageSettings(Properties* p)
{
    heading(langPropSetFileHistoryGB());
    ImGui::SliderInt(langPropSetFileHistorySize(), &p->filehistory.count, 0, MAX_HISTORY);
    if (ImGui::Button(langPropSetFileHistoryClear())) ImGui::OpenPopup("##clearhistory");
    if (ImGui::BeginPopup("##clearhistory")) {
        ImGui::TextUnformatted(langPropClearFileHistory());
        if (ImGui::Button(langDlgOK())) {
            for (int i = 0; i < MAX_HISTORY; i++) {
                p->filehistory.cartridge[0][i][0] = 0;
                p->filehistory.cartridge[1][i][0] = 0;
                p->filehistory.diskdrive[0][i][0] = 0;
                p->filehistory.diskdrive[1][i][0] = 0;
                p->filehistory.cassette[0][i][0] = 0;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(langDlgCancel())) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    check(langPropEjectMediaOnExit(), &p->emulation.ejectMediaOnExit);
    check(langPropScreenshotPng(), &p->settings.usePngScreenshots);

    heading(langShortcutConfigTitle());
    char profiles[32][64];
    int n = platformShortcutsListProfiles(profiles, 32);
    if (ImGui::BeginCombo(langShortcutScheme(), p->emulation.shortcutProfile)) {
        for (int i = 0; i < n; i++) {
            if (ImGui::Selectable(profiles[i], strcmp(profiles[i], p->emulation.shortcutProfile) == 0)) {
                snprintf(p->emulation.shortcutProfile, sizeof(p->emulation.shortcutProfile), "%s", profiles[i]);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(langMenuToolsShortcuts())) defer([]() { actionToolsShowShorcutEditor(); });

    heading(langMenuPropsLanguage());
    if (ImGui::Button(langToName((EmuLanguageType)p->language, 1))) defer([]() { actionOptionsShowLanguage(); });
}

/* ---- Window --------------------------------------------------------------- */

void drawProperties()
{
    if (!open) return;
    Properties* p = platformGetProperties();
    if (p == NULL) return;
    if (!before) before.reset(new Properties);
    *before = *p;

    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 34, ImGui::GetFontSize() * 30), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(langPropTitle(), &open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::PushItemWidth(ImGui::GetFontSize() * 14);
        if (ImGui::BeginTabBar("##props")) {
            if (tab(langPropEmulation(), 0)) { pageEmulation(p); ImGui::EndTabItem(); }
            if (tab(langPropVideo(), 1))     { pageVideo(p);     ImGui::EndTabItem(); }
            if (tab(langPropSound(), 2))     { pageSound(p);     ImGui::EndTabItem(); }
            if (tab(langPropPorts(), 3))     { pagePorts(p);     ImGui::EndTabItem(); }
            if (tab(langPropSettings(), 4))  { pageSettings(p);  ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }
        requestedTab = -1;
        ImGui::PopItemWidth();
    }
    ImGui::End();

    if (memcmp(before.get(), p, sizeof(Properties)) != 0) {
        Properties old = *before;
        platformApplyProperties(&old);
    }
    if (!open) platformSaveProperties();
}

} // namespace app
