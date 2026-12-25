// Non-blocking TCP socket and listener with length-prefixed framing.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "net/protocol.h"

namespace wx::net {

struct Frame {
    MsgType type = MsgType::Hello;
    std::vector<uint8_t> payload;
};

enum class SocketState : uint8_t { Disconnected, Connecting, Connected, Failed };

class TcpSocket {
public:
    TcpSocket() = default;
    ~TcpSocket();
    TcpSocket(const TcpSocket&) = delete;
    TcpSocket& operator=(const TcpSocket&) = delete;
    TcpSocket(TcpSocket&& o) noexcept;
    TcpSocket& operator=(TcpSocket&& o) noexcept;

    bool connectNonBlocking(const std::string& host, uint16_t port, std::string& error);
    static TcpSocket fromAcceptedFd(int fd);

    void checkConnectComplete();
    bool queueFrame(MsgType type, const std::vector<uint8_t>& payload);
    bool queueRawFrame(const uint8_t* frameData, size_t frameLen);
    bool flushSend();
    bool pumpRecv(std::vector<Frame>& outFrames);
    void close();

    int fd() const { return fd_; }
    SocketState state() const { return state_; }
    bool hasPendingSend() const { return sendOffset_ < sendBuf_.size(); }
    const std::string& lastError() const { return lastError_; }

private:
    explicit TcpSocket(int fd, SocketState state) : fd_(fd), state_(state) {}

    int fd_ = -1;
    SocketState state_ = SocketState::Disconnected;
    std::vector<uint8_t> sendBuf_;
    size_t sendOffset_ = 0;
    std::vector<uint8_t> recvBuf_;
    size_t recvOffset_ = 0;
    std::string lastError_;
};

class TcpListener {
public:
    TcpListener() = default;
    ~TcpListener();
    TcpListener(const TcpListener&) = delete;
    TcpListener& operator=(const TcpListener&) = delete;
    TcpListener(TcpListener&& o) noexcept;
    TcpListener& operator=(TcpListener&& o) noexcept;

    bool listen(const std::string& host, uint16_t port, std::string& error);
    uint16_t localPort() const;
    std::optional<TcpSocket> acceptOne();
    void close();

    int fd() const { return fd_; }

private:
    int fd_ = -1;
};

}  // namespace wx::net
