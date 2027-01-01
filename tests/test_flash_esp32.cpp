// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Upload to ESP32 boards, against a simulated ROM loader.
#include "Flasher.h"
#include "check.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <thread>

using namespace exao;

namespace {

using Bytes = std::vector<uint8_t>;

uint32_t word(const Bytes& b, size_t at) {
    return (uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
}

// Small MD5, written apart from the one under test and checked below.
std::string md5(Bytes m) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int R[16] = {7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21};
    uint64_t bits = (uint64_t)m.size() * 8;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 0; i < 8; ++i) m.push_back((uint8_t)(bits >> (8 * i)));
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    for (size_t at = 0; at < m.size(); at += 64) {
        uint32_t v[4] = {h[0], h[1], h[2], h[3]};
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t b = v[1], c = v[2], d = v[3], f, g;
            if (i < 16)      { f = d ^ (b & (c ^ d)); g = i; }
            else if (i < 32) { f = c ^ (d & (b ^ c)); g = (5 * i + 1) & 15; }
            else if (i < 48) { f = b ^ c ^ d;         g = (3 * i + 5) & 15; }
            else             { f = c ^ (b | ~d);      g = (7 * i) & 15; }
            uint32_t x = v[0] + f + K[i] + word(m, at + 4 * g);
            int r = R[(i / 16) * 4 + i % 4];
            v[0] = d; v[3] = c; v[2] = b; v[1] = b + (x << r | x >> (32 - r));
        }
        for (int i = 0; i < 4; ++i) h[i] += v[i];
    }
    std::string out;
    char two[3];
    for (uint32_t w : h)
        for (int i = 0; i < 4; ++i) {
            std::snprintf(two, sizeof two, "%02x", (unsigned)(w >> (8 * i) & 255));
            out += two;
        }
    return out;
}

// The loader in the ROM of an ESP32, seen from its serial port: it refuses
// whatever the real one would, and counts what should not have happened.
class MockRom : public Transport {
public:
    // behaviour
    bool hasLines = true;         // DTR/RTS wired to EN and GPIO0
    bool gpio0Wired = true;       // else only EN is
    bool bootButton = false;      // GPIO0 held low by hand
    bool inLoader = false;        // state at the start
    bool mute = false;            // never replies
    bool deaf = false;            // starts the loader but receives nothing
    int maxBaud = 921600;         // above, the link does not work
    bool hostRefuses = false;     // the port does not know the higher speeds
    uint32_t magic = 0x00F01D83;
    int securityId = -1;          // reply to GET_SECURITY_INFO, -1 = unknown command
    bool encryptedArg = false;
    uint32_t flashPins = 0;       // where the flash is: the only value of SPI_ATTACH that reaches it
    int badChecksums = 0;         // blocks still to be damaged on the way
    int lostReplies = 0;          // FLASH_DATA replies still to be lost
    int corruptWrites = 0;        // blocks still to be written wrongly (-1 = all)
    bool corruptOnlyFast = false; // only above 115200 bauds
    int unplugAtBlock = -1;
    std::function<void(int)> onBlock;
    std::map<uint32_t, uint32_t> regs;

    // observations
    Bytes flash = Bytes(4u << 20, 0x5A);
    bool running = false;         // the program in flash was started
    int protocolErrors = 0;
    int blocks = 0, begins = 0, resets = 0;
    int hostBaud = 115200, chipBaud = 115200;
    bool dtr = true, rts = true;  // as openSerial() leaves them
    bool attached = false, paramsSet = false;

