#include "net/transport.h"

#include <utility>

#include "net/socket_os.h"

namespace wx::net {

namespace {

constexpr size_t kMaxSendBufferBytes = 4u * 1024u * 1024u;
constexpr size_t kMaxRecvBufferBytes = 4u * 1024u * 1024u;

bool configureSocket(int fd) { return os::configure(fd); }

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
    os::startSockets();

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
        const int fd = os::openSocket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) {
            lastErrno = os::lastError();
            continue;
        }
        if (!configureSocket(fd)) {
            lastErrno = os::lastError();
            os::closeSocket(fd);
            continue;
        }
        if (os::connectTo(fd, p->ai_addr, p->ai_addrlen) == 0) {
            fd_ = fd;
            state_ = SocketState::Connected;
            ::freeaddrinfo(res);
            return true;
        }
        const int connectError = os::lastError();
        if (os::inProgress(connectError)) {
            fd_ = fd;
            state_ = SocketState::Connecting;
            ::freeaddrinfo(res);
            return true;
        }
        lastErrno = connectError;
        os::closeSocket(fd);
    }

    ::freeaddrinfo(res);
    error = lastErrno ? os::errorText(lastErrno) : "connection failed";
    lastError_ = error;
    state_ = SocketState::Failed;
    return false;
}

TcpSocket TcpSocket::fromAcceptedFd(int fd) {
    if (fd < 0 || !configureSocket(fd)) {
        if (fd >= 0) os::closeSocket(fd);
        return TcpSocket{};
    }
    return TcpSocket(fd, SocketState::Connected);
}

void TcpSocket::checkConnectComplete() {
    if (state_ != SocketState::Connecting || fd_ < 0) return;
    const int err = os::pendingError(fd_);
    if (err == 0) {
        state_ = SocketState::Connected;
    } else {
        lastError_ = os::errorText(err);
        if (fd_ >= 0) {
            os::closeSocket(fd_);
            fd_ = -1;
        }
        state_ = SocketState::Failed;
    }
}

bool TcpSocket::queueFrame(MsgType type, const std::vector<uint8_t>& payload) {
    if (fd_ < 0 || state_ != SocketState::Connected) return false;
    if (payload.size() > kMaxFrameBytes) return false;
    const size_t total = kFrameHeaderBytes + payload.size();
    const size_t pending = sendBuf_.size() - sendOffset_;
    if (pending + total > kMaxSendBufferBytes) return false;
    const uint16_t rawType = uint16_t(type);
    const uint32_t len = uint32_t(payload.size());
    const uint8_t hdr[kFrameHeaderBytes] = {
        uint8_t(kFrameMagic & 0xFFu),         uint8_t((kFrameMagic >> 8) & 0xFFu),
        uint8_t(rawType & 0xFFu),             uint8_t((rawType >> 8) & 0xFFu),
        uint8_t(len & 0xFFu),                 uint8_t((len >> 8) & 0xFFu),
        uint8_t((len >> 16) & 0xFFu),         uint8_t((len >> 24) & 0xFFu),
    };
    sendBuf_.insert(sendBuf_.end(), hdr, hdr + kFrameHeaderBytes);
    sendBuf_.insert(sendBuf_.end(), payload.begin(), payload.end());
    return true;
}

bool TcpSocket::queueRawFrame(const uint8_t* frameData, size_t frameLen) {
    if (fd_ < 0 || state_ != SocketState::Connected) return false;
    if (frameLen == 0 || frameLen > kFrameHeaderBytes + kMaxFrameBytes) return false;
    const size_t pending = sendBuf_.size() - sendOffset_;
    if (pending + frameLen > kMaxSendBufferBytes) return false;
    sendBuf_.insert(sendBuf_.end(), frameData, frameData + frameLen);
    return true;
}

bool TcpSocket::flushSend() {
    if (fd_ < 0 || state_ != SocketState::Connected) return false;
    while (sendOffset_ < sendBuf_.size()) {
        const long long n = os::sendSome(fd_, sendBuf_.data() + sendOffset_, sendBuf_.size() - sendOffset_);
        if (n > 0) {
            sendOffset_ += size_t(n);
            continue;
        }
        const int err = n < 0 ? os::lastError() : 0;
        if (n < 0 && os::interrupted(err)) continue;
        if (n < 0 && os::wouldBlock(err)) break;
        lastError_ = n < 0 ? os::errorText(err) : "send failed";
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
        const long long n = os::receiveSome(fd_, tmp, sizeof(tmp));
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
        const int err = os::lastError();
        if (os::interrupted(err)) continue;
        if (os::wouldBlock(err)) break;
        lastError_ = os::errorText(err);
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
        os::closeSocket(fd_);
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
    os::startSockets();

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
        const int fd = os::openSocket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) {
            lastErrno = os::lastError();
            continue;
        }
        os::reuseAddress(fd);
        if (!configureSocket(fd)) {
            lastErrno = os::lastError();
            os::closeSocket(fd);
            continue;
        }
        if (os::bindAndListen(fd, p->ai_addr, p->ai_addrlen, 128)) {
            fd_ = fd;
            ::freeaddrinfo(res);
            return true;
        }
        lastErrno = os::lastError();
        os::closeSocket(fd);
    }

    ::freeaddrinfo(res);
    error = lastErrno ? os::errorText(lastErrno) : "listen failed";
    return false;
}

uint16_t TcpListener::localPort() const {
    return fd_ < 0 ? 0 : os::localPort(fd_);
}

std::optional<TcpSocket> TcpListener::acceptOne() {
    if (fd_ < 0) return std::nullopt;
    const int cfd = os::acceptOne(fd_);
    if (cfd >= 0) return TcpSocket::fromAcceptedFd(cfd);
    return std::nullopt;
}

void TcpListener::close() {
    if (fd_ >= 0) {
        os::closeSocket(fd_);
        fd_ = -1;
    }
}

}  // namespace wx::net
