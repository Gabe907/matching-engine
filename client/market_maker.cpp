#include "../common/Protocol.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <iostream>
#include <random>
#include <thread>

int connect_tcp(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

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

    // Non-blocking so we can drain ExecutionReports without stalling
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

struct ExchangeState {
    int fd;
    int64_t mid_price = 10000; // $100.00 in ticks
    uint64_t bid_id = 0;
    uint64_t ask_id = 0;
};

int main() {
    ExchangeState ex_a{connect_tcp(8080)};
    ExchangeState ex_b{connect_tcp(8081)};

    if (ex_a.fd < 0 || ex_b.fd < 0) {
        std::cerr << "Failed to connect to both exchanges. Are they running on 8080 and 8081?\n";
        return 1;
    }

    std::cout << "Market Maker connected to Exchange A (8080) and Exchange B (8081).\n";

    std::mt19937 rng(std::random_device{}());
    std::uniform_int_distribution<int> step(-3, 3);
    uint64_t next_id = 1;

    auto update_quotes = [&](ExchangeState& ex) {
        // Cancel old quotes before placing fresh ones
        if (ex.bid_id != 0) {
            CancelOrder c{};
            c.order_id = ex.bid_id;
            send_all(ex.fd, &c, sizeof(c));
        }
        if (ex.ask_id != 0) {
            CancelOrder c{};
            c.order_id = ex.ask_id;
            send_all(ex.fd, &c, sizeof(c));
        }

        // Random walk with light pull back toward 10000 so prices stay realistic
        ex.mid_price += step(rng);
        if (ex.mid_price > 10050) ex.mid_price -= 2;
        if (ex.mid_price < 9950)  ex.mid_price += 2;

        NewOrder bid{};
        bid.order_id = next_id++;
        bid.price = static_cast<uint64_t>(ex.mid_price - 1);
        bid.quantity = 10;
        bid.side = Side::Buy;
        ex.bid_id = bid.order_id;
        send_all(ex.fd, &bid, sizeof(bid));

        NewOrder ask{};
        ask.order_id = next_id++;
        ask.price = static_cast<uint64_t>(ex.mid_price + 1);
        ask.quantity = 10;
        ask.side = Side::Sell;
        ex.ask_id = ask.order_id;
        send_all(ex.fd, &ask, sizeof(ask));

        drain_socket(ex.fd);
    };

    int tick = 0;
    while (true) {
        update_quotes(ex_a);
        update_quotes(ex_b);

        if (++tick % 20 == 0) {
            std::cout << "[MM] ExA mid: " << ex_a.mid_price
                      << " | ExB mid: " << ex_b.mid_price << "\n";
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    return 0;
}