/*****************************************************************************
** blueMSX+ native port - UnapiNet, the MSX-UNAPI TCP/IP bridge of openMSX
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
******************************************************************************
*/
#include "romMapperUnapiNet.h"
#include "UnapiNet.hh"

extern "C" {
#include "MediaDb.h"
#include "DeviceManager.h"
#include "IoPort.h"
#include "SlotManager.h"
}

#include <cstdio>

#ifdef _MSC_VER
// UnapiNet.cc pings with IcmpSendEcho(); its sockets come from ws2_32, which
// the project links already.
#pragma comment(lib, "iphlpapi.lib")
#endif

namespace {

constexpr UInt16 PORT_CMD  = 0x28;
constexpr UInt16 PORT_DATA = 0x29;

struct RomMapperUnapiNet {
    openmsx::UnapiNet* net;
    int deviceHandle;
    int slot;
    int sslot;
};

void destroy(void* ref)
{
    auto* rm = static_cast<RomMapperUnapiNet*>(ref);
    if (rm->slot >= 0) slotUnregister(rm->slot, rm->sslot, 0);
    deviceManagerUnregister(rm->deviceHandle);
    ioPortUnregister(PORT_CMD, rm);
    ioPortUnregister(PORT_DATA, rm);
    delete rm->net;     /* closes the sockets, ends the socket thread */
    delete rm;
}

void reset(void* ref)
{
    static_cast<RomMapperUnapiNet*>(ref)->net->reset(openmsx::EmuTime::dummy());
}

/* Connections do not survive a savestate (as in openMSX): a loaded state
** starts with none, and the driver sees them closed. */
void saveState(void*) {}
void loadState(void* ref) { reset(ref); }

UInt8 read(void* ref, UInt16 port)
{
    return static_cast<RomMapperUnapiNet*>(ref)->net->readIO(port, openmsx::EmuTime::dummy());
}

void write(void* ref, UInt16 port, UInt8 value)
{
    static_cast<RomMapperUnapiNet*>(ref)->net->writeIO(port, value, openmsx::EmuTime::dummy());
}

}

extern "C" int romMapperUnapiNetCreate(int slot, int sslot)
{
    openmsx::UnapiNet* net;
    try {
        net = new openmsx::UnapiNet(openmsx::DeviceConfig{});
    }
    catch (const std::exception& e) {
        fprintf(stderr, "%s\n", e.what());
        return 0;
    }

    auto* rm = new RomMapperUnapiNet{ net, 0, slot, sslot };
    DeviceCallbacks callbacks = { (void (*)(void*))destroy, (void (*)(void*))reset,
                                  (void (*)(void*))saveState, (void (*)(void*))loadState };
    rm->deviceHandle = deviceManagerRegister(ROM_UNAPINET, &callbacks, rm);

    /* 28h is write only: reading it hits the open bus, as in openMSX. */
    ioPortRegister(PORT_CMD, NULL, (IoPortWrite)write, rm);
    ioPortRegister(PORT_DATA, (IoPortRead)read, (IoPortWrite)write, rm);

    if (slot >= 0) slotRegister(slot, sslot, 0, 8, NULL, NULL, NULL, (SlotEject)destroy, rm);
    return 1;
}