    bool isOpen() const override { return open_; }
    size_t read(char* buffer, size_t max) override {
        // in small pieces, as a real port does
        size_t n = std::min({max, out_.size(), (size_t)7});
        std::memcpy(buffer, out_.data(), n);
        out_.erase(0, n);
        return n;
    }
    bool write(const std::string& data) override {
        if (!open_) return false;
        for (char c : data) receive((uint8_t)c);
        return open_;
    }
    void close() override { open_ = false; }
    std::string description() const override { return "mock"; }
    bool setBaud(int baud) override {
        if (!hasLines || (hostRefuses && baud > 115200)) return false;
        hostBaud = baud;
        return true;
    }
    bool setLines(bool d, bool r) override {
        if (!hasLines) return false;
        bool wasReset = rts && !dtr;
        dtr = d; rts = r;
        bool en = !(rts && !dtr), io0 = !(gpio0Wired && dtr && !rts) && !bootButton;
        if (wasReset && en) { pendingStart_ = true; }
        // the capacitor on EN delays the start: GPIO0 is read a little later
        if (pendingStart_ && en) { start(io0); pendingStart_ = false; }
        return true;
    }
    void flushInput() override { out_.clear(); }

private:
    bool open_ = true, pendingStart_ = false;
    std::string out_;
    Bytes frame_;
    bool inFrame_ = false, escaped_ = false;
    uint32_t beginAddress_ = 0, beginSize_ = 0, beginBlocks_ = 0, nextSeq_ = 0;
    bool writing_ = false;

