#include "EventLoop.h"
#include <stdexcept>
#include <unistd.h>

EventLoop::EventLoop(): events(64) {
    epoll_fd = epoll_create1(0);
    if (epoll_fd == -1) {
        throw std::runtime_error("Failed to create epoll");
    }
}

EventLoop::~EventLoop() {
    if (epoll_fd != -1) {
        close(epoll_fd);
        epoll_fd = -1;
    }
}

void EventLoop::add_fd(int fd, uint32_t events, std::function<void()> callback) {
    struct epoll_event event;
    event.events = events;
    event.data.fd = fd;
    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &event) < 0) {
        throw std::runtime_error("Failed to add fd to epoll");
    }
    callbacks[fd] = std::move(callback);
}

void EventLoop::remove_fd(int fd) {
    epoll_ctl(epoll_fd, EPOLL_CTL_DEL, fd, nullptr);
    callbacks.erase(fd);
    close(fd);
}

void EventLoop::run() {
    while (true) {
        int num_events = epoll_wait(epoll_fd, events.data(), events.size(), -1);
        if (num_events < 0) {
            throw std::runtime_error("epoll_wait failed");
        }
        for (int i = 0; i < num_events; ++i) {
            int active_fd = events[i].data.fd;
            if (callbacks.find(active_fd) != callbacks.end()) {
                callbacks[active_fd]();
            }
        }
    }
}