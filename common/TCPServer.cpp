#include "TCPServer.h"
#include <sys/socket.h>
#include <unistd.h>
#include <iostream>
#include <stdexcept>
#include <cstring>
#include <fcntl.h>
#include <cerrno>

void setNonBlocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) {
        throw std::runtime_error("Failed to get file descriptor flags");
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        throw std::runtime_error("Failed to set non-blocking mode");
    }
}

TCPServer::TCPServer(int port) : port(port) {
    // 1. Create the socket file descriptor
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) {
        throw std::runtime_error("Failed to create socket");
    }

    // Allow immediate port reuse on restart
    int opt = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        throw std::runtime_error("setsockopt failed");
    }

    // 2. Clear the memory and configure the server address
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);

    // 3. Bind the socket to the port
    if (bind(server_fd, (struct sockaddr*)&address, sizeof(address)) < 0) {
        throw std::runtime_error("bind failed");
    }

    // 4. Start listening for incoming connections
    if (listen(server_fd, SOMAXCONN) < 0) {
        throw std::runtime_error("listen failed");
    }

    setNonBlocking(server_fd);
}

TCPServer::~TCPServer() {
    if (server_fd != -1){
        close(server_fd);
        server_fd = -1;
    }
}

void TCPServer::start() {
    // 3. Bind the socket to the address
    if (bind(server_fd, (struct sockaddr*)(&address), sizeof(address)) < 0) {
        throw std::runtime_error("Failed to bind socket");
    }

    // 4. Listen for incoming connections
    if (listen(server_fd, 5) < 0) {
        throw std::runtime_error("Failed to listen on socket");
    }

    std::cout << "Matching Engine listening on port " << port << std::endl;
}

int TCPServer::get_fd() const {
    return server_fd;
}

int TCPServer::accept_client() {
    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);

    int client_fd = accept(server_fd, (struct sockaddr*)&client_addr, &client_len);
    if (client_fd == -1) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return -1;
        }
        throw std::runtime_error(std::string("accept failed: ") + std::strerror(errno));
    }

    setNonBlocking(client_fd);
    return client_fd;
}