    void start(bool gpio0) {
        ++resets;
        chipBaud = 115200;
        inFrame_ = false;
        attached = paramsSet = writing_ = false;
        inLoader = !gpio0;
        running = gpio0;
        if (mute) return;
        out_ += "ets Jul 29 2019 12:21:46\r\n\r\nrst:0x1 (POWERON_RESET),boot:";
        out_ += inLoader ? "0x3 (DOWNLOAD_BOOT(UART0/UART1/SDIO_REI_REO_V2))\r\nwaiting for download\r\n"
                         : "0x13 (SPI_FAST_FLASH_BOOT)\r\n";
    }
    void receive(uint8_t b) {
        if (!inLoader || mute || deaf || hostBaud != chipBaud || chipBaud > maxBaud) return;
        if (b == 0xC0) {
            if (inFrame_ && !frame_.empty()) { inFrame_ = false; request(frame_); }
            else { inFrame_ = true; frame_.clear(); escaped_ = false; }
        } else if (inFrame_) {
            if (escaped_) {
                escaped_ = false;
                if (b != 0xDC && b != 0xDD) ++protocolErrors;
                frame_.push_back(b == 0xDC ? 0xC0 : 0xDB);
            } else if (b == 0xDB) escaped_ = true;
            else frame_.push_back(b);
        } else ++protocolErrors;
    }
    void reply(uint8_t op, uint32_t value, int error = 0, const std::string& data = "") {
        Bytes r = {1, op, (uint8_t)(data.size() + 4), 0};
        for (int i = 0; i < 4; ++i) r.push_back((uint8_t)(value >> (8 * i)));
        r.insert(r.end(), data.begin(), data.end());
        r.insert(r.end(), {(uint8_t)(error ? 1 : 0), (uint8_t)error, 0, 0});
        out_ += (char)0xC0;
        for (uint8_t b : r) {
            if (b == 0xC0) out_ += "\xDB\xDC";
            else if (b == 0xDB) out_ += "\xDB\xDD";
            else out_ += (char)b;
        }
        out_ += (char)0xC0;
    }
    bool sized(const Bytes& f, size_t n) {
        if (f.size() == 8 + n) return true;
        ++protocolErrors;
        reply(f[1], 0, 5);
        return false;
    }
    void request(const Bytes f) {
        if (f.size() < 8 || f[0] != 0 || (size_t)(f[2] | f[3] << 8) != f.size() - 8) { ++protocolErrors; return; }
        uint8_t op = f[1];
        if (running) ++protocolErrors;
        switch (op) {
            case 0x08: {
                bool ok = f.size() == 44 && word(f, 8) == 0x20120707;
                for (size_t i = 12; i < f.size(); ++i) ok = ok && f[i] == 0x55;
                if (!ok) ++protocolErrors;
                else for (int i = 0; i < 8; ++i) reply(op, 0x20120707);
                break;
            }
            case 0x0A:
                if (sized(f, 4)) reply(op, word(f, 8) == 0x40001000 ? magic : regs[word(f, 8)]);
                break;
            case 0x09:
                if (sized(f, 16)) {
                    uint32_t& r = regs[word(f, 8)];
                    r = (r & ~word(f, 16)) | (word(f, 12) & word(f, 16));
                    reply(op, 0);
                }
                break;
            case 0x0B: if (sized(f, 24)) { paramsSet = word(f, 12) >= (4u << 20); reply(op, 0); } break;
            case 0x0D: if (sized(f, 8)) { attached = word(f, 8) == flashPins && word(f, 12) == 0; reply(op, 0); } break;
            case 0x0F:
                if (sized(f, 8)) {
                    // the reply leaves at the former speed; the mock has delivered it already
                    reply(op, 0);
                    chipBaud = 0;
                    for (int b : {115200, 460800, 921600})
                        if (std::fabs((double)word(f, 8) / b * believedClock() - 1) < 0.01) chipBaud = b;
                }
                break;
            case 0x14:
                if (securityId < 0) reply(op, 0, 5);
                else { std::string d(20, '\0'); d[12] = (char)securityId; reply(op, 0, 0, d); }
                break;
            case 0x02: begin(f); break;
            case 0x03: data(f); break;
            case 0x04: if (sized(f, 4)) { reply(op, 0); if (word(f, 8) == 0) { running = true; inLoader = false; } } break;
            case 0x13:
                if (sized(f, 16)) {
                    uint32_t at = word(f, 8), n = word(f, 12);
                    if (!attached || at + n > flash.size()) reply(op, 0, 9);
                    else reply(op, 0, 0, md5(Bytes(flash.begin() + at, flash.begin() + at + n)));
                }
                break;
            default: ++protocolErrors; reply(op, 0, 5);
        }
    }
    // Ratio between the true speed and the one asked for.
    double believedClock() {
        uint32_t noted = regs[0x3FF480B4] & 0xFFFF;
        return noted ? 40e6 / (noted * 4096.0) : 1.0;
    }
    void begin(const Bytes& f) {
        if (!sized(f, encryptedArg ? 20 : 16)) return;
        beginSize_ = word(f, 8); beginBlocks_ = word(f, 12); beginAddress_ = word(f, 20);
        ++begins;
        if (!attached || !paramsSet || word(f, 16) != 1024 || beginAddress_ % 4096 ||
            beginBlocks_ != (beginSize_ + 1023) / 1024 || beginAddress_ + beginSize_ > flash.size()) {
            ++protocolErrors;
            reply(2, 0, 6);
            return;
        }
        for (uint32_t a = beginAddress_; a < beginAddress_ + (beginSize_ + 4095) / 4096 * 4096; ++a) flash[a] = 0xFF;
        nextSeq_ = 0;
        writing_ = true;
        reply(2, 0);
    }
    void data(const Bytes& f) {
        if (!sized(f, 16 + 1024)) return;
        uint8_t sum = 0xEF;
        for (size_t i = 24; i < f.size(); ++i) sum ^= f[i];
        if (word(f, 4) != sum || word(f, 8) != 1024) { ++protocolErrors; reply(3, 0, 7); return; }
        uint32_t seq = word(f, 12);
        if (!writing_ || seq != nextSeq_ || seq >= beginBlocks_) { ++protocolErrors; reply(3, 0, 5); return; }
        // as the real ROM does: the refused block is counted all the same
        if (badChecksums > 0) { --badChecksums; ++nextSeq_; reply(3, 0, 7); return; }
        ++nextSeq_;
        ++blocks;
        if (blocks == unplugAtBlock) { open_ = false; return; }
        for (uint32_t i = 0; i < 1024; ++i) flash[beginAddress_ + seq * 1024 + i] &= f[24 + i];   // erased bits only
        if (corruptWrites != 0 && (!corruptOnlyFast || chipBaud > 115200)) {
            if (corruptWrites > 0) --corruptWrites;
            flash[beginAddress_ + seq * 1024 + 17] ^= 0x04;
        }
        if (lostReplies > 0) --lostReplies;
        else reply(3, 0);
        if (onBlock) onBlock(blocks);
    }
};

