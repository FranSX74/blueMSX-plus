// blueMSX+: stands in for the openMSX header of the same name, with only
// what UnapiNet uses (compat/ is on the include path of UnapiNet.cc alone).
#ifndef UNAPINET_COMPAT_MSXDEVICE_HH
#define UNAPINET_COMPAT_MSXDEVICE_HH

#include <cstdint>

namespace openmsx {

using byte = uint8_t;

/* blueMSX keeps no time per device: the bridge ignores it. */
struct EmuTime {
	static EmuTime dummy() { return {}; }
};

struct DeviceConfig {};

class MSXDevice {
public:
	explicit MSXDevice(const DeviceConfig&) {}
	virtual ~MSXDevice() = default;
	virtual void reset(EmuTime) {}
	[[nodiscard]] virtual byte readIO(uint16_t, EmuTime) { return 0xFF; }
	[[nodiscard]] virtual byte peekIO(uint16_t, EmuTime) const { return 0xFF; }
	virtual void writeIO(uint16_t, byte, EmuTime) {}
};

} // namespace openmsx

#endif
