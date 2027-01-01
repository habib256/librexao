// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Upload to AVR boards, against simulated bootloaders.
//
// The mocks keep a flash memory and are as strict as the real programs: a
// framing mistake makes them go silent until the next reset.
#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <future>

#include "Flasher.h"
#include "check.h"

using namespace exao;

namespace exao {
// FlashAvr.cpp
std::string findBootloaderPort(const PortInfo& touched, bool vanished, const std::vector<PortInfo>& before,
                               const std::vector<PortInfo>& now);
}

namespace {

using Bytes = std::vector<uint8_t>;

class MockBoard : public Transport {
public:
    Bytes flash;
    uint8_t sig[3];
    int baud = 115200;          // speed of the port
    int bootBaud = 115200;      // speed of the bootloader
    int resets = 0;
    int writes = 0;             // pages written
    bool running = false;       // the installed program was started
    bool badFrame = false;      // something malformed was received
    int corruptWrites = 0;      // number of page writes to spoil
    int dieAfterWrites = -1;    // cable pulled after that many pages
    int hushAfterWrites = -1;   // the same, noticed only by the next reset
    FlashProgress* cancelOn = nullptr;   // cancels at the third page written

    MockBoard(size_t size, std::initializer_list<uint8_t> signature) : flash(size, 0xA5) {
        std::copy(signature.begin(), signature.end(), sig);
    }

    bool isOpen() const override { return open_; }
    size_t read(char* buffer, size_t max) override {
        size_t n = 0;
        while (n < max && !out_.empty()) { buffer[n++] = (char)out_.front(); out_.pop_front(); }
        return n;
    }
    bool write(const std::string& data) override {
        if (!open_) return false;
        if (hushed_) return true;
        for (char c : data) {
            if (!listening_) continue;
            if (baud != bootBaud) { fail(); reply({0xF8, 0x00}); continue; }   // noise
            receive((uint8_t)c);
        }
        return open_;
    }
    void close() override { open_ = false; }
    std::string error() const override { return open_ ? "" : "débranché"; }
    std::string description() const override { return "mock"; }
    bool setBaud(int b) override { baud = b; return true; }
    bool setLines(bool dtr, bool) override {
        if (hushed_) { open_ = false; return false; }
        if (dtr && !dtr_) {
            ++resets;
            listening_ = true;
            running = false;
            out_.clear();
            restart();
        }
        dtr_ = dtr;
        return true;
    }
    void flushInput() override { out_.clear(); }

protected:
    bool open_ = true, dtr_ = true, listening_ = false, hushed_ = false;
    std::deque<uint8_t> out_;

    virtual void restart() = 0;
    virtual void receive(uint8_t b) = 0;
    void reply(const Bytes& b) { out_.insert(out_.end(), b.begin(), b.end()); }
    void fail() { badFrame = true; listening_ = false; }
    void start() { running = true; listening_ = false; }
    void program(size_t address, const uint8_t* data, size_t n) {
        if (address + n > flash.size()) { fail(); return; }
        std::copy_n(data, n, flash.begin() + (std::ptrdiff_t)address);
        if (corruptWrites > 0) { --corruptWrites; flash[address + 5] ^= 0x10; }
        ++writes;
        if (writes == dieAfterWrites) open_ = false;
        if (writes == hushAfterWrites) hushed_ = true;
        if (cancelOn && writes == 3) cancelOn->cancel = true;
    }
};

// Optiboot: answers only complete commands, and restarts on anything else.
class MockOptiboot : public MockBoard {
public:
    using MockBoard::MockBoard;
    size_t page = 128;
    int deafMs = 0;             // blinks first, with 2 bytes of buffer
protected:
    Bytes in_;
    size_t address_ = 0;
    std::chrono::steady_clock::time_point ready_;
    Bytes buffered_;