struct Image {
    Bytes boot, table, app;
    BoardProfile profile;
    explicit Image(const char* chip = "esp32", uint32_t bootAddress = 0x1000) {
        uint32_t x = 12345;
        auto fill = [&x](Bytes& b, size_t n) {
            b.resize(n);
            for (auto& v : b) { x = x * 1103515245u + 12345u; v = (uint8_t)(x >> 16); }
            for (size_t i = 0; i + 1 < n; i += 97) { b[i] = 0xC0; b[i + 1] = 0xDB; }   // to be escaped
        };
        fill(boot, 17001);     // last block incomplete, size not a multiple of 4
        fill(table, 3072);
        fill(app, 150016);     // three areas of 64 KiB
        profile.id = profile.chip = chip;
        profile.label = "Carte d'essai";
        profile.protocol = FlashProtocol::EspRom;
        profile.baud = 460800;
        profile.sketchBaud = 9600;
        profile.segments = {{bootAddress, boot.data(), boot.size()}, {0x8000, table.data(), table.size()},
                            {0x10000, app.data(), app.size()}};
    }
    bool writtenTo(const MockRom& m) const {
        for (const auto& s : profile.segments)
            if (std::memcmp(m.flash.data() + s.address, s.data, s.size) != 0) return false;
        return true;
    }
};

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

void testMd5() {   // the reference digests of RFC 1321, for the mock
    auto of = [](const std::string& s) { return md5(Bytes(s.begin(), s.end())); };
    CHECK(of("") == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(of("message digest") == "f96b697d7cb7938d525a2f31aaf161d0");
    CHECK(of("12345678901234567890123456789012345678901234567890123456789012345678901234567890") ==
          "57edf4a22be3c955ac49da2e2107b67a");
}

void testSuccess() {
    Image image;
    MockRom rom;
    FlashProgress progress;
    std::string error;
    CHECK(flashEsp32(rom, image.profile, progress, error));
    CHECK(error.empty());
    CHECK(image.writtenTo(rom));
    CHECK(rom.protocolErrors == 0);
    CHECK(rom.blocks == 17 + 3 + 147);
    CHECK(rom.begins == 1 + 1 + 3);
    CHECK(rom.flash[0xFFF] == 0x5A && rom.flash[0xF000] == 0x5A);   // nothing else touched
    CHECK(rom.running);
    CHECK(!rom.dtr && !rom.rts);
    CHECK(rom.hostBaud == 9600);
    CHECK(rom.isOpen());
    CHECK(progress.fraction > 0.9f);
}

// Every length of the last MD5 block, against the digest of the mock.
void testLengths() {
    Image image;
    for (size_t n : {1, 55, 56, 57, 63, 64, 65, 119, 120, 1023, 1024, 1025}) {
        MockRom rom;
        FlashProgress progress;
        std::string error;
        image.profile.segments = {{0x1000, image.app.data(), n}};
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.protocolErrors == 0);
    }
}

void testSpeed() {
    std::string error;
    Image image;
    {   // the speed really changes, with the error of the crystal measurement compensated
        MockRom rom;
        rom.regs[0x3FF480B4] = 0x27102710;   // 40.96 MHz instead of 40
        int seen = 0;
        rom.onBlock = [&](int) { seen = rom.chipBaud; };
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(seen == 460800 && image.writtenTo(rom));
        CHECK(rom.resets == 2);
    }
    {   // the link does not work at the higher speed
        MockRom rom;
        rom.maxBaud = 115200;
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.running && rom.resets == 3);
    }
    {   // it damages the data at the higher speed: caught, and done again
        MockRom rom;
        rom.corruptWrites = -1;
        rom.corruptOnlyFast = true;
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.running);
    }
    {   // the port does not know that speed: the chip is not asked
        MockRom rom;
        rom.hostRefuses = true;
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.resets == 2);
    }
}

