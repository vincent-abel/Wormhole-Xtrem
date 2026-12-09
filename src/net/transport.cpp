#include "net/transport.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include <utility>

namespace wx::net {

namespace {

constexpr size_t kMaxSendBufferBytes = 4u * 1024u * 1024u;
constexpr size_t kMaxRecvBufferBytes = 4u * 1024u * 1024u;

bool configureSocket(int fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) return false;
    const int clo = ::fcntl(fd, F_GETFD, 0);
    if (clo >= 0) ::fcntl(fd, F_SETFD, clo | FD_CLOEXEC);
    const int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return true;
}

}  // namespace

TcpSocket::~TcpSocket() { close(); }

TcpSocket::TcpSocket(TcpSocket&& o) noexcept
    : fd_(std::exchange(o.fd_, -1)),
      state_(std::exchange(o.state_, SocketState::Disconnected)),
      sendBuf_(std::move(o.sendBuf_)),
      sendOffset_(std::exchange(o.sendOffset_, 0)),
      recvBuf_(std::move(o.recvBuf_)),
      recvOffset_(std::exchange(o.recvOffset_, 0)),
      lastError_(std::move(o.lastError_)) {}

TcpSocket& TcpSocket::operator=(TcpSocket&& o) noexcept {
    if (this != &o) {
        close();
        fd_ = std::exchange(o.fd_, -1);
        state_ = std::exchange(o.state_, SocketState::Disconnected);
        sendBuf_ = std::move(o.sendBuf_);
        sendOffset_ = std::exchange(o.sendOffset_, 0);
        recvBuf_ = std::move(o.recvBuf_);
        recvOffset_ = std::exchange(o.recvOffset_, 0);
        lastError_ = std::move(o.lastError_);
    }
    return *this;
}

bool TcpSocket::connectNonBlocking(const std::string& host, uint16_t port, std::string& error) {
    close();
    lastError_.clear();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    const std::string portStr = std::to_string(port);
    addrinfo* res = nullptr;
    const int gai = ::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res);
    if (gai != 0) {
        error = std::string("getaddrinfo: ") + ::gai_strerror(gai);
        lastError_ = error;
        state_ = SocketState::Failed;
        return false;
    }

    int lastErrno = 0;
    for (addrinfo* p = res; p; p = p->ai_next) {
        const int fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) {
            lastErrno = errno;
            continue;
        }
        if (!configureSocket(fd)) {
            lastErrno = errno;
            ::close(fd);
            continue;
        }
        if (::connect(fd, p->ai_addr, p->ai_addrlen) == 0) {
            fd_ = fd;
            state_ = SocketState::Connected;
            ::freeaddrinfo(res);
            return true;
        }
        if (errno == EINPROGRESS) {
            fd_ = fd;
            state_ = SocketState::Connecting;
            ::freeaddrinfo(res);
            return true;
        }
        lastErrno = errno;
        ::close(fd);
    }

    ::freeaddrinfo(res);
    error = lastErrno ? std::strerror(lastErrno) : "connection failed";
    lastError_ = error;
    state_ = SocketState::Failed;
    return false;
}

TcpSocket TcpSocket::fromAcceptedFd(int fd) {
    if (fd < 0 || !configureSocket(fd)) {
        if (fd >= 0) ::close(fd);
        return TcpSocket{};
    }
    return TcpSocket(fd, SocketState::Connected);
}

void TcpSocket::checkConnectComplete() {
    if (state_ != SocketState::Connecting || fd_ < 0) return;
    int err = 0;
    socklen_t len = sizeof(err);
    if (::getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &len) < 0) err = errno;
    if (err == 0) {
        state_ = SocketState::Connected;
    } else {
        lastError_ = std::strerror(err);
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        state_ = SocketState::Failed;
    }
}

bool TcpSocket::queueFrame(MsgType type, const std::vector<uint8_t>& payload) {
    if (fd_ < 0 || state_ != SocketState::Connected) return false;
    if (payload.size() > kMaxFrameBytes) return false;
    const std::vector<uint8_t> frame = encodeFrame(type, payload);
    const size_t pending = sendBuf_.size() - sendOffset_;
    if (pending + frame.size() > kMaxSendBufferBytes) return false;
    sendBuf_.insert(sendBuf_.end(), frame.begin(), frame.end());
    return true;
}

