// blueMSX+: stands in for the openMSX header of the same name, with only
// what UnapiNet uses (compat/ is on the include path of UnapiNet.cc alone).
#ifndef UNAPINET_COMPAT_MSXEXCEPTION_HH
#define UNAPINET_COMPAT_MSXEXCEPTION_HH

#include <stdexcept>
#include <string>

namespace openmsx {

class MSXException : public std::runtime_error {
public:
	explicit MSXException(const std::string& message) : std::runtime_error(message) {}
	[[nodiscard]] const std::string getMessage() const { return what(); }
};

} // namespace openmsx

#endif
