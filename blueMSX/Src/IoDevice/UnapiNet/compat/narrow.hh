// blueMSX+: stands in for the openMSX header of the same name, with only
// what UnapiNet uses (compat/ is on the include path of UnapiNet.cc alone).
#ifndef UNAPINET_COMPAT_NARROW_HH
#define UNAPINET_COMPAT_NARROW_HH

#include <utility>

template<typename To, typename From>
constexpr To narrow_cast(From&& from) noexcept
{
	return static_cast<To>(std::forward<From>(from));
}

template<typename To, typename From>
constexpr To narrow(From from) noexcept
{
	return static_cast<To>(from);
}

#endif
