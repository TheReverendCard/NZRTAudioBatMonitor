"""Compile the production DayTransport.h against a deterministic, socket-free peer."""
import os
from pathlib import Path
import subprocess
import tempfile


INCLUDE = Path(__file__).resolve().parent / "xiao_bat_overnight"
TESTS = r'''
#include "DayTransport.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// Keep checks enabled under release flags, and fail without a Windows abort dialog.
#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "transport test line %d: %s\n", __LINE__, #expr); \
    std::exit(1); } } while (0)
using std::string;
using Bytes = std::vector<uint8_t>;
static const string clipAck = "OK 1234abcd 192000";
static const string logAck = "OK 1234abcd";
static const Bytes sample = {0, 1, 0, 255, 13, 10, 0, 7};

static string reply(const string& ack, const string& status="HTTP/1.0 200 OK") {
    return status + "\r\nServer: test\r\nContent-Length: " +
           std::to_string(ack.size()) + "\r\nConnection: close\r\n\r\n" + ack;
}
static string headers(size_t n) {
    return "POST /clip HTTP/1.0\r\nHost: test\r\nContent-Length: " +
           std::to_string(n) + "\r\n\r\n";
}
static string wire(const Bytes& b) {
    return headers(b.size()) + string(reinterpret_cast<const char*>(b.data()), b.size());
}

struct FakeIO {
    uint64_t now = (1ULL << 32) + 17; // Monotonic time can exceed uint32_t.
    uint32_t connectWait = 0, connectBudget = 0, writeMs = 0, readMs = 0;
    unsigned connects = 0, sends = 0, reads = 0, pauses = 0;
    bool connectOK = true, alternateBlock = false, holdRead = false;
    size_t writeLimit = 8192, readLimit = 1024, failAfter = string::npos;
    size_t offset = 0;
    string sent, response = reply(clipAck);

    uint64_t nowMs() { return now; }
    bool connect(uint32_t timeoutMs) {
        ++connects;
        connectBudget = timeoutMs;
        now += std::min(connectWait, timeoutMs);
        return connectOK && connectWait <= timeoutMs;
    }
    int sendSome(const uint8_t* p, size_t n) {
        CHECK(n != 0 && n <= 8192 && ++sends < 100000);
        now += writeMs;
        if (sent.size() >= failAfter) return -1;
        if (alternateBlock && sends % 2) return 0;
        n = std::min({n, writeLimit, failAfter - sent.size()});
        sent.append(reinterpret_cast<const char*>(p), n);
        return static_cast<int>(n);
    }
    int recvSome(uint8_t* p, size_t n) {
        CHECK(n != 0 && ++reads < 100000);
        now += readMs;
        if (holdRead || (alternateBlock && reads % 2)) return 0;
        if (offset == response.size()) return -1;
        n = std::min({n, readLimit, response.size() - offset});
        std::memcpy(p, response.data() + offset, n);
        offset += n;
        return static_cast<int>(n);
    }
    void pause() { ++pauses; ++now; }
};

static DayTransport::Result attempt(FakeIO& io, uint64_t budget=10000,
                                    const Bytes& b=sample, const string& ack=clipAck) {
    const string h = headers(b.size());
    return DayTransport::exchange(io, h.c_str(), b.data(), b.size(), ack.c_str(),
                                  io.nowMs() + budget);
}
static void failed(const DayTransport::Result& r) {
    CHECK(!r.ok && r.code < 0);
}

int main() {
    for (const auto& ack : {clipAck, logAck}) {
        for (const auto& status : {"HTTP/1.0 200 OK", "HTTP/1.1 200 OK"}) {
            FakeIO io;
            io.response = reply(ack, status);
            io.writeLimit = 3;
            io.readLimit = 1;
            io.alternateBlock = true;
            const auto r = attempt(io, 10000, sample, ack);
            CHECK(r.ok && r.code == 200 && r.sent == sample.size());
            CHECK(io.connects == 1 && io.sent == wire(sample) && io.pauses > 0);
        }
    }
    {
        Bytes pcm(3840000);
        for (size_t i=0; i<pcm.size(); ++i) pcm[i] = uint8_t(i);
        FakeIO io;
        io.writeLimit = 4096;
        io.writeMs = 100;
        const auto r = attempt(io, DayTransport::budgetMs(pcm.size(), true), pcm);
        CHECK(r.ok && r.sent == pcm.size() && io.sent == wire(pcm));
    }
    std::puts("PASS fragmented HTTP/1.0 and HTTP/1.1, partial writes, backpressure, 3.84 MB PCM");

    for (const auto& bad : {
            reply("OK 1234abce 192000"), reply("OK 192000"), reply("OK 1234abcd 96000"),
            reply(logAck), reply(""), reply(clipAck, "invalid status"),
            string("HTTP/1.0 200 OK\r\n\r\n") + clipAck,
            string("HTTP/1.0 200 OK\r\nContent-Length: xx\r\n\r\n") + clipAck,
            string("HTTP/1.0 200 OK\r\nContent-Length: 19\r\n\r\n") + clipAck,
            string("HTTP/1.1 200 OK\r\nContent-Length: 18\r\ncontent-length: 18\r\n\r\n") + clipAck,
            string("HTTP/1.1 200 OK\r\nContent-Length: 18\r\nTransfer-Encoding: chunked\r\n\r\n") + clipAck,
            string("HTTP/1.1 200 OK\r\nX-Long: ") + string(1024, 'x') + "\r\nContent-Length: 18\r\n\r\n" + clipAck,
            reply(clipAck) + "extra",
            reply(clipAck.substr(0, 17) + string(1, '\0')),
            string("HTTP/1.0 200 OK\r\nContent-Length: 18\r\n\r\nOK 1234abcd"),
            string("HTTP/1.0 200 OK\r\nContent-Len"), string("")}) {
        FakeIO io;
        io.response = bad;
        const auto r = attempt(io);
        failed(r);
        CHECK(r.sent == sample.size());
    }
    for (int status : {409, 503}) {
        FakeIO io;
        io.response = reply("declined", "HTTP/1.1 " + std::to_string(status) + " Error");
        io.readLimit = 4;
        const auto r = attempt(io);
        CHECK(!r.ok && r.code == status && r.sent == sample.size());
    }
    std::puts("PASS malformed/short replies, wrong hash or rate, HTTP 409 and 503");

    for (uint32_t budget : {0u, 125u, 8000u}) {
        FakeIO io;
        io.connectWait = 10000;
        const auto r = attempt(io, budget);
        failed(r);
        CHECK(!r.sent && !io.sends && !io.reads);
        if (!budget) CHECK(!io.connects);
        else CHECK(io.connects == 1 && io.connectBudget == std::min(3000u, budget));
    }
    {
        FakeIO io;
        io.connectOK = false;
        const auto r = attempt(io);
        failed(r);
        CHECK(!r.sent && !io.sends && !io.reads);
    }
    {
        FakeIO io;
        io.failAfter = headers(sample.size()).size() + 3;
        const auto r = attempt(io);
        failed(r);
        CHECK(r.sent == 3 && !io.reads && io.sent == wire(sample).substr(0, io.failAfter));
    }
    {
        FakeIO io;
        io.writeLimit = 0;
        const uint64_t stop = io.now + 80;
        const auto r = attempt(io, 80);
        failed(r);
        CHECK(!r.sent && !io.reads && io.pauses && io.now <= stop);
    }
    std::puts("PASS connection cap, exhausted deadline, send error and blocked socket");

    {
        FakeIO io;
        io.writeLimit = 0;
        const uint64_t start = io.now;
        const auto r = attempt(io, 200000);
        failed(r);
        CHECK(!r.sent && io.now - start == 12000);
    }
    {
        // The independent ACK limit holds even when the peer keeps sending bytes.
        FakeIO io;
        io.readLimit = 1;
        io.readMs = 500;
        const uint64_t start = io.now;
        const auto r = attempt(io, 200000);
        failed(r);
        CHECK(r.sent == sample.size() && io.now - start == 10000);
    }
    std::puts("PASS separate write-idle and ACK limits on a long transfer budget");

    {
        // Every write progresses. Neither connect nor progress renews the budget.
        FakeIO io;
        io.connectWait = 800;
        io.writeLimit = 10;
        io.writeMs = 10;
        const Bytes pcm(5000, 23);
        const uint64_t stop = io.now + 1000;
        const auto r = attempt(io, 1000, pcm);
        failed(r);
        CHECK(io.now <= stop + io.writeMs && !io.reads);
        CHECK(r.sent > 0 && r.sent < pcm.size());
        CHECK(io.sent == wire(pcm).substr(0, headers(pcm.size()).size() + r.sent));
    }
    {
        FakeIO io;
        io.readLimit = 1;
        io.readMs = 5;
        const uint64_t stop = io.now + 100;
        const auto r = attempt(io, 100);
        failed(r);
        CHECK(r.sent == sample.size() && io.now <= stop + io.readMs);
        CHECK(io.offset > 0 && io.offset < io.response.size());
    }
    {
        // A whole, valid ACK returned by a call that crossed the deadline is late.
        FakeIO io;
        io.readMs = 101;
        const auto r = attempt(io, 100);
        failed(r);
        CHECK(r.sent == sample.size() && io.reads == 1);
    }
    {
        FakeIO lost;
        lost.holdRead = true;
        const uint64_t stop = lost.now + 120;
        const auto r = attempt(lost, 120);
        failed(r);
        CHECK(lost.now <= stop && lost.pauses && r.sent == sample.size());
        FakeIO retry;
        retry.now = lost.now + 900000;
        const auto next = attempt(retry);
        CHECK(next.ok && next.code == 200 && next.sent == sample.size());
        CHECK(retry.sent == lost.sent && retry.sent == wire(sample));
    }
    std::puts("PASS absolute deadline under continuous progress, late or lost ACK and fresh retry");
}
'''


def main():
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        cpp = work / "transport.cpp"
        cpp.write_text(TESTS, encoding="utf-8")
        exe = work / ("transport.exe" if os.name == "nt" else "transport")
        if os.name == "nt":
            cmd = ["cl", "/nologo", "/utf-8", "/std:c++17", "/EHsc",
                   "/D_CRT_SECURE_NO_WARNINGS", "/I" + str(INCLUDE), str(cpp), "/Fe:" + str(exe)]
        else:
            cmd = ["g++", "-std=c++17", "-Wall", "-Wextra", "-I" + str(INCLUDE),
                   str(cpp), "-o", str(exe)]
        subprocess.run(cmd, cwd=work, check=True)
        subprocess.run([str(exe)], cwd=work, check=True, timeout=20)


if __name__ == "__main__":
    main()