    void restart() override {
        in_.clear();
        buffered_.clear();
        ready_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(deafMs);
    }
    size_t read(char* buffer, size_t max) override {
        if (listening_ && std::chrono::steady_clock::now() >= ready_ && !buffered_.empty()) {
            Bytes b;
            b.swap(buffered_);
            for (uint8_t c : b) if (listening_) handle(c);
        }
        return MockBoard::read(buffer, max);
    }
    void receive(uint8_t b) override {
        if (std::chrono::steady_clock::now() < ready_) {
            if (buffered_.size() < 2) buffered_.push_back(b);
            return;
        }
        handle(b);
    }
    void handle(uint8_t b) {
        in_.push_back(b);
        size_t need = 2;
        switch (in_[0]) {
            case 0x55: need = 4; break;
            case 0x74: need = 5; break;
            case 0x64: need = in_.size() >= 3 ? 5u + ((size_t)in_[1] << 8 | in_[2]) : 5; break;
            default: break;
        }
        if (in_.size() < need) return;
        Bytes c;
        c.swap(in_);
        if (c.back() != 0x20) { fail(); return; }
        Bytes answer = {0x14};
        switch (c[0]) {
            case 0x30: case 0x50: break;
            case 0x51: start(); break;
            case 0x75: answer.insert(answer.end(), sig, sig + 3); break;
            case 0x55: address_ = 2u * (c[1] | (size_t)c[2] << 8); break;
            case 0x64: {
                size_t n = c.size() - 5;
                if (n != page || c[3] != 'F' || address_ % page) { fail(); return; }
                program(address_, c.data() + 4, n);
                break;
            }
            case 0x74: {
                size_t n = (size_t)c[1] << 8 | c[2];
                if (c[3] != 'F' || address_ + n > flash.size()) { fail(); return; }
                answer.insert(answer.end(), flash.begin() + (std::ptrdiff_t)address_,
                              flash.begin() + (std::ptrdiff_t)(address_ + n));
                break;
            }
            default: fail(); return;
        }
        answer.push_back(0x10);
        reply(answer);
    }
};

// Bootloader of the Mega 2560, with its erasing that follows the number of
// pages written and not their address, and flash that only clears bits.
class MockMega : public MockBoard {
public:
    using MockBoard::MockBoard;
    bool sawExtended = false;
protected:
    Bytes in_;
    uint8_t expected_ = 0;
    size_t address_ = 0, erase_ = 0;