bool TcpSocket::flushSend() {
    if (fd_ < 0 || state_ != SocketState::Connected) return false;
    while (sendOffset_ < sendBuf_.size()) {
        const ssize_t n = ::send(fd_, sendBuf_.data() + sendOffset_, sendBuf_.size() - sendOffset_, MSG_NOSIGNAL);
        if (n > 0) {
            sendOffset_ += size_t(n);
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        lastError_ = n < 0 ? std::strerror(errno) : "send failed";
        close();
        state_ = SocketState::Failed;
        return false;
    }
    if (sendOffset_ == sendBuf_.size()) {
        sendBuf_.clear();
        sendOffset_ = 0;
    } else if (sendOffset_ > 65536) {
        sendBuf_.erase(sendBuf_.begin(), sendBuf_.begin() + std::ptrdiff_t(sendOffset_));
        sendOffset_ = 0;
    }
    return true;
}

bool TcpSocket::pumpRecv(std::vector<Frame>& outFrames) {
    if (fd_ < 0 || state_ != SocketState::Connected) return false;

    uint8_t tmp[16384];
    for (;;) {
        const ssize_t n = ::recv(fd_, tmp, sizeof(tmp), 0);
        if (n > 0) {
            if (recvBuf_.size() - recvOffset_ + size_t(n) > kMaxRecvBufferBytes) {
                lastError_ = "receive buffer overflow";
                close();
                state_ = SocketState::Failed;
                return false;
            }
            recvBuf_.insert(recvBuf_.end(), tmp, tmp + n);
            continue;
        }
        if (n == 0) {
            close();
            state_ = SocketState::Disconnected;
            return false;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        lastError_ = std::strerror(errno);
        close();
        state_ = SocketState::Failed;
        return false;
    }

    while (recvOffset_ < recvBuf_.size()) {
        MsgType type = MsgType::Hello;
        std::vector<uint8_t> payload;
        size_t consumed = 0;
        const FrameStatus st = tryDecodeFrame(recvBuf_.data() + recvOffset_, recvBuf_.size() - recvOffset_, type, payload, consumed);
        if (st == FrameStatus::NeedMoreData) break;
        if (st == FrameStatus::Invalid) {
            lastError_ = "invalid frame header";
            close();
            state_ = SocketState::Failed;
            return false;
        }
        recvOffset_ += consumed;
        outFrames.push_back({type, std::move(payload)});
    }

    if (recvOffset_ == recvBuf_.size()) {
        recvBuf_.clear();
        recvOffset_ = 0;
    } else if (recvOffset_ > 65536) {
        recvBuf_.erase(recvBuf_.begin(), recvBuf_.begin() + std::ptrdiff_t(recvOffset_));
        recvOffset_ = 0;
    }
    return true;
}

void TcpSocket::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    state_ = SocketState::Disconnected;
    sendBuf_.clear();
    sendOffset_ = 0;
    recvBuf_.clear();
    recvOffset_ = 0;
}

TcpListener::~TcpListener() { close(); }

TcpListener::TcpListener(TcpListener&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}

TcpListener& TcpListener::operator=(TcpListener&& o) noexcept {
    if (this != &o) {
        close();
        fd_ = std::exchange(o.fd_, -1);
    }
    return *this;
}

bool TcpListener::listen(const std::string& host, uint16_t port, std::string& error) {
    close();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    const std::string portStr = std::to_string(port);
    const char* node = host.empty() ? nullptr : host.c_str();
    addrinfo* res = nullptr;
    const int gai = ::getaddrinfo(node, portStr.c_str(), &hints, &res);
    if (gai != 0) {
        error = std::string("getaddrinfo: ") + ::gai_strerror(gai);
        return false;
    }

    int lastErrno = 0;
    for (addrinfo* p = res; p; p = p->ai_next) {
        const int fd = ::socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) {
            lastErrno = errno;
            continue;
        }
        const int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        if (!configureSocket(fd)) {
            lastErrno = errno;
            ::close(fd);
            continue;
        }
        if (::bind(fd, p->ai_addr, p->ai_addrlen) == 0 && ::listen(fd, 128) == 0) {
            fd_ = fd;
            ::freeaddrinfo(res);
            return true;
        }
        lastErrno = errno;
        ::close(fd);
    }

    ::freeaddrinfo(res);
    error = lastErrno ? std::strerror(lastErrno) : "listen failed";
    return false;
}

uint16_t TcpListener::localPort() const {
    if (fd_ < 0) return 0;
    sockaddr_storage ss{};
    socklen_t len = sizeof(ss);
    if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&ss), &len) < 0) return 0;
    if (ss.ss_family == AF_INET) return ntohs(reinterpret_cast<const sockaddr_in*>(&ss)->sin_port);
    if (ss.ss_family == AF_INET6) return ntohs(reinterpret_cast<const sockaddr_in6*>(&ss)->sin6_port);
    return 0;
}

std::optional<TcpSocket> TcpListener::acceptOne() {
    if (fd_ < 0) return std::nullopt;
    for (;;) {
        sockaddr_storage ss{};
        socklen_t len = sizeof(ss);
        const int cfd = ::accept(fd_, reinterpret_cast<sockaddr*>(&ss), &len);
        if (cfd >= 0) return TcpSocket::fromAcceptedFd(cfd);
        if (errno == EINTR) continue;
        return std::nullopt;
    }
}

void TcpListener::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

}  // namespace wx::net
