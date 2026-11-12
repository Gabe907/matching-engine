#include "TCPServer.h"
#include <sys/socket.h>
#include <unistd.h>
#include <iostream>
#include <stdexcept>
#include <cstring>

TCPServer::TCPServer(int port) : port(port) {
    // 1. Create the socket file descriptor
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd == -1) {
        throw std::runtime_error("Failed to create socket");
    }
    // 2. Clear the memory and configure the server address
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);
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