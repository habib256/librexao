// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Upload to ESP32 boards, through the serial loader of the chip's ROM.
//
// Protocol facts: Espressif, "Serial Protocol" (esptool documentation).
// A request is a SLIP frame: 0, command, length (16 bits), checksum (32 bits),
// data; little-endian. The reply is 1, command, length, value (32 bits), then
// data ended by the status bytes, of which the first is 0 on success.
//
// Choices made here:
//  - Only the loader in ROM is used: no helper program is loaded into RAM.
//  - Images go uncompressed in blocks of 1 KiB, the size that esptool uses
//    with the ROM loaders. The ROM does accept deflated data, but that would
//    need a compressor here, or compressed images in the profiles.
//  - FLASH_BEGIN erases all it announces before it replies, so segments are
//    written by areas of 64 KiB: progress keeps moving, a cancel is answered
//    quickly, and an area that failed can be erased and written again.
//  - The flash size, mode and frequency in the bootloader header are written as
//    they come: arduino-cli already produces them for the board selected, as
//    esptool does with "keep". A size in the header smaller than the real flash
//    is harmless; one larger than it stops the boot, so images built for 4 MB
//    do not suit the rare boards with 2 MB.
#include "Flasher.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace exao {

namespace {

// ── MD5 (RFC 1321) ──────────────────────────────────────────────────────────
std::string md5Hex(const uint8_t* data, size_t size) {
    static const int kShift[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t state[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};

    // the message is the data, then 0x80, zeros, and the length in bits
    uint8_t tail[128] = {};
    size_t whole = size / 64 * 64, rest = size - whole;
    if (rest) std::memcpy(tail, data + whole, rest);
    tail[rest] = 0x80;
    size_t tailSize = rest < 56 ? 64 : 128;
    for (int i = 0; i < 8; ++i) tail[tailSize - 8 + (size_t)i] = (uint8_t)(((uint64_t)size * 8) >> (8 * i));

    auto block = [&state](const uint8_t* p) {
        uint32_t w[16];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t)p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 |
                   (uint32_t)p[4 * i + 3] << 24;
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f = 0;
            int k = 0;
            switch (i / 16) {
                case 0: f = (b & c) | (~b & d); k = i; break;
                case 1: f = (d & b) | (~d & c); k = (5 * i + 1) % 16; break;
                case 2: f = b ^ c ^ d;          k = (3 * i + 5) % 16; break;
                default: f = c ^ (b | ~d);      k = (7 * i) % 16; break;
            }
            uint32_t sine = (uint32_t)std::floor(std::fabs(std::sin((double)(i + 1))) * 4294967296.0);
            uint32_t sum = a + f + sine + w[k];
            int s = kShift[i / 16][i % 4];
            a = d; d = c; c = b;
            b += (sum << s) | (sum >> (32 - s));
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    };
    for (size_t i = 0; i < whole; i += 64) block(data + i);
    for (size_t i = 0; i < tailSize; i += 64) block(tail + i);

    std::string hex;
    for (uint32_t s : state)
        for (int i = 0; i < 4; ++i) {
            char two[3];
            std::snprintf(two, sizeof two, "%02x", (unsigned)((s >> (8 * i)) & 0xFF));
            hex += two;
        }
    return hex;
}

// ── Chips ───────────────────────────────────────────────────────────────────
struct Chip {
    const char* id;         // BoardProfile::chip
    const char* name;
    uint32_t securityId;    // in the reply to GET_SECURITY_INFO; 0 = command unknown to the chip
    bool encryptedArg;      // FLASH_BEGIN takes a fifth word
    // Native USB port (USB-Serial-JTAG): ROM variable telling which port the
    // loader uses, its value for that port, and the watchdogs to keep quiet.
    uint32_t portVar, portUsb;
    uint32_t wdtConfig, wdtProtect, swdConfig, swdProtect;
};

const Chip kChips[] = {
    {"esp32",   "ESP32",    0, false, 0, 0, 0, 0, 0, 0},
    {"esp32s3", "ESP32-S3", 9, true, 0x3FCEF14C, 4, 0x60008098, 0x600080B0, 0x600080B4, 0x600080B8},
    {"esp32c3", "ESP32-C3", 5, true, 0x3FCDF07C, 3, 0x60008090, 0x600080A8, 0x600080AC, 0x600080B0},
};

constexpr uint32_t kMagicReg = 0x40001000;   // holds another value on each chip
struct Magic { uint32_t value; const char* name; };
const Magic kMagics[] = {
    {0x00F01D83, "ESP32"},
    {0x00000009, "ESP32-S3"},
    {0x6921506F, "ESP32-C3"}, {0x1B31506F, "ESP32-C3"}, {0x4881606F, "ESP32-C3"}, {0x4361606F, "ESP32-C3"},
    {0x000007C6, "ESP32-S2"},
    {0x6F51306F, "ESP32-C2"}, {0x7C41A06F, "ESP32-C2"}, {0x0C21E06F, "ESP32-C2"},
    {0x2CE0806F, "ESP32-C6"},
    {0xD7B73E80, "ESP32-H2"},
    {0xFFF0C101, "ESP8266"},
};

const Chip* findChip(const std::string& id) {
    for (const auto& c : kChips)
        if (id == c.id) return &c;
    return nullptr;
}

// ── Loader dialogue ─────────────────────────────────────────────────────────
using Bytes = std::vector<uint8_t>;

enum Command : uint8_t {
    kFlashBegin = 0x02, kFlashData = 0x03, kFlashEnd = 0x04, kSync = 0x08,
    kWriteReg = 0x09, kReadReg = 0x0A, kSpiSetParams = 0x0B, kSpiAttach = 0x0D,
    kChangeBaudrate = 0x0F, kSpiFlashMd5 = 0x13, kGetSecurityInfo = 0x14,
};

constexpr int kTimeoutMs = 3000;
constexpr uint32_t kBlock = 0x400;
constexpr uint32_t kSector = 0x1000;
constexpr uint32_t kArea = 0x10000;

Bytes words(std::initializer_list<uint32_t> values) {
    Bytes out;
    for (uint32_t v : values)
        for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i)));
    return out;
}