void testNoLines() {   // a link without DTR/RTS, the loader already started
    Image image;
    MockRom rom;
    rom.hasLines = false;
    rom.inLoader = true;
    FlashProgress progress;
    std::string error;
    CHECK(flashEsp32(rom, image.profile, progress, error));
    CHECK(image.writtenTo(rom) && rom.running && rom.protocolErrors == 0);
}

// Flash inside the package, on pins given by the eFuses.
void testFlashPins() {
    struct Case { uint32_t r3, r5, pins; };
    const Case cases[] = {
        {11u << 4, 6 | 17 << 5 | 8 << 10 | 16 << 15, 0x0B408446},                        // ESP32-U4WDH
        {0xFFFFFE0Fu | 11u << 4, 0xFFF00000u | 6 | 17 << 5 | 8 << 10 | 16 << 15, 0x0B408446},   // other bits set
        {0xFFFFFE0Fu, 0xFFF00000u, 0},                                                   // usual pins
    };
    for (const Case& c : cases) {
        Image image;
        MockRom rom;
        rom.regs[0x3FF5A00C] = c.r3;
        rom.regs[0x3FF5A014] = c.r5;
        rom.flashPins = c.pins;
        FlashProgress progress;
        std::string error;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.running && rom.protocolErrors == 0);
    }
}

// The C3 on its native USB port: the variable that tells it depends on the revision.
void testC3Watchdogs() {
    struct Case { uint32_t w3, w5, variable; bool usb; };
    const Case cases[] = {
        {3u << 18, 0, 0x3FCDF07C, true},                   // v0.3
        {4u << 18, 0, 0x3FCDF07C, true},                   // v0.4
        {0, 1u << 24, 0x3FCDF07C, true},                   // v1.0
        {1u << 18, 1u << 24, 0x3FCDF078, true},            // v1.1
        {0, 1u << 24 | 1u << 23, 0x3FCDF078, true},        // v1.8
        {1u << 18, 1u << 24, 0x3FCDF07C, false},           // v1.1, by a USB-serial circuit
    };
    for (const Case& c : cases) {
        Image image("esp32c3", 0);
        MockRom rom;
        rom.magic = 0x4361606F;
        rom.encryptedArg = true;
        rom.regs[0x60008850] = c.w3;
        rom.regs[0x60008858] = c.w5;
        rom.regs[c.variable] = 3;
        rom.regs[0x60008090] = 0x1234;
        FlashProgress progress;
        std::string error;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.running && rom.protocolErrors == 0);
        CHECK(rom.regs[0x60008090] == (c.usb ? 0u : 0x1234u));               // watchdog stopped
        CHECK(((rom.regs[0x600080AC] & 0x80000000u) != 0) == c.usb);         // the other feeds itself
    }
}

void testOtherChips() {
    std::string error;
    {
        Image image("esp32s3", 0);
        MockRom rom;
        rom.magic = 9;
        rom.encryptedArg = true;
        rom.regs[0x3FCEF14C] = 4;   // connected by the native USB port
        rom.regs[0x60008098] = 0x1234;
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.running && rom.protocolErrors == 0);
        CHECK(rom.regs[0x60008098] == 0);                     // watchdog stopped
        CHECK((rom.regs[0x600080B4] & 0x80000000u) != 0);
    }
    {
        Image image("esp32c3", 0);
        MockRom rom;
        rom.magic = 0x12345678;     // a revision not listed, recognised by its identifier
        rom.securityId = 5;
        rom.encryptedArg = true;
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.running && rom.protocolErrors == 0);
    }
}

void testWrongChip() {
    Image image;
    for (uint32_t magic : {0x9u, 0xFFF0C101u, 0xDEADBEEFu}) {
        MockRom rom;
        rom.magic = magic;
        FlashProgress progress;
        std::string error;
        CHECK(!flashEsp32(rom, image.profile, progress, error));
        CHECK(has(error, magic == 9 ? "ESP32-S3" : magic == 0xDEADBEEFu ? "0xDEADBEEF" : "ESP8266"));
        CHECK(rom.begins == 0);
    }
}