    void restart() override { in_.clear(); expected_ = 0; address_ = erase_ = 0; }
    void receive(uint8_t b) override {
        if (in_.empty() && b != 0x1B) return;
        in_.push_back(b);
        if (in_.size() == 2 && b != 1 && b != expected_) { fail(); return; }
        if (in_.size() == 5 && b != 0x0E) { fail(); return; }
        if (in_.size() < 5) return;
        size_t n = (size_t)in_[2] << 8 | in_[3];
        if (n == 0 || n > 285) { fail(); return; }
        if (in_.size() < n + 6) return;
        uint8_t sum = 0;
        for (uint8_t c : in_) sum ^= c;
        if (sum != 0) { fail(); return; }
        Bytes m(in_.begin() + 5, in_.end() - 1);
        uint8_t number = in_[1];
        in_.clear();
        expected_ = (uint8_t)(number + 1);
        Bytes r = {m[0], 0};
        switch (m[0]) {
            case 0x01: { const char* id = "AVRISP_2"; r.push_back(8); r.insert(r.end(), id, id + 8); break; }
            case 0x10: if (m.size() != 12) { fail(); return; } break;
            case 0x11: start(); break;
            case 0x1B: r.push_back(sig[m[4]]); r.push_back(0); break;
            case 0x06:
                if (m.size() != 5) { fail(); return; }
                sawExtended = (m[1] & 0x80) != 0;
                address_ = (size_t)(((uint32_t)m[1] << 24 | (uint32_t)m[2] << 16 | (uint32_t)m[3] << 8 | m[4]) << 1);
                break;
            case 0x13: {
                size_t size = (size_t)m[1] << 8 | m[2];
                if (m.size() != size + 10 || size != 256 || address_ % 256) { fail(); return; }
                std::fill_n(flash.begin() + (std::ptrdiff_t)erase_, 256, (uint8_t)0xFF);
                erase_ += 256;
                Bytes data(m.begin() + 10, m.end());
                for (size_t i = 0; i < size; ++i) data[i] &= flash[address_ + i];
                program(address_, data.data(), size);
                address_ += size;
                break;
            }
            case 0x14: {
                size_t size = (size_t)m[1] << 8 | m[2];
                r.insert(r.end(), flash.begin() + (std::ptrdiff_t)address_,
                         flash.begin() + (std::ptrdiff_t)(address_ + size));
                r.push_back(0);
                address_ += size;
                break;
            }
            default: r[1] = 0xC0; break;
        }
        Bytes f = {0x1B, number, (uint8_t)(r.size() >> 8), (uint8_t)r.size(), 0x0E};
        f.insert(f.end(), r.begin(), r.end());
        sum = 0;
        for (uint8_t c : f) sum ^= c;
        f.push_back(sum);
        reply(f);
    }
};

// Caterina: one command per USB packet, the rest of the packet is dropped.
class MockCaterina : public MockBoard {
public:
    explicit MockCaterina(size_t size, std::initializer_list<uint8_t> s) : MockBoard(size, s) { listening_ = true; }
    bool write(const std::string& data) override {
        if (!open_) return false;
        if (!listening_) return true;
        Bytes c(data.begin(), data.end());
        size_t used = 1;
        switch (c[0]) {
            case 'S': for (char ch : std::string("CATERIN")) reply({(uint8_t)ch}); break;
            case 's': reply({sig[2], sig[1], sig[0]}); break;
            case 'b': reply({'Y', 0, 128}); break;
            case 'P': case 'L': reply({'\r'}); break;
            case 'E': reply({'\r'}); start(); break;
            case 'A': used = 3; address_ = ((size_t)c.at(1) << 8 | c.at(2)) * 2; reply({'\r'}); break;
            case 'B': {
                size_t n = (size_t)c.at(1) << 8 | c.at(2);
                used = 4 + n;
                if (c.size() != used || n != 128 || c[3] != 'F' || address_ % 128) { fail(); return true; }
                program(address_, c.data() + 4, n);
                address_ += n;
                reply({'\r'});
                break;
            }
            case 'g': {
                size_t n = (size_t)c.at(1) << 8 | c.at(2);
                used = 4;
                if (c.size() != 4 || c[3] != 'F' || address_ + n > flash.size()) { fail(); return true; }
                reply(Bytes(flash.begin() + (std::ptrdiff_t)address_, flash.begin() + (std::ptrdiff_t)(address_ + n)));
                address_ += n;
                break;
            }
            default: reply({'?'}); badFrame = true; break;
        }
        if (c.size() != used) fail();
        return true;
    }
    bool setLines(bool, bool) override { return true; }   // no reset circuit
protected:
    size_t address_ = 0;
    void restart() override {}
    void receive(uint8_t) override {}
};

class Silent : public MockBoard {
public:
    Silent() : MockBoard(1, {0, 0, 0}) {}
protected:
    void restart() override {}
    void receive(uint8_t) override {}
};

Bytes pattern(size_t n) {
    Bytes b(n);
    uint32_t x = 12345;
    for (auto& v : b) { x = x * 1103515245u + 12345u; v = (uint8_t)(x >> 16); }
    return b;
}

BoardProfile profile(FlashProtocol protocol, int page, uint32_t size, std::initializer_list<uint8_t> sig,
                     const Bytes& image) {
    BoardProfile p;
    p.id = "test";
    p.label = "Carte d'essai";
    p.protocol = protocol;
    p.pageSize = page;
    p.flashSize = size;
    std::copy(sig.begin(), sig.end(), p.signature);
    p.segments.push_back({0, image.data(), image.size()});
    return p;
}
BoardProfile unoProfile(const Bytes& image) {
    return profile(FlashProtocol::Stk500v1, 128, 32256, {0x1E, 0x95, 0x0F}, image);
}
BoardProfile megaProfile(const Bytes& image) {
    return profile(FlashProtocol::Stk500v2, 256, 253952, {0x1E, 0x98, 0x01}, image);
}
BoardProfile leonardoProfile(const Bytes& image) {
    return profile(FlashProtocol::Avr109, 128, 28672, {0x1E, 0x95, 0x87}, image);
}

// Image at the start, FF up to the end of its last page, the rest untouched
// beyond `margin` bytes.
bool holds(const MockBoard& b, const Bytes& image, size_t page, size_t margin = 0) {
    size_t end = (image.size() + page - 1) / page * page;
    for (size_t i = 0; i < b.flash.size(); ++i) {
        if (i >= end && i < end + margin) continue;
        uint8_t want = i < image.size() ? image[i] : i < end ? 0xFF : 0xA5;
        if (b.flash[i] != want) return false;
    }
    return true;
}

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

using FlashFunction = bool (*)(Transport&, const BoardProfile&, FlashProgress&, std::string&);

// What must hold for any bootloader.
template <class Board>
void testCommon(const char* name, FlashFunction flash, const BoardProfile& p, const Bytes& image,
                size_t flashSize, std::initializer_list<uint8_t> sig) {
    std::printf("  %s\n", name);
    const size_t page = (size_t)p.pageSize;
    {   // success
        Board b(flashSize, sig);
        FlashProgress progress;
        std::string error = "old";
        bool ok = flash(b, p, progress, error);
        if (!ok) std::printf("%s\n", error.c_str());
        CHECK(ok);
        CHECK(error.empty());
        CHECK(holds(b, image, page));
        CHECK(b.running && !b.badFrame && b.isOpen());
        CHECK(b.writes == (int)((image.size() + page - 1) / page));
        CHECK_NEAR(progress.fraction.load(), 1.0, 1e-6);
        CHECK(!progress.stage().empty());
    }
    {   // one page spoiled on the way: another pass repairs it
        Board b(flashSize, sig);
        b.corruptWrites = 1;
        FlashProgress progress;
        std::string error;
        CHECK(flash(b, p, progress, error));
        CHECK(holds(b, image, page) && b.running);
    }
    {   // worn-out memory
        Board b(flashSize, sig);
        b.corruptWrites = 1000000;
        FlashProgress progress;
        std::string error;
        CHECK(!flash(b, p, progress, error));
        CHECK(has(error, "vérification"));
        CHECK(!b.running);
    }
    {   // another board: nothing written, its program restarted
        Board b(flashSize, {0x1E, 0x94, 0x06});
        FlashProgress progress;
        std::string error;
        CHECK(!flash(b, p, progress, error));
        CHECK(has(error, "ATmega168") && has(error, "Carte d'essai"));
        CHECK(b.writes == 0 && b.running);
    }
    {   // cancelled while writing
        Board b(flashSize, sig);
        FlashProgress progress;
        b.cancelOn = &progress;
        std::string error;
        CHECK(!flash(b, p, progress, error));
        CHECK(has(error, "annulée"));
        CHECK(b.writes == 3 && !b.running);
    }
    {   // cable pulled
        Board b(flashSize, sig);
        b.dieAfterWrites = 2;
        FlashProgress progress;
        std::string error;
        CHECK(!flash(b, p, progress, error));
        CHECK(has(error, "coupée") && has(error, "débranché"));
    }
    if (std::string(name) != "AVR109") {   // that one has no reset at each attempt
        Board b(flashSize, sig);
        b.hushAfterWrites = 2;
        FlashProgress progress;
        std::string error;
        CHECK(!flash(b, p, progress, error));
        CHECK(has(error, "coupée") && has(error, "débranché"));
    }
}

// These wait for real: all at once.
void testSilence() {
    std::printf("  no answer\n");
    static const Bytes image = pattern(300);
    struct Result { bool ok; std::string error; int resets; };
    auto silence = [](FlashFunction flash, BoardProfile p, int cancelAfterMs) {
        Silent b;
        FlashProgress progress;
        Result r;
        std::future<void> canceller;
        if (cancelAfterMs)
            canceller = std::async(std::launch::async, [&] { sleepMs(cancelAfterMs); progress.cancel = true; });
        r.ok = flash(b, p, progress, r.error);
        r.resets = b.resets;
        return r;
    };
    auto begin = std::chrono::steady_clock::now();
    auto a = std::async(std::launch::async, silence, flashAvrStk500v1, unoProfile(image), 0);
    auto b = std::async(std::launch::async, silence, flashAvrStk500v2, megaProfile(image), 0);
    auto c = std::async(std::launch::async, silence, flashAvr109Protocol, leonardoProfile(image), 0);
    auto d = std::async(std::launch::async, silence, flashAvrStk500v1, unoProfile(image), 400);
    Result r = d.get();
    CHECK(!r.ok && has(r.error, "annulée"));
    auto elapsed = std::chrono::steady_clock::now() - begin;
    CHECK(elapsed < std::chrono::seconds(4));   // does not wait for all the timeouts
    for (auto* f : {&a, &b, &c}) {
        r = f->get();
        CHECK(!r.ok && has(r.error, "ne répond pas") && has(r.error, "Carte d'essai"));
        if (f != &c) CHECK(r.resets >= 3);
    }
    CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(60));
}

