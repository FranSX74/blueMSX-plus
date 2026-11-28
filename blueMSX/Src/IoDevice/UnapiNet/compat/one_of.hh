// blueMSX+: stands in for the openMSX header of the same name, with only
// what UnapiNet uses (compat/ is on the include path of UnapiNet.cc alone).
#ifndef UNAPINET_COMPAT_ONE_OF_HH
#define UNAPINET_COMPAT_ONE_OF_HH

#include <tuple>

template<typename... Ts>
class one_of {
public:
	explicit constexpr one_of(Ts... ts) : tup(ts...) {}

	template<typename T>
	[[nodiscard]] friend constexpr bool operator==(const T& t, const one_of& o) {
		return std::apply([&](const Ts& ... ts) { return (... || (t == ts)); }, o.tup);
	}

private:
	std::tuple<Ts...> tup;
};

#endif