uint32_t word(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

class Loader {
public:
    Loader(Transport& t, const BoardProfile& profile, const Chip& chip, FlashProgress& progress)
        : t_(t), profile_(profile), chip_(chip), progress_(progress) {
        for (const auto& s : profile.segments) total_ += s.size;
    }

    bool run(std::string& error) {
        // A long cable or a cheap USB adapter may not stand the higher speed:
        // everything then starts again at the speed of the ROM.
        bool fast = profile_.baud > 0 && profile_.baud != kEspRomBaud && hostAccepts(profile_.baud);
        bool ok = attempt(fast);
        if (!ok && fast && retrySlow_ && !progress_.cancel && t_.isOpen()) {
            t_.setBaud(kEspRomBaud);
            ok = attempt(false);
        }
        if (ok) return true;
        if (progress_.cancel) error = "Programmation annulée.";
        else if (!t_.isOpen())
            error = "La liaison avec la carte a été coupée (" + (t_.error().empty() ? "port fermé" : t_.error()) +
                    "). Vérifier le câble USB, puis recommencer.";
        else error = error_;
        return false;
    }

private:
    struct Reply {
        uint32_t value = 0;
        Bytes data;   // without the status bytes
    };

    Transport& t_;
    const BoardProfile& profile_;
    const Chip& chip_;
    FlashProgress& progress_;
    std::string error_;
    size_t total_ = 0;
    bool hasLines_ = false;
    bool usbPort_ = false;      // connected through the native USB port of the chip
    bool retrySlow_ = false;    // the failure may come from the speed of the link
    int status_ = -1;           // of the last reply; -1 = none

    // SLIP decoder
    Bytes raw_;
    size_t rawPos_ = 0;
    Bytes frame_;
    bool inFrame_ = false, escaped_ = false;
    std::string log_;           // what comes outside the frames: start-up messages

    bool fail(const std::string& why) { error_ = why; return false; }

    bool hostAccepts(int baud) {
        bool ok = t_.setBaud(baud);
        t_.setBaud(kEspRomBaud);
        return ok;
    }

    // Waits, unless the user cancels.
    bool pause(int ms) {
        for (; ms > 0 && !progress_.cancel; ms -= 20) sleepMs(std::min(ms, 20));
        return !progress_.cancel;
    }

    // ── Frames ──────────────────────────────────────────────────────────────
    void dropInput() {
        t_.flushInput();
        uint8_t junk[512];
        for (int i = 0; i < 64 && t_.read(reinterpret_cast<char*>(junk), sizeof junk) > 0; ++i) {}
        raw_.clear();
        rawPos_ = 0;
        frame_.clear();
        inFrame_ = escaped_ = false;
    }

    bool send(const Bytes& packet) {
        Bytes out;
        out.reserve(packet.size() + packet.size() / 32 + 2);
        out.push_back(0xC0);
        for (uint8_t b : packet) {
            if (b == 0xC0) { out.push_back(0xDB); out.push_back(0xDC); }
            else if (b == 0xDB) { out.push_back(0xDB); out.push_back(0xDD); }
            else out.push_back(b);
        }
        out.push_back(0xC0);
        return writeAll(t_, out.data(), out.size());
    }

    bool receive(Bytes& packet, std::chrono::steady_clock::time_point deadline) {
        for (;;) {
            while (rawPos_ < raw_.size()) {
                uint8_t b = raw_[rawPos_++];
                if (!inFrame_) {
                    if (b == 0xC0) { inFrame_ = true; frame_.clear(); escaped_ = false; }
                    else if (log_.size() < 4096) log_ += (char)b;
                } else if (b == 0xC0) {
                    if (frame_.empty()) continue;   // the end of a frame that was cut, then a start
                    inFrame_ = false;
                    packet.swap(frame_);
                    return true;
                } else if (escaped_) {
                    escaped_ = false;
                    if (b == 0xDC) frame_.push_back(0xC0);
                    else if (b == 0xDD) frame_.push_back(0xDB);
                    else inFrame_ = false;          // damaged
                } else if (b == 0xDB) {
                    escaped_ = true;
                } else {
                    frame_.push_back(b);
                }
            }
            if (progress_.cancel || !t_.isOpen()) return false;
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) return false;
            raw_.resize(512);
            raw_.resize(readSome(t_, raw_.data(), raw_.size(), (int)std::min<long long>(left, 50)));
            rawPos_ = 0;
        }
    }

    // Sends a command and waits for its reply, which must hold `dataSize`
    // bytes before the status.
    bool command(uint8_t op, const Bytes& data, Reply& reply, size_t dataSize = 0,
                 int timeoutMs = kTimeoutMs, uint32_t checksum = 0) {
        status_ = -1;
        Bytes packet = {0, op, (uint8_t)data.size(), (uint8_t)(data.size() >> 8)};
        Bytes sum = words({checksum});
        packet.insert(packet.end(), sum.begin(), sum.end());
        packet.insert(packet.end(), data.begin(), data.end());
        if (progress_.cancel || !send(packet)) return false;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (receive(packet, deadline)) {
            // late replies to SYNC, for instance, are skipped
            if (packet.size() < 8 || packet[0] != 1 || packet[1] != op) continue;
            reply.value = word(packet.data() + 4);
            reply.data.assign(packet.begin() + 8, packet.end());
            if (reply.data.size() >= dataSize + 2) {
                status_ = reply.data[dataSize];
                if (status_ != 0) status_ = reply.data[dataSize + 1] ? reply.data[dataSize + 1] : 1;
                reply.data.resize(dataSize);
            } else {   // a refusal comes without the data
                status_ = reply.data.size() >= 2 && reply.data[1] ? reply.data[1] : 1;
            }
            return status_ == 0;
        }
        return false;
    }
    bool command(uint8_t op, const Bytes& data, int timeoutMs = kTimeoutMs, uint32_t checksum = 0) {
        Reply reply;
        return command(op, data, reply, 0, timeoutMs, checksum);
    }

    bool readReg(uint32_t address, uint32_t& value) {
        Reply reply;
        if (!command(kReadReg, words({address}), reply)) return false;
        value = reply.value;
        return true;
    }
    bool writeReg(uint32_t address, uint32_t value, uint32_t mask = 0xFFFFFFFF) {
        return command(kWriteReg, words({address, value, mask, 0}));
    }

    // Detail added to the messages about a command that failed.
    std::string reason() const {
        if (status_ < 0) return " (pas de réponse)";
        char buf[48];
        std::snprintf(buf, sizeof buf, " (erreur 0x%02X signalée par la carte)", (unsigned)status_);
        return buf;
    }

    // ── Connection ──────────────────────────────────────────────────────────
    bool sync(int tries) {
        Bytes data = {0x07, 0x07, 0x12, 0x20};
        data.resize(36, 0x55);   // lets the ROM measure the speed of the link
        for (int i = 0; i < tries && !progress_.cancel; ++i) {
            if (command(kSync, data, 150)) {
                // the ROM answers a SYNC eight times
                Bytes extra;
                auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
                for (int k = 0; k < 7 && receive(extra, deadline); ++k) {}
                return !progress_.cancel;
            }
            if (!pause(50)) break;
        }
        return false;
    }

    // Two transistors link the control lines to the chip: RTS alone holds it in
    // reset (EN low), DTR alone holds GPIO0 low, both or none leave it alone.
    // GPIO0 low when the reset ends starts the loader.
    void resetToLoader(int holdMs) {
        t_.setLines(false, false);
        t_.setLines(true, true);
        t_.setLines(false, true);
        pause(100);
        t_.setLines(true, false);
        pause(holdMs);
        t_.setLines(false, false);
    }
    // The native USB port of the S3 and C3 imitates these transistors, but
    // takes the request for the loader into account before the reset only.
    void resetToLoaderUsb() {
        t_.setLines(false, false);
        pause(100);
        t_.setLines(true, false);
        pause(100);
        t_.setLines(true, true);
        t_.setLines(false, true);
        pause(100);
        t_.setLines(false, false);
    }

    bool connect() {
        progress_.setStage("Connexion à la carte…");
        bool nativeUsb = chip_.portVar != 0;
        hasLines_ = t_.setLines(false, false);
        log_.clear();
        bool sawLoader = false, sawProgram = false;
        const int attempts = hasLines_ ? 7 : 5;
        for (int i = 0; i < attempts; ++i) {
            if (progress_.cancel || !t_.isOpen()) return false;
            if (i == 3) progress_.setStage("Connexion à la carte… maintenir appuyé le bouton BOOT de la carte");
            dropInput();
            if (hasLines_) {
                if (nativeUsb && i % 2 == 0) resetToLoaderUsb();
                // some boards start slowly: hold GPIO0 longer one time out of two
                else resetToLoader((nativeUsb ? i / 2 : i) % 2 == 0 ? 50 : 550);
            }
            // the start-up messages tell in which mode the chip started
            log_.clear();
            if (sync(5)) return true;
            sawLoader = sawLoader || log_.find("waiting for download") != std::string::npos;
            sawProgram = sawProgram || log_.find("FLASH_BOOT") != std::string::npos ||
                         log_.find("flash boot") != std::string::npos;
            if (sawLoader && i >= 2) break;   // trying again will not make it hear
        }
        if (sawLoader)
            return fail("La carte attend bien un programme, mais ne reçoit pas ce que l'ordinateur envoie. "
                        "Débrancher ce qui est relié aux broches RX et TX, ou essayer un autre câble USB.");
        if (sawProgram)
            return fail("La carte redémarre, mais ne passe pas en mode programmation. Recommencer en maintenant "
                        "appuyé le bouton BOOT de la carte jusqu'au début de l'écriture.");
        return fail("La carte ne répond pas. Recommencer en maintenant appuyé le bouton BOOT de la carte jusqu'au "
                    "début de l'écriture. Vérifier aussi que le bon port est choisi et que le câble USB "
                    "transmet les données (certains ne font que recharger).");
    }

    bool identify() {
        uint32_t magic = 0;
        bool known = readReg(kMagicReg, magic);
        std::string name;
        if (known)
            for (const auto& m : kMagics)
                if (m.value == magic) name = m.name;
        if (name.empty() && chip_.securityId) {
            // recent revisions may hold another value; these chips tell who they are
            Reply info;
            if (command(kGetSecurityInfo, {}, info, 20))
                for (const auto& c : kChips)
                    if (c.securityId && c.securityId == word(info.data.data() + 12)) name = c.name;
        }
        if (progress_.cancel) return false;
        if (name.empty()) {
            if (!known) return fail("La carte n'a pas indiqué le modèle de sa puce" + reason() + ".");
            char buf[16];
            std::snprintf(buf, sizeof buf, "0x%08X", (unsigned)magic);
            return fail(std::string("Puce non reconnue (") + buf + ") : ce programme est prévu pour une puce " +
                        chip_.name + ".");
        }
        if (name != chip_.name)
            return fail("Cette carte porte une puce " + name + ", alors que la carte choisie a une puce " +
                        chip_.name + ". Choisir le bon modèle de carte ; rien n'a été modifié.");
        return true;
    }

    // The ROM variable that tells the port in use moved in revision 1.1 of the C3.
    uint32_t portVariable() {
        uint32_t w3 = 0, w5 = 0;   // words of the eFuses that hold the revision
        if (std::string(chip_.id) != "esp32c3" || !readReg(0x60008850, w3) || !readReg(0x60008858, w5))
            return chip_.portVar;
        uint32_t major = (w5 >> 24) & 3, minor = ((w5 >> 23) & 1) << 3 | ((w3 >> 18) & 7);
        return major * 100 + minor >= 101 ? chip_.portVar - 4 : chip_.portVar;
    }

    // On the native USB port the watchdogs keep running after the reset and
    // would restart the chip during the upload.
    void quietWatchdogs() {
        uint32_t port = 0, swd = 0;
        usbPort_ = chip_.portVar && readReg(portVariable(), port) && (port & 0xFF) == chip_.portUsb;
        if (!usbPort_) return;
        writeReg(chip_.wdtProtect, 0x50D83AA1);   // key that unlocks the register
        writeReg(chip_.wdtConfig, 0);
        writeReg(chip_.wdtProtect, 0);
        writeReg(chip_.swdProtect, 0x8F1D312A);
        if (readReg(chip_.swdConfig, swd)) writeReg(chip_.swdConfig, swd | 0x80000000u);   // feeds itself
        writeReg(chip_.swdProtect, 0);
    }

    // The ROM of the ESP32 derives the speed of the port from the frequency it
    // believes its crystal has: the one noted at start-up in an RTC register
    // (in both halves, in units of 4096 Hz), else its measurement against an
    // internal oscillator that drifts. Depending on the revision the former is
    // rounded to 40 or 26 MHz or not. Asking for a speed wrong in the same
    // proportion gives the right one on the line.
    uint32_t speedToAsk(uint32_t baud) {
        uint32_t noted = 0, cali = 0, efuse = 0;
        if (std::string(chip_.id) != "esp32" || !readReg(0x3FF480B4, noted)) return baud;
        double believed = 0;
        if ((noted >> 16) == (noted & 0xFFFF) && noted != 0 && noted != 0xFFFFFFFFu)
            believed = (double)(noted & 0xFFFF) * 4096.0;
        else if (readReg(0x3FF5F06C, cali) && readReg(0x3FF5A010, efuse))
            believed = (double)((cali >> 7) & 0x1FFFFFF) * 15625.0 * (efuse & 0xFF) / 40.0;
        double ratio = believed / (believed > 33e6 ? 40e6 : 26e6);
        return ratio > 0.85 && ratio < 1.15 ? (uint32_t)(baud * ratio) : baud;
    }

    bool speedUp() {
        int baud = profile_.baud;
        if (!command(kChangeBaudrate, words({speedToAsk((uint32_t)baud), 0}))) return false;
        if (!t_.setBaud(baud) || !pause(50)) return false;
        dropInput();   // what came during the change is not readable
        return sync(4);
    }

    // Some ESP32 packages (PICO-D4, U4WDH…) hold the flash memory on other pins,
    // noted in the eFuses. The boot code of the ROM looks them up, its loader
    // does not: it must be told. 0 stands for the usual pins.
    bool attachFlash() {
        uint32_t pins = 0;
        if (std::string(chip_.id) == "esp32") {
            uint32_t r3 = 0, r5 = 0;
            if (!readReg(0x3FF5A00C, r3) || !readReg(0x3FF5A014, r5)) return false;
            uint32_t clk = r5 & 31, q = (r5 >> 5) & 31, d = (r5 >> 10) & 31, cs = (r5 >> 15) & 31;
            uint32_t hd = (r3 >> 4) & 31;
            pins = hd << 24 | cs << 18 | d << 12 | q << 6 | clk;
        }
        return command(kSpiAttach, words({pins, 0}));
    }

    // ── Writing ─────────────────────────────────────────────────────────────
    bool flashBegin(uint32_t size, uint32_t address) {
        Bytes args = words({size, (size + kBlock - 1) / kBlock, kBlock, address});
        if (chip_.encryptedArg) args.resize(args.size() + 4, 0);
        // the area is erased before the reply: 16 sectors, each 0.4 s at worst
        return command(kFlashBegin, args, 15000);
    }

    bool writeArea(const uint8_t* data, uint32_t size, uint32_t address, size_t doneBefore) {
        if (!flashBegin(size, address)) return false;
        for (uint32_t at = 0, sequence = 0; at < size; at += kBlock, ++sequence) {
            uint32_t n = std::min(kBlock, size - at);
            Bytes packet = words({kBlock, sequence, 0, 0});
            packet.insert(packet.end(), data + at, data + at + n);
            packet.resize(16 + kBlock, 0xFF);
            uint8_t sum = 0xEF;
            for (size_t i = 16; i < packet.size(); ++i) sum ^= packet[i];
            // No second try for a single block: the ROM counts a block that it
            // refuses for its checksum (0x07), and then refuses the same number
            // (0x05). The caller starts the area again.
            if (!command(kFlashData, packet, kTimeoutMs, sum)) return false;
            showProgress(doneBefore + at + n);
        }
        return true;
    }

    void showProgress(size_t written) {
        progress_.fraction = 0.02f + 0.97f * (float)((double)written / (double)total_);
    }

    bool writeSegment(const FirmwareSegment& s, size_t doneBefore) {
        for (uint32_t at = 0; at < s.size;) {
            uint32_t address = s.address + at;
            uint32_t n = std::min((uint32_t)s.size - at, kArea - address % kArea);
            for (int tries = 5;;) {
                if (writeArea(s.data + at, n, address, doneBefore + at)) break;
                if (progress_.cancel || !t_.isOpen()) return false;
                std::string why = reason();
                // a reply may be on its way still: start again from a clean state
                if (--tries == 0 || !pause(100)) return fail("L'écriture dans la carte a échoué" + why + ".");
                dropInput();
                if (!sync(4)) return fail("La carte ne répond plus pendant l'écriture" + why + ".");
            }
            at += n;
        }
        return true;
    }

    bool verifySegment(const FirmwareSegment& s) {
        Reply reply;
        int timeoutMs = kTimeoutMs + (int)(s.size / 100);   // about 10 s per megabyte
        // the ROM gives the digest as 32 hexadecimal digits
        if (!command(kSpiFlashMd5, words({s.address, (uint32_t)s.size, 0, 0}), reply, 32, timeoutMs)) {
            if (progress_.cancel) return false;
            return fail("La vérification du programme écrit a échoué" + reason() + ".");
        }
        std::string digest(reply.data.begin(), reply.data.end());
        for (char& c : digest)
            if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
        if (digest == md5Hex(s.data, s.size)) return true;
        return fail("Vérification : le contenu de la carte ne correspond pas au programme envoyé. Recommencer avec un "
                    "autre câble USB ou une autre prise ; si l'erreur revient, la mémoire de la carte est défectueuse.");
    }

    bool attempt(bool fast) {
        retrySlow_ = false;
        progress_.fraction = 0.0f;
        if (!connect() || !identify()) return false;
        retrySlow_ = true;   // from here on, all may be a matter of speed
        quietWatchdogs();
        if (fast && !speedUp()) return fail("La carte n'accepte pas le débit choisi.");

        // 4 MB of flash unless the image needs more
        uint32_t flashSize = 4u << 20;
        for (const auto& s : profile_.segments)
            while (flashSize < s.address + s.size && flashSize < (128u << 20)) flashSize *= 2;
        if (!attachFlash() ||
            !command(kSpiSetParams, words({0, flashSize, 0x10000, kSector, 0x100, 0xFFFF}))) {
            if (progress_.cancel) return false;
            return fail("La mémoire de la carte n'est pas accessible" + reason() + ".");
        }

        size_t done = 0;
        for (const auto& s : profile_.segments) {
            progress_.setStage("Écriture du programme…");
            if (!writeSegment(s, done)) return false;
            progress_.setStage("Vérification…");
            if (!verifySegment(s)) return false;
            done += s.size;
        }
        if (progress_.cancel) return false;
        startProgram();
        return true;
    }

    void startProgram() {
        progress_.setStage("Redémarrage de la carte…");
        if (std::string(chip_.id) == "esp32s3") writeReg(0x6000812C, 0, 1);   // else the loader could start again
        // Restart asked to the ROM: for links without control lines, and for
        // ESP32 boards where they are not wired. The ROM of the C3 was seen to
        // crash on this request (in an emulator): the lines are safer there.
        if (!hasLines_ || !chip_.portVar) command(kFlashEnd, words({0}), 200);
        t_.setBaud(profile_.sketchBaud > 0 ? profile_.sketchBaud : kEspRomBaud);
        if (!hasLines_) return;
        t_.setLines(false, true);
        sleepMs(usbPort_ ? 200 : 100);
        t_.setLines(false, false);
    }
};

} // namespace

bool flashEsp32(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error) {
    const Chip* chip = findChip(profile.chip);
    if (!chip) {
        error = "Programmation impossible : puce « " + profile.chip + " » non prise en charge.";
        return false;
    }
    bool valid = !profile.segments.empty();
    for (const auto& s : profile.segments)
        valid = valid && s.data && s.size > 0 && s.size < (128u << 20) && s.address < (128u << 20) &&
                s.address % kSector == 0;
    if (!valid) {
        error = "Le programme fourni pour cette carte est incorrect (" + profile.label + ").";
        return false;
    }
    return Loader(t, profile, *chip, progress).run(error);
}

} // namespace exao