void testOptibootStart() {
    std::printf("  start of Optiboot and ATmegaBOOT\n");
    const Bytes image = pattern(1000);
    {   // blinks before it listens
        MockOptiboot b(32768, {0x1E, 0x95, 0x0F});
        b.deafMs = 700;
        FlashProgress progress;
        std::string error;
        CHECK(flashAvrStk500v1(b, unoProfile(image), progress, error));
        CHECK(holds(b, image, 128) && !b.badFrame && b.resets == 1);
    }
    {   // old Nano: nothing at the first speed
        MockOptiboot b(32768, {0x1E, 0x95, 0x0F});
        b.bootBaud = 57600;
        BoardProfile p = unoProfile(image);
        p.altBaud = 57600;
        FlashProgress progress;
        std::string error;
        CHECK(flashAvrStk500v1(b, p, progress, error));
        CHECK(holds(b, image, 128) && b.baud == 57600 && b.resets == 2);
    }
}

void testMegaLarge() {
    std::printf("  Mega above 128 KiB\n");
    const Bytes image = pattern(200001);
    MockMega b(262144, {0x1E, 0x98, 0x01});
    FlashProgress progress;
    std::string error;
    CHECK(flashAvrStk500v2(b, megaProfile(image), progress, error));
    CHECK(holds(b, image, 256) && b.sawExtended && !b.badFrame);
}

