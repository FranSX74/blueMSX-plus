// blueMSX+: stands in for the openMSX header of the same name, with only
// what UnapiNet uses (compat/ is on the include path of UnapiNet.cc alone).
#ifndef UNAPINET_COMPAT_ENDIAN_HH
#define UNAPINET_COMPAT_ENDIAN_HH

#include <array>
#include <cstdint>

namespace Endian {

/* Unaligned 16-bit little-endian and 32-bit big-endian values. */
class UA_L16 {
public:
	UA_L16() = default;
	UA_L16(uint16_t a) { *this = a; }
	[[nodiscard]] operator uint16_t() const { return uint16_t(x[0] | (x[1] << 8)); }
	UA_L16& operator=(uint16_t a) { x[0] = uint8_t(a); x[1] = uint8_t(a >> 8); return *this; }
private:
	std::array<uint8_t, 2> x;
};

class UA_B32 {
public:
	UA_B32() = default;
	UA_B32(uint32_t a) { *this = a; }
	[[nodiscard]] operator uint32_t() const {
		return (uint32_t(x[0]) << 24) | (uint32_t(x[1]) << 16) | (uint32_t(x[2]) << 8) | x[3];
	}
	UA_B32& operator=(uint32_t a) {
		x[0] = uint8_t(a >> 24); x[1] = uint8_t(a >> 16); x[2] = uint8_t(a >> 8); x[3] = uint8_t(a);
		return *this;
	}
private:
	std::array<uint8_t, 4> x;
};

static_assert(sizeof(UA_L16) == 2 && alignof(UA_L16) == 1);
static_assert(sizeof(UA_B32) == 4 && alignof(UA_B32) == 1);

} // namespace Endian

#endif
