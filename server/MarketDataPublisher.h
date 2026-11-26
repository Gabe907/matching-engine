#pragma once

#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#pragma pack(push, 1)
struct MarketDataUpdate {
    uint64_t seq_num;
    uint64_t best_bid;
    uint64_t best_ask;
    uint64_t last_trade_price;
    uint32_t last_trade_qty;
};
#pragma pack(pop)

class MarketDataPublisher {
public:
    MarketDataPublisher(const char* ip, uint16_t port) : sock_fd_(-1), seq_num_(0) {
        sock_fd_ = socket(AF_INET, SOCK_DGRAM, 0);
        if (sock_fd_ < 0) {
            return;
        }

        // Non-blocking so slow consumers or full kernel buffers never stall the hot path
        int flags = fcntl(sock_fd_, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(sock_fd_, F_SETFL, flags | O_NONBLOCK);
        }

        std::memset(&dest_addr_, 0, sizeof(dest_addr_));
        dest_addr_.sin_family = AF_INET;
        dest_addr_.sin_port = htons(port);
        inet_pton(AF_INET, ip, &dest_addr_.sin_addr);
    }

    ~MarketDataPublisher() {
        if (sock_fd_ >= 0) {
            close(sock_fd_);
        }
    }

    // Delete copy to avoid double-closing the socket fd
    MarketDataPublisher(const MarketDataPublisher&) = delete;
    MarketDataPublisher& operator=(const MarketDataPublisher&) = delete;

    void publish(uint64_t best_bid, uint64_t best_ask, uint64_t last_price, uint32_t last_qty) {
        if (sock_fd_ < 0) {
            return;
        }

        MarketDataUpdate msg{};
        msg.seq_num = ++seq_num_;
        msg.best_bid = best_bid;
        msg.best_ask = best_ask;
        msg.last_trade_price = last_price;
        msg.last_trade_qty = last_qty;

        // Fire and forget: if the OS buffer is full (EAGAIN/EWOULDBLOCK), we drop it
        sendto(sock_fd_, &msg, sizeof(msg), 0,
               reinterpret_cast<const sockaddr*>(&dest_addr_), sizeof(dest_addr_));
    }

private:
    int sock_fd_;
    sockaddr_in dest_addr_{};
    uint64_t seq_num_;
};