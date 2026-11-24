#pragma once

#include <sys/epoll.h>
#include <vector>
#include <functional>
#include <unordered_map>

class EventLoop {
    private:
        int epoll_fd;
        std::vector<struct epoll_event> events;
        std::unordered_map<int, std::function<void()>> callbacks;

    public:
        EventLoop();
        ~EventLoop();

        void remove_fd(int fd);

        void add_fd(int fd, uint32_t events, std::function<void()> callback);

        void run();

};