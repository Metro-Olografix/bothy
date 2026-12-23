// A TCP client on one end of a socketpair; the test holds the other end (fake::hubFd).
#pragma once
#include <cstdint>
#include <map>
#include <utility>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace fake {
inline int hubFd = -1, clientFd = -1;
inline bool connectOk = true;
inline std::map<std::pair<int, int>, int> options;  // of the last connection
inline void hubCloses() { ::close(hubFd); hubFd = -1; }
}

class NetworkClient {
public:
    ~NetworkClient() { stop(); }
    int connect(const char*, uint16_t, int32_t) {
        stop();
        fake::options.clear();
        if (!fake::connectOk) return 0;
        int fds[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds)) return 0;
        _fd = fake::clientFd = fds[0];
        fake::hubFd = fds[1];
        return 1;
    }
    void stop() {
        if (_fd < 0) return;
        ::close(_fd);
        if (fake::hubFd >= 0) ::close(fake::hubFd);
        _fd = fake::hubFd = -1;
    }
    // As the core's: false once the peer closed and everything was read, with the descriptor still open.
    uint8_t connected() {
        uint8_t b;
        return _fd >= 0 && ::recv(_fd, &b, 1, MSG_DONTWAIT | MSG_PEEK) != 0;
    }
    int fd() const { return _fd; }
    int available() {
        int n = 0;
        return _fd >= 0 && ioctl(_fd, FIONREAD, &n) == 0 ? n : 0;
    }
    int read() {
        uint8_t b;
        return ::recv(_fd, &b, 1, MSG_DONTWAIT) == 1 ? b : -1;
    }
    int setNoDelay(bool) { return 0; }
    int setSocketOption(int level, int option, const void* value, size_t) {
        fake::options[{level, option}] = *static_cast<const int*>(value);
        return 0;
    }

private:
    int _fd = -1;
};
