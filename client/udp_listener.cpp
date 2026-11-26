#include "../server/MarketDataPublisher.h"

#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

int main() {
    int sock_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock_fd < 0) {
        std::cerr << "Failed to create UDP socket\n";
        return 1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(9000);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(sock_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "Failed to bind UDP port 9000\n";
        close(sock_fd);
        return 1;
    }

    std::cout << "Listening for UDP market data on port 9000...\n";

    uint64_t expected_seq = 1;
    uint64_t total_received = 0;
    uint64_t total_dropped = 0;

    MarketDataUpdate msg{};
    while (true) {
        ssize_t bytes = recvfrom(sock_fd, &msg, sizeof(msg), 0, nullptr, nullptr);
        if (bytes != sizeof(msg)) {
            continue;
        }

        if (msg.seq_num > expected_seq) {
            uint64_t gap = msg.seq_num - expected_seq;
            total_dropped += gap;
            std::cout << "[GAP] Missed " << gap << " packets (expected "
                      << expected_seq << ", got " << msg.seq_num << ")\n";
        }
        expected_seq = msg.seq_num + 1;
        ++total_received;

        // Print the first 20 ticks, then every 10,000th so stdout doesn't choke during benchmarks
        if (total_received <= 20 || total_received % 10000 == 0) {
            std::cout << "[SEQ " << msg.seq_num << "] "
                      << "Bid: " << msg.best_bid
                      << " | Ask: " << msg.best_ask
                      << " | Last: " << msg.last_trade_price
                      << " x " << msg.last_trade_qty
                      << " (Dropped: " << total_dropped << ")\n";
        }
    }

    close(sock_fd);
    return 0;
}