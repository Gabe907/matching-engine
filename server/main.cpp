#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>
#include <cstring>
#include <cerrno>
#include <unistd.h>
#include <sys/epoll.h>
#include "../common/TCPServer.h"
#include "../common/EventLoop.h"
#include "../common/Protocol.h"
#include "../common/ConnectionBuffer.h"
#include "OrderBook.h"
#include "MarketDataPublisher.h"

void flush_output(int fd, std::vector<char>& out_buf) {
    if (out_buf.empty()) {
        return;
    }

    size_t total_sent = 0;
    while (total_sent < out_buf.size()) {
        ssize_t sent = write(fd, out_buf.data() + total_sent, out_buf.size() - total_sent);
        if (sent < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                continue; // Kernel send buffer temporarily full; retry
            }
            std::cerr << "Write error on fd " << fd << "\n";
            break;
        }
        total_sent += static_cast<size_t>(sent);
    }

    out_buf.clear();
}

int main(int argc, char* argv[]) {
    uint16_t tcp_port = 8080;
    uint16_t udp_port = 9000;
    bool enable_udp = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--udp") {
            enable_udp = true;
        } else if (arg == "--port" && i + 1 < argc) {
            tcp_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--udp-port" && i + 1 < argc) {
            udp_port = static_cast<uint16_t>(std::stoi(argv[++i]));
            enable_udp = true;
        }
    }

    TCPServer server(tcp_port);
    MarketDataPublisher publisher("127.0.0.1", udp_port);

    EventLoop loop;
    OrderBook book;
    std::unordered_map<int, ConnectionBuffer> connections;

    std::vector<char> out_buf;
    out_buf.reserve(65536);

    int server_fd = server.get_fd();

    // Register listening socket for incoming connections
    loop.add_fd(server_fd, EPOLLIN, [&]() {
        while (true) {
            int client_fd = server.accept_client();
            if (client_fd < 0) {
                break; // EAGAIN: no more pending connections
            }

            std::cout << "Client connected: fd " << client_fd << "\n";
            connections.emplace(client_fd, ConnectionBuffer{});

            // Register client socket for incoming binary order streams
            loop.add_fd(client_fd, EPOLLIN, [&, client_fd]() {
                auto it = connections.find(client_fd);
                if (it == connections.end()) {
                    return;
                }
                ConnectionBuffer& buf = it->second;

                // Drain all available bytes from the non-blocking socket
                while (true) {
                    ssize_t status = buf.read_from_fd(client_fd);
                    if (status == -1) {
                        break; // EAGAIN: caught up for now
                    }
                    if (status == 0 || status == -2) {
                        std::cout << "Client disconnected: fd " << client_fd << "\n";
                        int fd = client_fd;
                        connections.erase(fd);
                        loop.remove_fd(fd);
                        close(fd);
                        return;
                    }

                    // Slice and process every complete binary message in the buffer
                    buf.drain_messages([&](const MsgHeader& header, const char* payload) {
                        if (header.type == MsgType::NewOrder && header.length == sizeof(NewOrder)) {
                            NewOrder req;
                            std::memcpy(&req, payload, sizeof(NewOrder));

                            uint64_t prev_bid = book.best_bid();
                            uint64_t prev_ask = book.best_ask();
                            uint64_t last_price = 0;
                            uint32_t last_qty = 0;
                            bool traded = false;

                            book.add_order(req, [&](const ExecutionReport& report) {
                                const char* raw = reinterpret_cast<const char*>(&report);
                                out_buf.insert(out_buf.end(), raw, raw + sizeof(report));
                                last_price = report.exec_price;
                                last_qty = report.exec_qty;
                                traded = true;
                            });

                            if (enable_udp && (traded || book.best_bid() != prev_bid || book.best_ask() != prev_ask)) {
                                publisher.publish(book.best_bid(), book.best_ask(), last_price, last_qty);
                            }
                        } else if (header.type == MsgType::CancelOrder && header.length == sizeof(CancelOrder)) {
                            CancelOrder req;
                            std::memcpy(&req, payload, sizeof(CancelOrder));

                            uint64_t prev_bid = book.best_bid();
                            uint64_t prev_ask = book.best_ask();

                            if (book.cancel_order(req.order_id) && enable_udp) {
                                if (book.best_bid() != prev_bid || book.best_ask() != prev_ask) {
                                    publisher.publish(book.best_bid(), book.best_ask(), 0, 0);
                                }
                            }
                        }
                    });

                    // Flush all execution reports from this read chunk in one syscall
                    flush_output(client_fd, out_buf);
                }
            });
        }
    });

    std::cout << "Matching engine listening on TCP port " << tcp_port;
    if (enable_udp) {
        std::cout << " (UDP port " << udp_port << ")";
    }
    std::cout << "...\n";
    loop.run();

    return 0;
}