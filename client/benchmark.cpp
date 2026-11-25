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

CancelOrder make_cancel(uint64_t id) {
    CancelOrder req{};
    req.header.length = sizeof(CancelOrder);
    req.header.type = MsgType::CancelOrder;
    req.order_id = id;
    return req;
}

int main(int argc, char* argv[]) {
    bool deep_only = (argc > 1 && std::string(argv[1]) == "--deep-only");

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
    if(!deep_only) {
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
    }    

    // 4. Deep-Book Stress Test: 10,000 resting orders + 100,000 mixed ops
    constexpr int SEED_PER_SIDE = 5000;
    std::vector<uint64_t> active_ids;
    active_ids.reserve(SEED_PER_SIDE * 2);

    std::vector<NewOrder> seed_buf;
    seed_buf.reserve(SEED_PER_SIDE * 2);

    for (int i = 0; i < SEED_PER_SIDE; ++i) {
        uint64_t buy_id = next_id++;
        seed_buf.push_back(make_order(buy_id, 100 + (i % 500), 100, Side::Buy));
        active_ids.push_back(buy_id);

        uint64_t sell_id = next_id++;
        seed_buf.push_back(make_order(sell_id, 1000 + (i % 500), 100, Side::Sell));
        active_ids.push_back(sell_id);
    }
    write_exact(sock, seed_buf.data(), seed_buf.size() * sizeof(NewOrder));

    // Wait for server to finish seeding using one sync match in the spread
    NewOrder sync_sell = make_order(next_id++, 800, 100, Side::Sell);
    NewOrder sync_buy  = make_order(next_id++, 800, 100, Side::Buy);
    write_exact(sock, &sync_sell, sizeof(sync_sell));
    write_exact(sock, &sync_buy, sizeof(sync_buy));
    read_exact(sock, reports, sizeof(reports));

    constexpr int DEEP_BATCHES = 10000;
    constexpr int CANCELS_PER_BATCH = 40;
    constexpr int ADDS_PER_BATCH = 40;
    constexpr int MATCH_PAIRS_PER_BATCH = 10;

    std::vector<char> mixed_send_buf;
    mixed_send_buf.reserve(
        CANCELS_PER_BATCH * sizeof(CancelOrder) +
        (ADDS_PER_BATCH + MATCH_PAIRS_PER_BATCH * 2) * sizeof(NewOrder)
    );
    std::vector<ExecutionReport> deep_recv_buf(MATCH_PAIRS_PER_BATCH * 2);

    size_t cancel_cursor = 0;
    auto d_start = Clock::now();

    for (int b = 0; b < DEEP_BATCHES; ++b) {
        mixed_send_buf.clear();

        // 40 cancels + 40 replacement resting orders
        for (int i = 0; i < CANCELS_PER_BATCH; ++i) {
            size_t idx = (cancel_cursor + i * 13) % active_ids.size();
            CancelOrder c = make_cancel(active_ids[idx]);
            const char* c_raw = reinterpret_cast<const char*>(&c);
            mixed_send_buf.insert(mixed_send_buf.end(), c_raw, c_raw + sizeof(c));

            uint64_t new_id = next_id++;
            bool is_buy = (idx % 2 == 0);
            uint64_t price = is_buy ? (100 + ((b + i) % 500)) : (1000 + ((b + i) % 500));
            NewOrder o = make_order(new_id, price, 100, is_buy ? Side::Buy : Side::Sell);
            const char* o_raw = reinterpret_cast<const char*>(&o);
            mixed_send_buf.insert(mixed_send_buf.end(), o_raw, o_raw + sizeof(o));

            active_ids[idx] = new_id;
        }
        cancel_cursor = (cancel_cursor + CANCELS_PER_BATCH) % active_ids.size();

        // 10 crossing pairs (20 orders) at price 800 to trigger 20 reports
        for (int i = 0; i < MATCH_PAIRS_PER_BATCH; ++i) {
            NewOrder s = make_order(next_id++, 800, 100, Side::Sell);
            NewOrder u = make_order(next_id++, 800, 100, Side::Buy);
            const char* s_raw = reinterpret_cast<const char*>(&s);
            const char* u_raw = reinterpret_cast<const char*>(&u);
            mixed_send_buf.insert(mixed_send_buf.end(), s_raw, s_raw + sizeof(s));
            mixed_send_buf.insert(mixed_send_buf.end(), u_raw, u_raw + sizeof(u));
        }

        write_exact(sock, mixed_send_buf.data(), mixed_send_buf.size());
        read_exact(sock, deep_recv_buf.data(), deep_recv_buf.size() * sizeof(ExecutionReport));
    }

    auto d_end = Clock::now();
    double deep_sec = std::chrono::duration<double>(d_end - d_start).count();
    double deep_ops = static_cast<double>(DEEP_BATCHES) * (CANCELS_PER_BATCH + ADDS_PER_BATCH + MATCH_PAIRS_PER_BATCH * 2);

    std::cout << "\n=== Deep-Book Stress Test (" << static_cast<int>(deep_ops) << " mixed ops, 10k resting) ===\n";
    std::cout << "Time:       " << deep_sec << " s\n";
    std::cout << "Throughput: " << static_cast<uint64_t>(deep_ops / deep_sec) << " ops/sec\n";

    close(sock);
    return 0;
}