#include <iostream>
#include <unordered_map>
#include <cstring>
#include <unistd.h>
#include <sys/epoll.h>
#include "../common/TCPServer.h"
#include "../common/EventLoop.h"
#include "../common/Protocol.h"
#include "../common/ConnectionBuffer.h"
#include "OrderBook.h"

int main() {
    TCPServer server(8080);

    EventLoop loop;
    OrderBook book;
    std::unordered_map<int, ConnectionBuffer> connections;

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
                        int fd = client_fd;       // Save to local stack variable
                        connections.erase(fd);    // Use captured `connections` while lambda is still alive
                        loop.remove_fd(fd);       // Safe to destroy the lambda now
                        close(fd);                // Uses local stack `fd`, never touches the lambda
                        return;
                    }

                    // Slice and process every complete binary message in the buffer
                    buf.drain_messages([&](const MsgHeader& header, const char* payload) {
                        if (header.type == MsgType::NewOrder && header.length == sizeof(NewOrder)) {
                            NewOrder req;
                            std::memcpy(&req, payload, sizeof(NewOrder));

                            book.add_order(req, [client_fd](const ExecutionReport& report) {
                                // Send the 27-byte execution report directly back over TCP
                                ssize_t sent = write(client_fd, &report, sizeof(report));
                                if (sent < 0) {
                                    std::cerr << "Write error on fd " << client_fd << "\n";
                                }
                            });
                        } else if (header.type == MsgType::CancelOrder && header.length == sizeof(CancelOrder)) {
                            CancelOrder req;
                            std::memcpy(&req, payload, sizeof(CancelOrder));
                            book.cancel_order(req.order_id);
                        }
                    });
                }
            });
        }
    });

    std::cout << "Matching engine listening on port 8080...\n";
    loop.run();

    return 0;
}