// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Serial transport on a pseudo-terminal (macOS, Linux), blocking helpers and
// upload thread. A pseudo-terminal has no modem lines nor real speed: those
// can only be tried on a board.
#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "Firmware.h"
#include "Flasher.h"
#include "Hid.h"
#include "check.h"

#if !defined(_WIN32)
#include <fcntl.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>
#endif

using namespace exao;

namespace {

struct Silent : Transport {   // open, never answers; keeps the default controls
    bool open = true;
    bool isOpen() const override { return open; }
    size_t read(char*, size_t) override { return 0; }
    bool write(const std::string&) override { return true; }
    void close() override { open = false; }
    std::string description() const override { return "silent"; }
};

FlashJob::State waitEnd(FlashJob& job) {
    for (int i = 0; i < 5000 && job.state() == FlashJob::State::Running; ++i) sleepMs(1);
    return job.state();
}

void testDefaults() {
    Silent s;
    CHECK(!s.setBaud(9600));
    CHECK(!s.setLines(true, true));
    s.flushInput();
    uint8_t b[4];
    size_t got = 99;
    CHECK(!readExact(s, b, 4, 20, &got));
    CHECK(got == 0);
    CHECK(readExact(s, b, 0, 0));
    s.close();
    CHECK(readSome(s, b, 4, 60000) == 0);   // returns at once: link lost
}

void testPorts() {
    for (auto& p : listSerialPorts()) {
        std::printf("  port %s  %04x:%04x  %s\n", p.id.c_str(), p.vid, p.pid, p.label.c_str());
        CHECK(!p.id.empty() && !p.label.empty());
    }
    std::printf("  HID available: %d, devices: %zu\n", hidAvailable(), hidEnumerate(0, 0).size());
    std::string error;
    CHECK(!hidOpen("no-such-device", error));
    CHECK(!error.empty());
}

#if !defined(_WIN32)
// The whole chain of the interface, on a pseudo-terminal: FlashJob, opening of
// the port, upload of the embedded image for the Uno, by a small bootloader
// that answers like Optiboot (without the reset, which a pty cannot carry).
void testUploadOnPty() {
    const BoardProfile* uno = findBoardProfile("uno");
    if (!uno) return;   // built without the images
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    std::string path = ptsname(master);
    int keep = open(path.c_str(), O_RDWR | O_NOCTTY);   // the other end survives close()
    termios tio{};
    tcgetattr(keep, &tio);
    cfmakeraw(&tio);
    tcsetattr(keep, TCSANOW, &tio);
    fcntl(master, F_SETFL, O_NONBLOCK);

    std::vector<uint8_t> flash(32768, 0xFF), in;
    size_t address = 0;
    std::atomic<bool> quit{false}, started{false};
    std::thread board([&] {
        uint8_t buf[512];
        while (!quit) {
            ssize_t n = read(master, buf, sizeof buf);
            if (n <= 0) { sleepMs(1); continue; }
            in.insert(in.end(), buf, buf + n);
            for (;;) {
                size_t need = in.empty() ? 1 : in[0] == 0x55 ? 4 : in[0] == 0x74 ? 5
                            : in[0] == 0x64 ? (in.size() < 3 ? 5 : 5 + ((size_t)in[1] << 8 | in[2])) : 2;
                if (in.size() < need) break;
                std::vector<uint8_t> out = {0x14};
                size_t length = need >= 5 ? (size_t)in[1] << 8 | in[2] : 0;
                if (in[0] == 0x75) out.insert(out.end(), {0x1E, 0x95, 0x0F});
                else if (in[0] == 0x55) address = 2 * ((size_t)in[1] | (size_t)in[2] << 8);
                else if (in[0] == 0x64 && address + length <= flash.size())
                    std::copy_n(in.begin() + 4, length, flash.begin() + (std::ptrdiff_t)address);
                else if (in[0] == 0x74 && address + length <= flash.size())
                    out.insert(out.end(), flash.begin() + (std::ptrdiff_t)address,
                               flash.begin() + (std::ptrdiff_t)(address + length));
                else if (in[0] == 0x51) started = true;
                out.push_back(0x10);
                in.erase(in.begin(), in.begin() + (std::ptrdiff_t)need);
                for (size_t done = 0; done < out.size() && !quit;) {
                    ssize_t w = write(master, out.data() + done, out.size() - done);
                    if (w > 0) done += (size_t)w;
                    else sleepMs(1);
                }
            }
        }
    });
    FlashJob job;
    CHECK(job.start(path, *uno));
    for (int i = 0; i < 60000 && job.state() == FlashJob::State::Running; ++i) sleepMs(1);
    if (job.state() != FlashJob::State::Done) std::printf("  %s\n", job.error().c_str());
    CHECK(job.state() == FlashJob::State::Done);
    CHECK(job.progress() == 1.0f);
    CHECK(started);
    quit = true;
    board.join();
    for (auto& s : uno->segments)
        CHECK(std::equal(s.data, s.data + s.size, flash.begin() + (std::ptrdiff_t)s.address));
    close(keep);
    close(master);
}

// The other end goes away, as when the cable is pulled out. A measurement only
// reads: reading must notice. (A pty is hung up like a port on Linux; macOS
// gives an error for a real port.)
void testUnplugged() {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0 && grantpt(master) == 0 && unlockpt(master) == 0);
    std::string error;
    auto t = openSerial(ptsname(master), 115200, error);
    CHECK(t != nullptr);
    if (!t) { ::close(master); return; }
    char b[8];
    for (int i = 0; i < 250; ++i) { CHECK(t->read(b, sizeof b) == 0); sleepMs(1); }
    CHECK(t->isOpen());   // silence is not a loss
    CHECK(::write(master, "xy", 2) == 2);
    CHECK(readExact(*t, (uint8_t*)b, 2, 1000));
    ::close(master);
    for (int i = 0; i < 1000 && t->isOpen(); ++i) { CHECK(t->read(b, sizeof b) == 0); sleepMs(1); }
    CHECK(!t->isOpen());
    CHECK(t->error().find("débranché") != std::string::npos);
}

