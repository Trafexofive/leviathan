#pragma once
// Pure Server-Sent-Events framing. No curl, no JSON, no provider knowledge.
//
// feed() takes arbitrary byte slices and emits every event that has been
// terminated by a blank line (LF LF or CRLF CRLF). finish() flushes the final
// event when the peer closed the connection without the trailing blank line,
// which real gateways do right after the last `data:` line.
#include <string>
#include <vector>

namespace leviathan::providers {

struct SseEvent {
    std::string event;  // value of the last `event:` field, empty when absent
    std::string data;   // `data:` lines joined with '\n', trimmed
};

class SseParser {
   public:
    void feed(const char* p, size_t n, std::vector<SseEvent>& out) {
        buf_.append(p, n);
        for (;;) {
            size_t lf = buf_.find("\n\n");
            size_t crlf = buf_.find("\r\n\r\n");
            if (lf == std::string::npos && crlf == std::string::npos) return;
            size_t pos, len;
            if (crlf == std::string::npos || (lf != std::string::npos && lf < crlf)) {
                pos = lf;
                len = 2;
            } else {
                pos = crlf;
                len = 4;
            }
            emit(buf_.substr(0, pos), out);
            buf_.erase(0, pos + len);
        }
    }

    // End of stream: the unterminated tail is a complete event too.
    void finish(std::vector<SseEvent>& out) {
        if (buf_.empty()) return;
        std::string tail;
        tail.swap(buf_);
        emit(tail, out);
    }

    // Bytes received but not yet framed (used to report non-SSE error bodies).
    const std::string& pending() const { return buf_; }

   private:
    static std::string trim(std::string v) {
        auto ws = [](char c) { return c == '\n' || c == '\r' || c == ' ' || c == '\t'; };
        while (!v.empty() && ws(v.back())) v.pop_back();
        size_t s = 0;
        while (s < v.size() && ws(v[s])) ++s;
        return v.substr(s);
    }

    static void emit(const std::string& raw, std::vector<SseEvent>& out) {
        SseEvent ev;
        std::string data;
        bool anyData = false;
        size_t i = 0;
        while (i <= raw.size()) {
            size_t e = raw.find('\n', i);
            if (e == std::string::npos) e = raw.size();
            std::string line = raw.substr(i, e - i);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("data:", 0) == 0) {
                std::string d = line.substr(5);
                if (!d.empty() && d[0] == ' ') d.erase(0, 1);
                if (anyData) data += "\n";
                data += d;
                anyData = true;
            } else if (line.rfind("event:", 0) == 0) {
                ev.event = trim(line.substr(6));
            }
            i = e + 1;
        }
        if (!anyData) return;
        ev.data = trim(data);
        if (ev.data.empty()) return;
        out.push_back(std::move(ev));
    }

    std::string buf_;
};

}  // namespace leviathan::providers