void testNoConnection() {
    // these end by time-outs: all at once
    enum { Mute, Deaf, NoLines, NoGpio0, Button, Count };
    std::string errors[Count];
    bool ok[Count] = {};
    std::vector<std::thread> threads;
    for (int k = 0; k < Count; ++k)
        threads.emplace_back([k, &errors, &ok] {
            Image image;
            MockRom rom;
            rom.mute = k == Mute;
            rom.deaf = k == Deaf;
            rom.hasLines = k != NoLines;
            rom.gpio0Wired = k != NoGpio0 && k != Button;
            rom.bootButton = k == Button;
            FlashProgress progress;
            ok[k] = flashEsp32(rom, image.profile, progress, errors[k]) && image.writtenTo(rom);
        });
    for (auto& t : threads) t.join();
    CHECK(!ok[Mute] && has(errors[Mute], "ne répond pas") && has(errors[Mute], "BOOT"));
    CHECK(!ok[Deaf] && has(errors[Deaf], "RX"));
    CHECK(!ok[NoLines] && has(errors[NoLines], "ne répond pas"));
    CHECK(!ok[NoGpio0] && has(errors[NoGpio0], "mode programmation") && has(errors[NoGpio0], "BOOT"));
    CHECK(ok[Button]);   // what the messages advise does work
}

void testWriteFaults() {
    Image image;
    std::string error;
    {   // blocks damaged on the way: their area is written again
        MockRom rom;
        rom.badChecksums = 3;
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.begins == 5 + 3 && rom.protocolErrors == 0);
    }
    {   // a lost reply: the area is erased and written again
        MockRom rom;
        rom.lostReplies = 1;
        FlashProgress progress;
        CHECK(flashEsp32(rom, image.profile, progress, error));
        CHECK(image.writtenTo(rom) && rom.begins == 6);
    }
    {   // every block is stored wrongly: only the digest can tell
        MockRom rom;
        rom.corruptWrites = -1;
        FlashProgress progress;
        CHECK(!flashEsp32(rom, image.profile, progress, error));
        CHECK(has(error, "ne correspond pas"));
        CHECK(!rom.running);
    }
    {
        MockRom rom;
        rom.unplugAtBlock = 30;
        FlashProgress progress;
        CHECK(!flashEsp32(rom, image.profile, progress, error));
        CHECK(has(error, "liaison") && has(error, "coupée"));
    }
}

void testCancel() {
    Image image;
    {
        MockRom rom;
        FlashProgress progress;
        rom.onBlock = [&](int n) { if (n == 25) progress.cancel = true; };
        std::string error;
        CHECK(!flashEsp32(rom, image.profile, progress, error));
        CHECK(rom.blocks == 25);
        CHECK(has(error, "annulée"));
    }
    {
        MockRom rom;
        FlashProgress progress;
        progress.cancel = true;
        std::string error;
        CHECK(!flashEsp32(rom, image.profile, progress, error));
        CHECK(rom.blocks == 0 && has(error, "annulée"));
    }
}

void testBadProfile() {
    std::string error;
    MockRom rom;
    FlashProgress progress;
    Image image("esp32p4");
    CHECK(!flashEsp32(rom, image.profile, progress, error) && has(error, "esp32p4"));
    Image shifted;
    shifted.profile.segments[0].address = 0x1004;   // not on a sector
    CHECK(!flashEsp32(rom, shifted.profile, progress, error) && has(error, "incorrect"));
    Image empty;
    empty.profile.segments.clear();
    CHECK(!flashEsp32(rom, empty.profile, progress, error));
    CHECK(rom.resets == 0);
}

} // namespace

int main() {
    testMd5();
    testSuccess();
    testLengths();
    testSpeed();
    testNoLines();
    testFlashPins();
    testC3Watchdogs();
    testOtherChips();
    testWrongChip();
    testNoConnection();
    testWriteFaults();
    testCancel();
    testBadProfile();
    return report("flash_esp32");
}
