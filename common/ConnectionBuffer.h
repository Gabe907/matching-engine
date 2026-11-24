#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <unistd.h>
#include <cerrno>
#include "Protocol.h"

class ConnectionBuffer {
public:
    static constexpr size_t CAPACITY = 65536; // 64 KB per connection

    // Reads raw bytes directly from the socket into the buffer.
    // Returns: >0 bytes read, 0 on clean disconnect, -1 on EAGAIN, -2 on fatal error.
    ssize_t read_from_fd(int fd) {
        if (writable_bytes() == 0) {
            compact();
            if (writable_bytes() == 0) {
                return -2; // Buffer full (malformed or oversized message)
            }
        }

        ssize_t n = read(fd, buffer_.data() + write_pos_, writable_bytes());
        if (n > 0) {
            write_pos_ += static_cast<size_t>(n);
            return n;
        }
        if (n == 0) {
            return 0; // Client disconnected
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return -1; // No more data right now
        }
        return -2; // Real socket error
    }

    // Extracts every complete message currently in the buffer and passes it to on_message.
    template <typename Callback>
    void drain_messages(Callback&& on_message) {
        while (readable_bytes() >= sizeof(MsgHeader)) {
            MsgHeader header;
            std::memcpy(&header, buffer_.data() + read_pos_, sizeof(MsgHeader));

            // Guard against corrupted zero-length headers
            if (header.length < sizeof(MsgHeader)) {
                read_pos_ = write_pos_ = 0;
                break;
            }

            // Wait for more bytes if the full message hasn't arrived yet
            if (readable_bytes() < header.length) {
                break;
            }

            // Hand the complete, framed message to the engine
            on_message(header, buffer_.data() + read_pos_);
            read_pos_ += header.length;
        }

        // Reset offsets if we drained everything, otherwise shift leftover bytes to the front
        if (read_pos_ == write_pos_) {
            read_pos_ = 0;
            write_pos_ = 0;
        } else if (read_pos_ > 0) {
            compact();
        }
    }

private:
    size_t readable_bytes() const { return write_pos_ - read_pos_; }
    size_t writable_bytes() const { return CAPACITY - write_pos_; }

    void compact() {
        size_t remaining = readable_bytes();
        if (remaining > 0 && read_pos_ > 0) {
            std::memmove(buffer_.data(), buffer_.data() + read_pos_, remaining);
        }
        read_pos_ = 0;
        write_pos_ = remaining;
    }

    std::array<char, CAPACITY> buffer_;
    size_t read_pos_ = 0;
    size_t write_pos_ = 0;
};