#pragma once

#include <netinet/in.h>

class TCPServer {
    private: 
        int server_fd;
        struct sockaddr_in address;
        int port;

    public:
        TCPServer(int port);
        ~TCPServer();
        int get_fd() const;
        int accept_client();

        void start();
};