void testPty() {
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(master >= 0);
    if (master < 0) return;
    CHECK(grantpt(master) == 0 && unlockpt(master) == 0);
    std::string path = ptsname(master), error;
    auto t = openSerial(path, 115200, error);
    CHECK(t != nullptr);
    if (!t) { std::printf("%s\n", error.c_str()); ::close(master); return; }

    auto send = [&](const std::string& s) { return ::write(master, s.data(), s.size()) == (ssize_t)s.size(); };
    auto speed = [&] { termios tio{}; tcgetattr(master, &tio); return cfgetospeed(&tio); };
    uint8_t b[8] = {};

    CHECK(send("abcd"));
    CHECK(readExact(*t, b, 4, 1000));
    CHECK(std::string((char*)b, 4) == "abcd");

    CHECK(speed() == B115200);
    CHECK(t->setBaud(57600));
    CHECK(speed() == B57600);
    CHECK(t->setBaud(1200));
    CHECK(speed() == B1200);
    CHECK(t->setBaud(115200));
    CHECK(speed() == B115200);
    CHECK(t->isOpen());

    CHECK(send("stale"));
    sleepMs(20);
    t->flushInput();
    CHECK(readSome(*t, b, sizeof b, 30) == 0);

    // still raw and working in both directions: no byte is translated
    const uint8_t raw[] = {0x00, 0x0D, 0x0A, 0x11, 0x13, 0xFF, 0x03, 0xC0};
    CHECK(send(std::string((const char*)raw, 8)));
    CHECK(readExact(*t, b, 8, 1000));
    CHECK(std::equal(raw, raw + 8, b));
    CHECK(writeAll(*t, raw, 8));
    uint8_t m[8] = {};
    size_t n = 0;
    while (n < 8) {
        ssize_t k = ::read(master, m + n, 8 - n);
        if (k <= 0) break;
        n += (size_t)k;
    }
    CHECK(n == 8 && std::equal(raw, raw + 8, m));

    (void)t->setLines(false, false);   // no lines here: must fail cleanly
    CHECK(t->isOpen());

    t->close();
    CHECK(!t->setBaud(9600));
    CHECK(!t->setLines(true, true));
    t->flushInput();
    ::close(master);
}
#endif

void testJob() {
    FlashJob job;
    CHECK(job.state() == FlashJob::State::Idle);
    CHECK(job.progress() == 0.0f && job.stage().empty() && job.error().empty());
    job.cancel();   // nothing to cancel

    std::atomic<bool> go{false};
    CHECK(job.startTask([&](FlashProgress& p, std::string&) {
        p.setStage("Écriture…");
        p.fraction = 0.5f;
        while (!go) sleepMs(1);
        return true;
    }));
    for (int i = 0; i < 2000 && job.progress() < 0.5f; ++i) sleepMs(1);
    CHECK(job.state() == FlashJob::State::Running);
    CHECK(job.stage() == "Écriture…");
    CHECK(!job.startTask([](FlashProgress&, std::string&) { return true; }));   // busy
    go = true;
    CHECK(waitEnd(job) == FlashJob::State::Done);
    CHECK(job.progress() == 1.0f && job.error().empty());

    // the same object serves again; the error of the task is kept
    CHECK(job.startTask([](FlashProgress&, std::string& e) { e = "raison"; return false; }));
    CHECK(waitEnd(job) == FlashJob::State::Failed);
    CHECK(job.error() == "raison");

    CHECK(job.startTask([](FlashProgress&, std::string&) -> bool { throw std::runtime_error("x"); }));
    CHECK(waitEnd(job) == FlashJob::State::Failed);
    CHECK(!job.error().empty());

    auto untilCancelled = [](FlashProgress& p, std::string&) {
        while (!p.cancel) sleepMs(1);
        return false;
    };
    CHECK(job.startTask(untilCancelled));
    job.cancel();
    CHECK(waitEnd(job) == FlashJob::State::Failed);
    CHECK(job.error().find("annulée") != std::string::npos);

    BoardProfile p;
    p.label = "Carte";
    CHECK(job.start("/dev/no-such-port", p));   // no image
    CHECK(waitEnd(job) == FlashJob::State::Failed);
    CHECK(job.error().find("Carte") != std::string::npos);
    static const uint8_t image[2] = {1, 2};
    p.segments.push_back({0, image, 2});
    CHECK(job.start("/dev/no-such-port", p));   // no port
    CHECK(waitEnd(job) == FlashJob::State::Failed);
    CHECK(job.error().find("no-such-port") != std::string::npos);

    FlashJob abandoned;   // destroyed while running: cancels and joins
    CHECK(abandoned.startTask(untilCancelled));
}

} // namespace

int main() {
    testDefaults();
    testPorts();
#if !defined(_WIN32)
    testPty();
    testUnplugged();
    testUploadOnPty();
#endif
    testJob();
    return report("transport");
}
