#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <netdb.h>
#include <sys/socket.h>
#endif

#include "native.h"

bool sm_reverse_dns(const char* address, char name[SM_DNS_NAME_BYTES])
{
#if defined(_WIN32)
	WSADATA data;
	if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
	{
		return false;
	}
#endif
	const struct addrinfo hints = {.ai_flags = AI_NUMERICHOST, .ai_socktype = SOCK_STREAM};
	struct addrinfo* info = NULL;
	bool found = false;
	if (getaddrinfo(address, NULL, &hints, &info) == 0)
	{
		found = getnameinfo(info->ai_addr, (socklen_t)info->ai_addrlen, name, SM_DNS_NAME_BYTES, NULL, 0,
		                    NI_NAMEREQD) == 0;
		freeaddrinfo(info);
	}
#if defined(_WIN32)
	(void)WSACleanup();
#endif
	return found;
}
