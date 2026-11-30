// blueMSX+: stands in for the openMSX header of the same name, with only
// what UnapiNet uses (compat/ is on the include path of UnapiNet.cc alone).
// The functions are openMSX's (src/events/Socket.cc), inline here; on Windows
// sock_error() uses FormatMessageA rather than openMSX's UTF-16 helpers.
#ifndef UNAPINET_COMPAT_SOCKET_HH
#define UNAPINET_COMPAT_SOCKET_HH

#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef interface
// windows.h (via winsock2.h) defines an 'interface' macro; undo it so it
// cannot clobber other openMSX code that uses the word as an identifier.
#undef interface
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace openmsx {

#ifdef _WIN32
// INVALID_SOCKET is #defined as (SOCKET)(~0)
static const SOCKET OPENMSX_INVALID_SOCKET = static_cast<SOCKET>(~0);
using in_addr_t = UINT32;

[[nodiscard]] inline std::string sock_error()
{
	char* s = nullptr;
	FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
	               FORMAT_MESSAGE_IGNORE_INSERTS,
	               nullptr, WSAGetLastError(), 0, reinterpret_cast<LPSTR>(&s), 0, nullptr);
	std::string result = s ? s : "socket error";
	LocalFree(s);
	return result;
}

inline void sock_close(SOCKET sd) { closesocket(sd); }

[[nodiscard]] inline bool sock_wouldBlock(SOCKET sd)
{
	int err = 0;
	int errLen = sizeof(err);
	getsockopt(sd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &errLen);
	return err == WSAEWOULDBLOCK || WSAGetLastError() == WSAEWOULDBLOCK;
}

[[nodiscard]] inline ptrdiff_t sock_recv(SOCKET sd, char* buf, size_t count)
{
	ptrdiff_t num = recv(sd, buf, static_cast<int>(count), 0);
	if (num >  0) return num;  // normal case
	if (num == 0) return -1;   // closed by the peer
	return sock_wouldBlock(sd) ? 0 : -1;
}

[[nodiscard]] inline ptrdiff_t sock_send(SOCKET sd, const char* buf, size_t count)
{
	ptrdiff_t num = send(sd, buf, static_cast<int>(count), 0);
	if (num >= 0) return num;
	return sock_wouldBlock(sd) ? 0 : -1;
}

inline void sock_setNonBlocking(SOCKET sd)
{
	u_long mode = 1;
	ioctlsocket(sd, FIONBIO, &mode);
}

inline void sock_startup()
{
	WSADATA wsaData;
	WSAStartup(MAKEWORD(2, 2), &wsaData);
}
inline void sock_cleanup() { WSACleanup(); }
#else
inline constexpr int OPENMSX_INVALID_SOCKET = -1;
inline constexpr int SOCKET_ERROR = -1;
using SOCKET = int;

[[nodiscard]] inline std::string sock_error() { return strerror(errno); }

inline void sock_close(SOCKET sd) { close(sd); }

[[nodiscard]] inline ptrdiff_t sock_recv(SOCKET sd, char* buf, size_t count)
{
	ptrdiff_t num = recv(sd, buf, count, 0);
	if (num >  0) return num;  // normal case
	if (num == 0) return -1;   // closed by the peer
	return errno == EWOULDBLOCK ? 0 : -1;
}

[[nodiscard]] inline ptrdiff_t sock_send(SOCKET sd, const char* buf, size_t count)
{
	ptrdiff_t num = send(sd, buf, count, MSG_NOSIGNAL);
	if (num >= 0) return num;
	return errno == EWOULDBLOCK ? 0 : -1;
}

inline void sock_setNonBlocking(SOCKET sd)
{
	int flags = fcntl(sd, F_GETFL, 0);
	fcntl(sd, F_SETFL, flags | O_NONBLOCK);
}

inline void sock_startup() {}
inline void sock_cleanup() {}
#endif

inline void sock_setIntOption(SOCKET sd, int level, int optName, int value = 1)
{
	setsockopt(sd, level, optName, reinterpret_cast<const char*>(&value), sizeof(value));
}

[[nodiscard]] inline int sock_getIntOption(SOCKET sd, int level, int optName)
{
	int value = 0;
	socklen_t len = sizeof(value);
	return getsockopt(sd, level, optName, reinterpret_cast<char*>(&value), &len) == 0 ? value : 0;
}

inline void sock_setNoDelay(SOCKET sd) { sock_setIntOption(sd, IPPROTO_TCP, TCP_NODELAY); }

[[nodiscard]] inline bool sock_readable(SOCKET sd)
{
	fd_set rfds;
	FD_ZERO(&rfds);
	FD_SET(sd, &rfds);
	timeval tv = {0, 0};
	return select(static_cast<int>(sd) + 1, &rfds, nullptr, nullptr, &tv) > 0;
}

[[nodiscard]] inline sockaddr_in sock_makeIPv4(uint32_t hostIp, uint16_t port)
{
	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(hostIp);
	addr.sin_port = htons(port);
	return addr;
}

// Best-effort local IPv4 (host order, 0 if unknown). Sends no packets.
[[nodiscard]] inline uint32_t sock_localIPv4()
{
	SOCKET sd = socket(AF_INET, SOCK_DGRAM, 0);
	if (sd == OPENMSX_INVALID_SOCKET) return 0;
	sockaddr_in remote = sock_makeIPv4(0x08080808, 53);
	uint32_t ip = 0;
	if (connect(sd, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) == 0) {
		sockaddr_in local = {};
		socklen_t len = sizeof(local);
		if (getsockname(sd, reinterpret_cast<sockaddr*>(&local), &len) == 0) {
			ip = ntohl(local.sin_addr.s_addr);
		}
	}
	sock_close(sd);
	return ip;
}

// Windows needs WSAStartup (once per process, counted as in openMSX).
struct SocketActivator
{
	SocketActivator(const SocketActivator&) = delete;
	SocketActivator& operator=(const SocketActivator&) = delete;
	SocketActivator()  { if (counter++ == 0) sock_startup(); }
	~SocketActivator() { assert(counter > 0); if (--counter == 0) sock_cleanup(); }
private:
	static inline int counter = 0;
};

} // namespace openmsx

#endif