void testImages() {
    std::printf("  images\n");
    const Bytes one = pattern(200), two = pattern(100);
    FlashProgress progress;
    std::string error;
    {   // two segments: the hole holds FF, pages are written without gaps
        MockMega b(262144, {0x1E, 0x98, 0x01});
        BoardProfile p = megaProfile(one);
        p.segments.push_back({1500, two.data(), two.size()});
        CHECK(flashAvrStk500v2(b, p, progress, error));
        Bytes whole(1600, 0xFF);
        std::copy(one.begin(), one.end(), whole.begin());
        std::copy(two.begin(), two.end(), whole.begin() + 1500);
        CHECK(holds(b, whole, 256));
    }
    auto refused = [&](BoardProfile p, const char* why) {
        MockOptiboot b(32768, {0x1E, 0x95, 0x0F});
        CHECK(!flashAvrStk500v1(b, p, progress, error));
        CHECK(has(error, why) && b.resets == 0);
    };
    const Bytes big = pattern(32257);
    refused(unoProfile(big), "trop gros");
    BoardProfile p = unoProfile(one);
    p.segments[0].address = 0xFFFFFF80u;   // must not wrap around
    refused(p, "trop gros");
    p = unoProfile(one);
    p.pageSize = 0;
    refused(p, "incorrecte");
    p = unoProfile(one);
    p.segments.clear();
    refused(p, "Aucun programme");
}

