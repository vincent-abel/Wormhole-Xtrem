// The few socket calls that differ between POSIX systems and Windows (Winsock), behind one set of
// functions. Sockets are plain ints on both: a Winsock handle fits in one, and -1 means none.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#endif

namespace wx::net::os {

// Starts the socket library once per process (Winsock needs it; elsewhere it does nothing).
bool startSockets();

// The error of the last socket call, and what it means.
int lastError();
bool wouldBlock(int error);        // the call would have had to wait
bool inProgress(int error);        // a non-blocking connect has begun
bool interrupted(int error);       // a signal broke the call: try again
std::string errorText(int error);

int openSocket(int family, int type, int protocol);   // -1 on failure
void closeSocket(int fd);
// Non-blocking, no delay on small writes, and not inherited by child processes.
bool configure(int fd);
void reuseAddress(int fd);
int connectTo(int fd, const sockaddr* address, size_t length);   // 0, or -1 with lastError()
bool bindAndListen(int fd, const sockaddr* address, size_t length, int backlog);
int acceptOne(int fd);                                            // -1 when none is waiting
int pendingError(int fd);                                         // SO_ERROR of a connecting socket
long long sendSome(int fd, const uint8_t* data, size_t length);   // bytes sent, or -1
long long receiveSome(int fd, uint8_t* data, size_t length);      // bytes read, 0 at the end, or -1
uint16_t localPort(int fd);

// One entry of a poll: the socket and the events waited for.
inline pollfd pollEntry(int fd, short events) {
    pollfd p{};
    p.fd = decltype(p.fd)(fd);
    p.events = events;
    return p;
}

// Waits up to timeoutMs for events on the sockets (pollfd is the same structure on both systems).
int pollSockets(pollfd* fds, size_t count, int timeoutMs);

}  // namespace wx::net::os
