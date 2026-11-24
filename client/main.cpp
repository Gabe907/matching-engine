#include <iostream>
#include <cstring>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "../common/Protocol.h"

bool read_exact(int fd, void* buf, size_t len) {
    char* ptr = static_cast<char*>(buf);
    size_t total = 0;
    while (total < len) {
        ssize_t n = read(fd, ptr + total, len - total);
        if (n <= 0) {
            return false;
        }
        total += static_cast<size_t>(n);
    }
    return true;
}

void send_new_order(int fd, uint64_t id, uint64_t price, uint32_t qty, Side side) {
    NewOrder req{};
    req.header.length = sizeof(NewOrder);
    req.header.type = MsgType::NewOrder;
    req.order_id = id;
    req.price = price;
    req.quantity = qty;
    req.side = side;

    if (write(fd, &req, sizeof(req)) < 0) {
        perror("write");
    }
}

void send_cancel(int fd, uint64_t id) {
    CancelOrder req{};
    req.header.length = sizeof(CancelOrder);
    req.header.type = MsgType::CancelOrder;
    req.order_id = id;

    if (write(fd, &req, sizeof(req)) < 0) {
        perror("write");
    }
}

void print_exec_report(int fd) {
    ExecutionReport report{};
    if (!read_exact(fd, &report, sizeof(report))) {
        std::cerr << "Failed to read ExecutionReport\n";
        return;
    }
    std::cout << "[EXEC] Order " << report.order_id
              << " | Price: " << report.exec_price
              << " | Filled: " << report.exec_qty
              << " | Leaves: " << report.leaves_qty << "\n";
}

int main() {
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        perror("socket");
        return 1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("connect");
        close(sock);
        return 1;
    }

    std::cout << "Connected to matching engine.\n";

    // 1. Resting Sell: 100 @ 150
    std::cout << "Sending Sell #1 (100 @ 150)...\n";
    send_new_order(sock, 1, 150, 100, Side::Sell);

    // 2. Partial Fill: Buy 40 @ 155 (should execute at resting price 150)
    std::cout << "Sending Buy #2 (40 @ 155)...\n";
    send_new_order(sock, 2, 155, 40, Side::Buy);
    print_exec_report(sock); // Incoming Buy #2
    print_exec_report(sock); // Resting Sell #1

    // 3. Resting Buy + Cancel
    std::cout << "Sending Buy #3 (50 @ 140) and cancelling it...\n";
    send_new_order(sock, 3, 140, 50, Side::Buy);
    send_cancel(sock, 3);

    // 4. Full Fill: Buy remaining 60 @ 150
    std::cout << "Sending Buy #4 (60 @ 150)...\n";
    send_new_order(sock, 4, 150, 60, Side::Buy);
    print_exec_report(sock); // Incoming Buy #4
    print_exec_report(sock); // Resting Sell #1

    close(sock);
    return 0;
}