PortInfo port(const char* id, int vid, int pid) {
    PortInfo p;
    p.id = id;
    p.vid = (uint16_t)vid;
    p.pid = (uint16_t)pid;
    return p;
}

void testBootloaderPort() {
    std::printf("  port of the Leonardo's bootloader\n");
    const PortInfo board = port("COM5", 0x2341, 0x8036), other = port("COM3", 0x1A86, 0x7523);
    const std::vector<PortInfo> before = {other, board};
    CHECK(findBootloaderPort(board, false, before, before).empty());            // not restarted yet
    CHECK(findBootloaderPort(board, true, before, {other}).empty());            // gone
    CHECK(findBootloaderPort(board, true, before, {other, port("COM6", 0x2341, 0x0036)}) == "COM6");
    CHECK(findBootloaderPort(board, false, before, {other, port("COM6", 0x2341, 0x0036)}) == "COM6");
    CHECK(findBootloaderPort(board, false, before, {other, port("COM5", 0x2341, 0x0036)}) == "COM5");   // same name
    CHECK(findBootloaderPort(board, true, before, {other, port("COM7", 0x10C4, 0xEA60)}).empty());      // a stranger
    CHECK(findBootloaderPort(board, true, before, {port("COM7", 0x2341, 0x0043), port("COM8", 0x2341, 0x0036)}) == "COM8");
    const PortInfo clone = port("COM5", 0x1B4F, 0x9206);
    CHECK(findBootloaderPort(clone, true, {clone}, {port("COM6", 0x1B4F, 0x9205)}) == "COM6");
    // the bootloader gave up without having been seen: the sketch is back
    CHECK(findBootloaderPort(board, true, before, before).empty());
    CHECK(findBootloaderPort(board, true, before, {other, port("COM9", 0x2341, 0x8036)}).empty());
    CHECK(findBootloaderPort(board, true, before, {other, port("COM5", 0x2341, 0x0036)}) == "COM5");
    CHECK(findBootloaderPort(clone, true, {clone}, {clone}).empty());
    const PortInfo unknown = port("COM5", 0, 0);
    CHECK(findBootloaderPort(unknown, false, {unknown}, {unknown}).empty());
    CHECK(findBootloaderPort(unknown, true, {unknown}, {unknown}) == "COM5");   // gone and back

    FlashProgress progress;
    std::string error;
    const Bytes image = pattern(100);
    CHECK(!flashAvr109("no-such-port", leonardoProfile(image), progress, error));
    CHECK(has(error, "no-such-port"));
}

} // namespace

int main() {
    const Bytes image = pattern(5001);
    testCommon<MockOptiboot>("STK500v1", flashAvrStk500v1, unoProfile(image), image, 32768, {0x1E, 0x95, 0x0F});
    // more than 256 messages: the sequence number wraps around
    const Bytes longer = pattern(70001);
    testCommon<MockMega>("STK500v2", flashAvrStk500v2, megaProfile(longer), longer, 262144, {0x1E, 0x98, 0x01});
    testCommon<MockCaterina>("AVR109", flashAvr109Protocol, leonardoProfile(image), image, 32768, {0x1E, 0x95, 0x87});
    testOptibootStart();
    testMegaLarge();
    testImages();
    testBootloaderPort();
    testSilence();
    return report("flash_avr");
}
