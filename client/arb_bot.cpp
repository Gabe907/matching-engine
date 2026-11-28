#include "../common/Protocol.h"
#include "../server/MarketDataPublisher.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>

int connect_tcp(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int flag = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("connect");
        close(fd);
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

int bind_udp(uint16_t port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("bind udp");
        close(fd);
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

void send_all(int fd, const void* data, size_t len) {
    const char* ptr = static_cast<const char*>(data);
    while (len > 0) {
        ssize_t n = send(fd, ptr, len, MSG_NOSIGNAL);
        if (n > 0) {
            ptr += n;
            len -= n;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            continue;
        } else {
            break;
        }
    }
}

void drain_socket(int fd) {
    char buf[4096];
    while (recv(fd, buf, sizeof(buf), 0) > 0) {}
}

struct BookTop {
    uint64_t best_bid = 0;
    uint64_t best_ask = 0;
};

int main() {
    int tcp_a = connect_tcp(8080);
    int tcp_b = connect_tcp(8081);
    int udp_a = bind_udp(9000);
    int udp_b = bind_udp(9001);

    if (tcp_a < 0 || tcp_b < 0 || udp_a < 0 || udp_b < 0) {
        std::cerr << "Failed to initialize sockets. Make sure both exchanges are running.\n";
        return 1;
    }

    int epfd = epoll_create1(0);
    epoll_event ev{};
    ev.events = EPOLLIN;

    ev.data.fd = udp_a;
    epoll_ctl(epfd, EPOLL_CTL_ADD, udp_a, &ev);

    ev.data.fd = udp_b;
    epoll_ctl(epfd, EPOLL_CTL_ADD, udp_b, &ev);

    BookTop book_a{};
    BookTop book_b{};
    uint64_t next_order_id = 1'000'000; // Offset so IDs never collide with Market Maker
    uint64_t total_trades = 0;
    int64_t total_pnl_ticks = 0;

    std::cout << "Arbitrage Bot running. Watching ExA (9000) and ExB (9001)...\n";

    epoll_event events[16];
    while (true) {
        int n = epoll_wait(epfd, events, 16, -1);
        for (int i = 0; i < n; ++i) {
            int fd = events[i].data.fd;
            MarketDataUpdate msg{};

            while (recvfrom(fd, &msg, sizeof(msg), 0, nullptr, nullptr) == sizeof(msg)) {
                auto t0 = std::chrono::steady_clock::now();

                if (fd == udp_a) {
                    book_a.best_bid = msg.best_bid;
                    book_a.best_ask = msg.best_ask;
                } else {
                    book_b.best_bid = msg.best_bid;
                    book_b.best_ask = msg.best_ask;
                }

                // Case 1: Buy cheap on A, sell high on B
                if (book_a.best_ask > 0 && book_b.best_bid > book_a.best_ask) {
                    uint64_t buy_px = book_a.best_ask;
                    uint64_t sell_px = book_b.best_bid;
                    uint32_t qty = 10;

                    NewOrder buy_req{};
                    buy_req.order_id = next_order_id++;
                    buy_req.price = buy_px;
                    buy_req.quantity = qty;
                    buy_req.side = Side::Buy;

                    NewOrder sell_req{};
                    sell_req.order_id = next_order_id++;
                    sell_req.price = sell_px;
                    sell_req.quantity = qty;
                    sell_req.side = Side::Sell;

                    send_all(tcp_a, &buy_req, sizeof(buy_req));
                    send_all(tcp_b, &sell_req, sizeof(sell_req));

                    auto t1 = std::chrono::steady_clock::now();
                    auto latency_us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

                    int64_t profit = static_cast<int64_t>(sell_px - buy_px) * qty;
                    total_pnl_ticks += profit;
                    total_trades++;

                    // Clear consumed quotes so we don't double-fire before the next UDP tick
                    book_a.best_ask = 0;
                    book_b.best_bid = 0;

                    std::cout << "[ARB #" << total_trades << "] BUY ExA @ " << buy_px
                              << " | SELL ExB @ " << sell_px
                              << " | Spread: +" << (sell_px - buy_px)
                              << " | Latency: " << latency_us << " us"
                              << " | PnL: $" << std::fixed << std::setprecision(2)
                              << (total_pnl_ticks / 100.0) << "\n";
                }
                // Case 2: Buy cheap on B, sell high on A
                else if (book_b.best_ask > 0 && book_a.best_bid > book_b.best_ask) {
                    uint64_t buy_px = book_b.best_ask;
                    uint64_t sell_px = book_a.best_bid;
                    uint32_t qty = 10;

                    NewOrder buy_req{};
                    buy_req.order_id = next_order_id++;
                    buy_req.price = buy_px;
                    buy_req.quantity = qty;
                    buy_req.side = Side::Buy;

                    NewOrder sell_req{};
                    sell_req.order_id = next_order_id++;
                    sell_req.price = sell_px;
                    sell_req.quantity = qty;
                    sell_req.side = Side::Sell;

                    send_all(tcp_b, &buy_req, sizeof(buy_req));
                    send_all(tcp_a, &sell_req, sizeof(sell_req));

                    auto t1 = std::chrono::steady_clock::now();
                    auto latency_us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

                    int64_t profit = static_cast<int64_t>(sell_px - buy_px) * qty;
                    total_pnl_ticks += profit;
                    total_trades++;

                    book_b.best_ask = 0;
                    book_a.best_bid = 0;

                    std::cout << "[ARB #" << total_trades << "] BUY ExB @ " << buy_px
                              << " | SELL ExA @ " << sell_px
                              << " | Spread: +" << (sell_px - buy_px)
                              << " | Latency: " << latency_us << " us"
                              << " | PnL: $" << std::fixed << std::setprecision(2)
                              << (total_pnl_ticks / 100.0) << "\n";
                }
            }
        }

        drain_socket(tcp_a);
        drain_socket(tcp_b);
    }

    return 0;
}