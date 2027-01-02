#pragma once
// An HTTP server inside a test, on 127.0.0.1 and a free port.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// ---------------------------------------------------------------------------
// Fake server: one thread per connection, handler picks the reply by path.
// ---------------------------------------------------------------------------
struct Conn {
    int fd;
    int attempt;              // 1-based count of requests seen on this path
    std::string body;         // request body
    std::string path;
    std::string head;         // request line and headers
    bool send(const std::string& s) const {
        size_t off = 0;
        while (off < s.size()) {
            ssize_t n = ::send(fd, s.data() + off, s.size() - off, MSG_NOSIGNAL);
            if (n <= 0) return false;
            off += (size_t)n;
        }
        return true;
    }
    // Send in pieces so the client sees separate recv() calls.
    void sendSplit(const std::string& s, size_t piece) const {
        for (size_t i = 0; i < s.size(); i += piece) {
            if (!send(s.substr(i, piece))) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
};

class FakeServer {
   public:
    using Handler = std::function<void(Conn&)>;
    explicit FakeServer(Handler h) : handler_(std::move(h)) {
        lfd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        setsockopt(lfd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (bind(lfd_, (sockaddr*)&a, sizeof a) != 0 || listen(lfd_, 16) != 0) {
            std::cerr << "fake server bind failed\n";
            std::exit(2);
        }
        socklen_t len = sizeof a;
        getsockname(lfd_, (sockaddr*)&a, &len);
        port_ = ntohs(a.sin_port);
        th_ = std::thread([this] { loop(); });
    }
    ~FakeServer() {
        stop_ = true;
        ::shutdown(lfd_, SHUT_RDWR);
        ::close(lfd_);
        th_.join();
        for (auto& t : workers_) t.join();
    }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port_); }
    std::vector<std::string> bodies(const std::string& path) {
        std::lock_guard<std::mutex> l(mu_);
        return bodies_[path];
    }

   private:
    void loop() {
        while (!stop_) {
            int c = ::accept(lfd_, nullptr, nullptr);
            if (c < 0) break;
            int one = 1;
            setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            workers_.emplace_back([this, c] { serve(c); });
        }
    }
    void serve(int fd) {
        std::string data;
        char buf[8192];
        while (data.find("\r\n\r\n") == std::string::npos) {
            ssize_t n = ::recv(fd, buf, sizeof buf, 0);
            if (n <= 0) { ::close(fd); return; }
            data.append(buf, (size_t)n);
        }
        size_t he = data.find("\r\n\r\n");
        std::string head = data.substr(0, he);
        std::string body = data.substr(he + 4);
        size_t cl = 0;
        size_t p = head.find("Content-Length:");
        if (p == std::string::npos) p = head.find("content-length:");
        if (p != std::string::npos) cl = (size_t)std::stoul(head.substr(p + 15));
        while (body.size() < cl) {
            ssize_t n = ::recv(fd, buf, sizeof buf, 0);
            if (n <= 0) break;
            body.append(buf, (size_t)n);
        }
        size_t sp1 = head.find(' '), sp2 = head.find(' ', sp1 + 1);
        Conn c{fd, 0, body, head.substr(sp1 + 1, sp2 - sp1 - 1), head};
        {
            std::lock_guard<std::mutex> l(mu_);
            c.attempt = ++counts_[c.path];
            bodies_[c.path].push_back(body);
        }
        handler_(c);
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
    }
    Handler handler_;
    int lfd_ = -1;
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::thread th_;
    std::vector<std::thread> workers_;
    std::mutex mu_;
    std::map<std::string, int> counts_;
    std::map<std::string, std::vector<std::string>> bodies_;
};
