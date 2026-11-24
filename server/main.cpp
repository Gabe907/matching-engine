#include <iostream>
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

int main() {
    TCPServer server(8080);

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

                            book.add_order(req, [&out_buf](const ExecutionReport& report) {
                                const char* raw = reinterpret_cast<const char*>(&report);
                                out_buf.insert(out_buf.end(), raw, raw + sizeof(report));
                            });
                        } else if (header.type == MsgType::CancelOrder && header.length == sizeof(CancelOrder)) {
                            CancelOrder req;
                            std::memcpy(&req, payload, sizeof(CancelOrder));
                            book.cancel_order(req.order_id);
                        }
                    });

                    // Flush all execution reports from this read chunk in one syscall
                    flush_output(client_fd, out_buf);
                }
            });
        }
    });

    std::cout << "Matching engine listening on port 8080...\n";
    loop.run();

    return 0;
}