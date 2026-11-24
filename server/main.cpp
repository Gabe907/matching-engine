#include <iostream>
#include <unistd.h>
#include <cerrno>
#include "EventLoop.h"
#include "TCPServer.h"
#include <sys/epoll.h>

int main() {
    try {
        EventLoop loop;
        TCPServer server(8080);

        std::cout << "Matching engine listening on port 8080...\n";

        // Outer callback: watch the listening socket for new connections
        loop.add_fd(server.get_fd(), EPOLLIN,[&]() {
            while (true) {
                int client_fd = server.accept_client();
                if (client_fd == -1) {
                    break; // No more pending connections
                }

                std::cout << "Client connected: fd " << client_fd << "\n";

                // Inner callback: watch this specific client for incoming data
                loop.add_fd(client_fd, EPOLLIN, [&, client_fd]() {
                    char buffer[1024];
                    ssize_t bytes = read(client_fd, buffer, sizeof(buffer) - 1);

                    if (bytes > 0) {
                        buffer[bytes] = '\0';
                        std::cout << "[fd " << client_fd << "] Received: " << buffer;
                    } else if (bytes == 0) {
                        std::cout << "Client disconnected: fd " << client_fd << "\n";
                        loop.remove_fd(client_fd);
                    } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                        std::cerr << "Read error on fd " << client_fd << "\n";
                        loop.remove_fd(client_fd);
                    }
                });
            }
        });

        loop.run();
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}