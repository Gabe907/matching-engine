#include <iostream>
#include <vector>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/tcp.h>
#include "../common/Protocol.h"

using Clock = std::chrono::steady_clock;

bool read_exact(int fd, void* buf, size_t len) {
    char* ptr = static_cast<char*>(buf);
    size_t total = 0;
    while (total < len) {
        ssize_t n = read(fd, ptr + total, len - total);
        if (n <= 0) return false;
        total += static_cast<size_t>(n);
    }
    return true;
}

bool write_exact(int fd, const void* buf, size_t len) {
    const char* ptr = static_cast<const char*>(buf);
    size_t total = 0;
    while (total < len) {
        ssize_t n = write(fd, ptr + total, len - total);
        if (n <= 0) return false;
        total += static_cast<size_t>(n);
    }
    return true;
}

NewOrder make_order(uint64_t id, uint64_t price, uint32_t qty, Side side) {
    NewOrder req{};
    req.header.length = sizeof(NewOrder);
    req.header.type = MsgType::NewOrder;
    req.order_id = id;
    req.price = price;
    req.quantity = qty;
    req.side = side;
    return req;
}

int main() {
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        perror("socket");
        return 1;
    }

    int flag = 1;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("connect");
        close(sock);
        return 1;
    }

    uint64_t next_id = 1;
    ExecutionReport reports[2];

    // 1. Warmup: 1,000 matching pairs to wake up CPU caches and branch predictors
    for (int i = 0; i < 1000; ++i) {
        NewOrder sell = make_order(next_id++, 150, 100, Side::Sell);
        NewOrder buy  = make_order(next_id++, 150, 100, Side::Buy);
        write_exact(sock, &sell, sizeof(sell));
        write_exact(sock, &buy, sizeof(buy));
        read_exact(sock, reports, sizeof(reports));
    }

    // 2. Latency Test: 10,000 round-trip matches
    constexpr int LATENCY_ITERS = 10000;
    std::vector<double> latencies_us;
    latencies_us.reserve(LATENCY_ITERS);

    for (int i = 0; i < LATENCY_ITERS; ++i) {
        NewOrder sell = make_order(next_id++, 150, 100, Side::Sell);
        NewOrder buy  = make_order(next_id++, 150, 100, Side::Buy);

        write_exact(sock, &sell, sizeof(sell));

        auto start = Clock::now();
        write_exact(sock, &buy, sizeof(buy));
        read_exact(sock, reports, sizeof(reports));
        auto end = Clock::now();

        double us = std::chrono::duration<double, std::micro>(end - start).count();
        latencies_us.push_back(us);
    }

    std::sort(latencies_us.begin(), latencies_us.end());
    std::cout << "=== Round-Trip Latency (" << LATENCY_ITERS << " matches) ===\n";
    std::cout << "p50:   " << latencies_us[LATENCY_ITERS * 0.50]  << " us\n";
    std::cout << "p99:   " << latencies_us[LATENCY_ITERS * 0.99]  << " us\n";
    std::cout << "p99.9: " << latencies_us[LATENCY_ITERS * 0.999] << " us\n\n";

    // 3. Throughput Test: 200,000 orders (1,000 batches of 100 matching pairs)
    constexpr int BATCHES = 1000;
    constexpr int PAIRS_PER_BATCH = 100;
    std::vector<NewOrder> send_buf(PAIRS_PER_BATCH * 2);
    std::vector<ExecutionReport> recv_buf(PAIRS_PER_BATCH * 2);

    auto t_start = Clock::now();
    for (int b = 0; b < BATCHES; ++b) {
        for (int i = 0; i < PAIRS_PER_BATCH; ++i) {
            send_buf[2 * i]     = make_order(next_id++, 150, 100, Side::Sell);
            send_buf[2 * i + 1] = make_order(next_id++, 150, 100, Side::Buy);
        }
        write_exact(sock, send_buf.data(), send_buf.size() * sizeof(NewOrder));
        read_exact(sock, recv_buf.data(), recv_buf.size() * sizeof(ExecutionReport));
    }
    auto t_end = Clock::now();

    double total_sec = std::chrono::duration<double>(t_end - t_start).count();
    double total_orders = static_cast<double>(BATCHES) * PAIRS_PER_BATCH * 2;
    std::cout << "=== Throughput (" << static_cast<int>(total_orders) << " orders) ===\n";
    std::cout << "Time:       " << total_sec << " s\n";
    std::cout << "Throughput: " << static_cast<uint64_t>(total_orders / total_sec) << " orders/sec\n";

    close(sock);
    return 0;
}