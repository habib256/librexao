// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Upload to AVR boards (Uno, Nano, Mega 2560, Leonardo…).
//
// Three bootloader dialects, each behind the small Bootloader interface, and
// one common sequence (upload()): connect, check the signature, write every
// page, read every page back, start the program.
#include "Flasher.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <utility>

namespace exao {

namespace {

using Clock = std::chrono::steady_clock;
using Bytes = std::vector<uint8_t>;

// Part of the progress bar reached at the end of each step.
constexpr float kConnected = 0.05f;
constexpr float kWritten = 0.60f;

// ── Serial exchanges that can be cancelled ──────────────────────────────────

class Link {
public:
    Link(Transport& transport, FlashProgress& progress) : t(transport), p(progress) {}

    Transport& t;
    FlashProgress& p;

    bool cancelled() const { return p.cancel.load(); }
    bool send(const Bytes& data) { return !cancelled() && writeAll(t, data.data(), data.size()); }

    // Exactly `n` bytes, or false: silence, link lost or cancellation.
    bool receive(uint8_t* buf, size_t n, int timeoutMs) {
        auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
        size_t done = 0;
        while (done < n) {
            if (cancelled() || !t.isOpen()) return false;
            done += readSome(t, buf + done, n - done, 20);
            if (done < n && Clock::now() >= deadline) return false;
        }
        return true;
    }

    // False when cancelled meanwhile.
    bool pause(int ms) {
        auto end = Clock::now() + std::chrono::milliseconds(ms);
        while (!cancelled()) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
            if (left <= 0) return true;
            sleepMs((int)std::min<long long>(left, 20));
        }
        return false;
    }

    // Reset pulse: the board restarts when DTR (RTS on some adapters) goes from
    // released to asserted, through a capacitor that needs a moment to
    // discharge first. Then leaves time for the microcontroller to start
    // (65 ms by its fuses) before anything is sent.
    void resetBoard() {
        t.setLines(false, false);
        if (!pause(100)) return;
        t.setLines(true, true);
        pause(150);
        t.flushInput();   // what the previous program was sending
    }
};

// ── What the sequence needs from a bootloader ───────────────────────────────

class Bootloader {
public:
    virtual ~Bootloader() = default;
    // Restarts the board if needed, and gets a first valid answer.
    virtual bool connect() = 0;
    // Three bytes, in the order of the data sheets: 1E 95 0F.
    virtual bool signature(uint8_t sig[3]) = 0;
    virtual bool begin() = 0;
    virtual bool writePage(uint32_t address, const uint8_t* data, size_t size) = 0;
    virtual bool readPage(uint32_t address, uint8_t* data, size_t size) = 0;
    // Ends the dialogue: the board starts its program.
    virtual bool leave() = 0;
};

// STK500 version 1, as Optiboot and ATmegaBOOT speak it. Every command ends
// with a space; the answer is framed by INSYNC and OK. There is no checksum
// and Optiboot restarts the board at the first framing mistake, so an exchange
// that went wrong cannot be resumed: upload() starts again from the reset.
class Stk500v1 : public Bootloader {
public:
    Stk500v1(Link& link, const BoardProfile& profile) : l_(link), profile_(profile) {}

    bool connect() override {
        const int rounds = 4;
        for (int round = 0; round < rounds; ++round) {
            for (int baud : {baud_ ? baud_ : profile_.baud, baud_ ? 0 : profile_.altBaud}) {
                if (baud == 0) continue;
                if (baud != current_) {
                    if (current_ != 0 || baud != profile_.baud) l_.t.setBaud(baud);
                    current_ = baud;
                }
                l_.resetBoard();
                if (synchronise()) {
                    baud_ = baud;   // found: the only speed to use from now on
                    return true;
                }
                if (l_.cancelled() || !l_.t.isOpen()) return false;
            }
        }
        return false;
    }
    bool signature(uint8_t sig[3]) override { return command({0x75}, sig, 3); }
    bool begin() override { return command({0x50}); }
    bool writePage(uint32_t address, const uint8_t* data, size_t size) override {
        if (!loadAddress(address)) return false;
        Bytes c = {0x64, (uint8_t)(size >> 8), (uint8_t)size, 'F'};
        c.insert(c.end(), data, data + size);
        return command(std::move(c));
    }
    bool readPage(uint32_t address, uint8_t* data, size_t size) override {
        return loadAddress(address) &&
               command({0x74, (uint8_t)(size >> 8), (uint8_t)size, 'F'}, data, size);
    }
    bool leave() override { return command({0x51}); }

private:
    static constexpr uint8_t kInSync = 0x14, kOk = 0x10, kEnd = 0x20;

    Link& l_;
    const BoardProfile& profile_;
    int current_ = 0;   // speed of the port, 0 = as opened
    int baud_ = 0;      // speed that got an answer

    // The bootloader first blinks for up to 0.6 s without reading the port. A
    // single request fits in the receive buffer of the chip (2 bytes) and is
    // answered as soon as it listens; repeating it would overflow the buffer
    // and leave half a command in it, which Optiboot takes for a mistake at
    // the next one. Hence one request, a long wait, and a new reset if nothing
    // comes.
    bool synchronise() {
        return l_.send({0x30, kEnd}) && waitSync(1200);
    }
    // Finds INSYNC OK among the stray bytes of a restarting board.
    bool waitSync(int timeoutMs) {
        auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
        uint8_t previous = 0, b = 0;
        for (;;) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            if (left <= 0 || !l_.receive(&b, 1, (int)left)) return false;
            if (previous == kInSync && b == kOk) return true;
            previous = b;
        }
    }
    bool command(Bytes c, uint8_t* answer = nullptr, size_t size = 0) {
        c.push_back(kEnd);
        uint8_t b = 0;
        return l_.send(c) &&
               l_.receive(&b, 1, 1500) && b == kInSync &&
               (size == 0 || l_.receive(answer, size, 2000)) &&
               l_.receive(&b, 1, 1500) && b == kOk;
    }
    bool loadAddress(uint32_t address) {   // in 16-bit words, little endian
        return command({0x55, (uint8_t)(address >> 1), (uint8_t)(address >> 9)});
    }
};

// STK500 version 2, as the bootloader of the Mega 2560 speaks it: messages
// 1B, sequence number, size (2 bytes), 0E, body, exclusive-or of all that.
//
// That bootloader erases flash pages one after the other from address 0, at
// each page written and whatever its address: pages must be written in order
// and without gaps. upload() does so for all boards.
class Stk500v2 : public Bootloader {
public:
    Stk500v2(Link& link, const BoardProfile& profile)
        : l_(link), extended_(profile.flashSize > 0x10000) {}

    bool connect() override {
        for (int round = 0; round < 3; ++round) {
            l_.resetBoard();
            for (int i = 0; i < 5; ++i) {
                Bytes answer;
                // number 1 is accepted whatever came before
                sequence_ = 1;
                if (exchange({0x01}, answer, 300)) return true;
                if (l_.cancelled() || !l_.t.isOpen()) return false;
                l_.t.flushInput();
            }
        }
        return false;
    }
    bool signature(uint8_t sig[3]) override {
        for (uint8_t i = 0; i < 3; ++i) {
            // position of the answer, then an SPI command (4 bytes)
            Bytes answer;
            if (!exchange({0x1B, 0x04, 0x30, 0x00, i, 0x00}, answer, 1000) || answer.size() < 3) return false;
            sig[i] = answer[2];
        }
        return true;
    }
    bool begin() override {
        // timings and SPI command for a real programmer; a bootloader only
        // acknowledges
        Bytes answer;
        return exchange({0x10, 200, 100, 25, 32, 0, 0x53, 3, 0xAC, 0x53, 0x00, 0x00}, answer, 1000);
    }
    bool writePage(uint32_t address, const uint8_t* data, size_t size) override {
        if (!loadAddress(address)) return false;
        Bytes m = {0x13, (uint8_t)(size >> 8), (uint8_t)size,
                   0xC1, 10, 0x40, 0x4C, 0x20, 0x00, 0x00};   // page mode, for a real programmer
        m.insert(m.end(), data, data + size);
        Bytes answer;
        return exchange(m, answer, 2000);
    }
    bool readPage(uint32_t address, uint8_t* data, size_t size) override {
        Bytes answer;
        if (!loadAddress(address) ||
            !exchange({0x14, (uint8_t)(size >> 8), (uint8_t)size, 0x20}, answer, 2000) ||
            answer.size() != size + 3)
            return false;
        std::copy_n(answer.begin() + 2, size, data);
        return true;
    }
    bool leave() override {
        Bytes answer;
        return exchange({0x11, 1, 1}, answer, 1000);
    }

private:
    static constexpr uint8_t kStart = 0x1B, kToken = 0x0E, kOk = 0x00;

    Link& l_;
    bool extended_;
    uint8_t sequence_ = 1;

    bool loadAddress(uint32_t address) {   // in words, big endian
        uint32_t a = address >> 1;
        if (extended_) a |= 0x80000000u;   // tells that the memory exceeds 64 KiB
        Bytes answer;
        return exchange({0x06, (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a}, answer, 1000);
    }

    // `answer` is the body: command, status, data. True when the status is OK.
    bool exchange(const Bytes& body, Bytes& answer, int timeoutMs) {
        uint8_t number = sequence_++;
        Bytes m = {kStart, number, (uint8_t)(body.size() >> 8), (uint8_t)body.size(), kToken};
        m.insert(m.end(), body.begin(), body.end());
        uint8_t sum = 0;
        for (uint8_t b : m) sum ^= b;
        m.push_back(sum);
        if (!l_.send(m)) return false;

        auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
            uint8_t b = 0;
            if (left <= 0 || !l_.receive(&b, 1, (int)left)) return false;
            if (b != kStart) continue;   // stray bytes of a restarting board
            uint8_t head[4];
            if (!l_.receive(head, 4, 500)) return false;
            size_t size = (size_t)head[1] << 8 | head[2];
            if (head[0] != number || head[3] != kToken || size < 2 || size > 1024) continue;
            answer.resize(size);
            uint8_t check = 0;
            if (!l_.receive(answer.data(), size, 1000) || !l_.receive(&check, 1, 500)) return false;
            sum = kStart;
            for (uint8_t h : head) sum ^= h;
            for (uint8_t a : answer) sum ^= a;
            return sum == check && answer[0] == body[0] && answer[1] == kOk;
        }
    }
};

// AVR109, as Caterina speaks it (ATmega32U4, USB in the microcontroller).
// Caterina drops what follows a command in the same USB packet: one command at
// a time, each waiting for its answer.
class Avr109 : public Bootloader {
public:
    Avr109(Link& link, const BoardProfile& profile) : l_(link), profile_(profile) {}

    bool connect() override {
        l_.t.setLines(true, true);
        l_.t.flushInput();
        uint8_t name[7];
        for (int i = 0; i < 5; ++i) {
            if (l_.send({'S'}) && l_.receive(name, sizeof name, 600) &&
                std::all_of(name, name + 7, [](uint8_t c) { return c >= 0x20 && c < 0x7F; }))
                return blockSize();
            if (l_.cancelled() || !l_.t.isOpen()) return false;
            l_.t.flushInput();
        }
        return false;
    }
    bool signature(uint8_t sig[3]) override {   // sent last byte first
        if (!l_.send({'s'}) || !l_.receive(sig, 3, 1000)) return false;
        std::swap(sig[0], sig[2]);
        return true;
    }
    bool begin() override { return command({'P'}); }
    bool writePage(uint32_t address, const uint8_t* data, size_t size) override {
        if (!loadAddress(address)) return false;
        Bytes c = {'B', (uint8_t)(size >> 8), (uint8_t)size, 'F'};
        c.insert(c.end(), data, data + size);
        return command(c);
    }
    bool readPage(uint32_t address, uint8_t* data, size_t size) override {
        return loadAddress(address) &&
               l_.send({'g', (uint8_t)(size >> 8), (uint8_t)size, 'F'}) &&
               l_.receive(data, size, 2000);
    }
    bool leave() override { return command({'L'}) && command({'E'}); }

private:
    Link& l_;
    const BoardProfile& profile_;

    // Each block written erases one page: a block must be a whole page.
    bool blockSize() {
        uint8_t b[3];
        return l_.send({'b'}) && l_.receive(b, 1, 1000) && b[0] == 'Y' && l_.receive(b + 1, 2, 1000) &&
               (b[1] << 8 | b[2]) >= profile_.pageSize;
    }
    bool command(const Bytes& c) {
        uint8_t b = 0;
        return l_.send(c) && l_.receive(&b, 1, 1500) && b == '\r';
    }
    bool loadAddress(uint32_t address) {   // in words, big endian
        return command({'A', (uint8_t)(address >> 9), (uint8_t)(address >> 1)});
    }
};

// ── Messages ────────────────────────────────────────────────────────────────

const char* const kAgain = " Débrancher puis rebrancher la carte, et recommencer.";

std::string chipName(const uint8_t sig[3]) {
    struct Chip { uint8_t sig[3]; const char* name; };
    static const Chip chips[] = {
        {{0x1E, 0x95, 0x0F}, "ATmega328P (Uno, Nano)"}, {{0x1E, 0x95, 0x14}, "ATmega328"},
        {{0x1E, 0x95, 0x16}, "ATmega328PB"},            {{0x1E, 0x94, 0x06}, "ATmega168"},
        {{0x1E, 0x94, 0x0B}, "ATmega168P"},             {{0x1E, 0x93, 0x07}, "ATmega8"},
        {{0x1E, 0x98, 0x01}, "ATmega2560 (Mega)"},      {{0x1E, 0x97, 0x03}, "ATmega1280 (ancienne Mega)"},
        {{0x1E, 0x95, 0x87}, "ATmega32U4 (Leonardo, Micro)"},
    };
    for (const Chip& c : chips)
        if (std::memcmp(c.sig, sig, 3) == 0) return c.name;
    char text[40];
    std::snprintf(text, sizeof text, "inconnu, signature %02X %02X %02X", sig[0], sig[1], sig[2]);
    return text;
}

std::string linkLost(const Transport& t) {
    std::string why = t.error();
    return "La liaison avec la carte a été coupée" + (why.empty() ? "" : " (" + why + ")") +
           " : vérifier le câble USB, puis recommencer.";
}

std::string noAnswer(const BoardProfile& profile) {
    return "La carte ne répond pas. Vérifier que la carte branchée est bien celle choisie (" + profile.label +
           "), que le câble USB transmet les données (certains ne font que charger) et que rien n'est relié aux "
           "broches 0 et 1." + kAgain;
}

// ── Common sequence ─────────────────────────────────────────────────────────

// Contiguous image from address 0, in whole pages; gaps hold FF, the value of
// erased flash. `maxSize` is what the addresses of the protocol can reach.
bool assemble(const BoardProfile& profile, uint32_t maxSize, Bytes& image, std::string& error) {
    size_t page = profile.pageSize > 0 ? (size_t)profile.pageSize : 0;
    if (page == 0 || page > 256 || page % 2 != 0 || profile.flashSize == 0) {
        error = "Description de la carte incorrecte (" + profile.label + ") : taille de page ou de mémoire.";
        return false;
    }
    uint64_t end = 0;
    for (const auto& s : profile.segments)
        if (s.size) end = std::max(end, (uint64_t)s.address + s.size);
    if (end == 0) {
        error = "Aucun programme n'est fourni pour cette carte (" + profile.label + ").";
        return false;
    }
    end = (end + page - 1) / page * page;
    if (end > std::min(profile.flashSize, maxSize)) {
        error = "Le programme est trop gros pour la mémoire de la carte (" + profile.label + ").";
        return false;
    }
    image.assign((size_t)end, 0xFF);
    for (const auto& s : profile.segments)
        if (s.size) std::copy_n(s.data, s.size, image.begin() + s.address);
    return true;
}

enum class Outcome {
    Done,
    Retry,    // the exchange went wrong: worth starting again
    Stop,     // starting again would not help
};

Outcome attempt(Link& l, Bootloader& boot, const BoardProfile& profile, const Bytes& image, std::string& error) {
    FlashProgress& p = l.p;
    const size_t page = (size_t)profile.pageSize;
    // why an exchange failed
    auto failed = [&](const std::string& what) {
        if (l.cancelled()) {
            error = "Programmation annulée.";
            return Outcome::Stop;
        }
        if (!l.t.isOpen()) {
            error = linkLost(l.t);
            return Outcome::Stop;
        }
        error = what;
        return Outcome::Retry;
    };

    p.fraction = 0.0f;
    p.setStage("Connexion à la carte…");
    if (!boot.connect()) {
        // connect() already insisted
        failed(noAnswer(profile));
        return Outcome::Stop;
    }
    uint8_t sig[3] = {0, 0, 0};
    if (!boot.signature(sig)) return failed(std::string("La carte répond mal (identification).") + kAgain);
    if (std::memcmp(sig, profile.signature, 3) != 0) {
        boot.leave();   // nothing was written: back to the program in place
        error = "La carte branchée n'est pas celle choisie (" + profile.label + ") : son microcontrôleur est " +
                chipName(sig) + ". Choisir le bon modèle de carte, puis recommencer.";
        return Outcome::Stop;
    }
    if (!boot.begin()) return failed(std::string("La carte refuse la programmation.") + kAgain);
    p.fraction = kConnected;

    p.setStage("Écriture du programme…");
    for (size_t a = 0; a < image.size(); a += page) {
        if (l.cancelled() || !boot.writePage((uint32_t)a, image.data() + a, page))
            return failed(std::string("L'écriture du programme a été interrompue.") + kAgain);
        p.fraction = kConnected + (kWritten - kConnected) * (float)(a + page) / (float)image.size();
    }

    p.setStage("Vérification…");
    Bytes back(page);
    for (size_t a = 0; a < image.size(); a += page) {
        if (l.cancelled() || !boot.readPage((uint32_t)a, back.data(), page))
            return failed(std::string("La relecture du programme a été interrompue.") + kAgain);
        if (!std::equal(back.begin(), back.end(), image.begin() + (std::ptrdiff_t)a))
            return failed("La vérification a échoué : le programme relu dans la carte diffère de celui envoyé. "
                          "Recommencer, avec un autre câble USB si possible ; si l'erreur persiste, la mémoire de "
                          "la carte est peut-être usée.");
        p.fraction = kWritten + (1.0f - kWritten) * (float)(a + page) / (float)image.size();
    }

    p.setStage("Démarrage du programme…");
    // The image is in place and verified. A bootloader that left without its
    // last acknowledgement reaching us starts the program all the same.
    boot.leave();
    p.fraction = 1.0f;
    return Outcome::Done;
}

bool upload(Link& l, Bootloader& boot, const BoardProfile& profile, uint32_t maxSize, std::string& error) {
    error.clear();
    Bytes image;
    if (!assemble(profile, maxSize, image, error)) return false;
    std::string first;
    for (int i = 0; i < 3; ++i) {
        std::string why;
        Outcome outcome = attempt(l, boot, profile, image, why);
        if (outcome == Outcome::Done) return true;
        // silence at a later attempt says less than the first failure
        // (but a cable pulled out explains that failure too)
        if (i == 0 || l.cancelled() || !l.t.isOpen() || outcome == Outcome::Retry) first = why;
        if (outcome == Outcome::Stop) break;
    }
    error = first;
    return false;
}

constexpr uint32_t kWordAddressed = 0x20000;   // reach of a 16-bit word address, in bytes

// ── Restart of the boards with native USB ───────────────────────────────────

// By Arduino's convention the bootloader has the identifier of the sketch
// without its top bit: 2341:8036 → 2341:0036.
bool sameBoardInBootloader(const PortInfo& sketch, const PortInfo& p) {
    return (sketch.pid & 0x8000) != 0 && p.vid == sketch.vid && p.pid == (sketch.pid & 0x7FFF);
}
bool isArduinoBootloader(const PortInfo& p) {
    return (p.vid == 0x2341 || p.vid == 0x2A03) && (p.pid == 0x0036 || p.pid == 0x0037);
}
const PortInfo* findPort(const std::vector<PortInfo>& ports, const std::string& id) {
    for (const auto& p : ports)
        if (p.id == id) return &p;
    return nullptr;
}

} // namespace

// The port of the bootloader among the ports present now, "" while it has not
// shown up. `before`: the ports before the restart, `touched` being the board's;
// `vanished`: whether that one has been seen missing since. Visible to the tests.
std::string findBootloaderPort(const PortInfo& touched, bool vanished, const std::vector<PortInfo>& before,
                               const std::vector<PortInfo>& now) {
    auto isNew = [&](const PortInfo& p) {
        if (p.id == touched.id) return vanished || p.pid != touched.pid || p.vid != touched.vid;
        const PortInfo* old = findPort(before, p.id);
        return !old || old->vid != p.vid || old->pid != p.pid;
    };
    for (const auto& p : now)
        if (isNew(p) && sameBoardInBootloader(touched, p)) return p.id;
    // Other makers number their boards differently. Another device plugged in
    // at the same moment must not be taken for the board; nor the program in
    // place, back because the bootloader gave up after 8 s without its port
    // having been seen: where the top bit tells a sketch, it has the same
    // identifiers as before.
    const bool knownSketch = touched.vid != 0 && (touched.pid & 0x8000) != 0;
    for (const auto& p : now) {
        if (!isNew(p)) continue;
        if (knownSketch && p.vid == touched.vid && p.pid == touched.pid) continue;
        if (touched.vid == 0 || p.vid == touched.vid) return p.id;
    }
    return "";
}

bool flashAvrStk500v1(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error) {
    Link link(t, progress);
    Stk500v1 boot(link, profile);
    return upload(link, boot, profile, kWordAddressed, error);
}

bool flashAvrStk500v2(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error) {
    Link link(t, progress);
    Stk500v2 boot(link, profile);
    return upload(link, boot, profile, 0xFFFFFFFFu, error);
}

bool flashAvr109Protocol(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error) {
    Link link(t, progress);
    Avr109 boot(link, profile);
    return upload(link, boot, profile, kWordAddressed, error);
}

bool flashAvr109(const std::string& portId, const BoardProfile& profile, FlashProgress& progress, std::string& error) {
    error.clear();
    const std::vector<PortInfo> before = listSerialPorts();
    PortInfo touched;
    touched.id = portId;
    if (const PortInfo* p = findPort(before, portId)) touched = *p;

    // False when cancelled.
    auto wait = [&](int ms) {
        for (; ms > 0 && !progress.cancel; ms -= 20) sleepMs(20);
        return !progress.cancel;
    };
    const std::string cancelled = "Programmation annulée.";

    std::string bootPort;
    if (isArduinoBootloader(touched)) {
        bootPort = portId;   // its reset button was just pressed
    } else {
        progress.setStage("Redémarrage de la carte…");
        // Opened at 1200 bauds then released: the program in place hands over
        // to the bootloader.
        std::unique_ptr<Transport> t = openSerial(portId, 1200, error);
        if (!t) return false;
        t->setLines(true, true);
        wait(50);
        t->setLines(false, false);
        wait(50);
        t->close();

        progress.setStage("Attente de la carte (si rien ne se passe, appuyer une fois sur son bouton reset)…");
        bool vanished = false;
        auto deadline = Clock::now() + std::chrono::seconds(15);
        while (bootPort.empty()) {
            if (!wait(100)) { error = cancelled; return false; }
            std::vector<PortInfo> now = listSerialPorts();
            if (!findPort(now, portId)) vanished = true;
            bootPort = findBootloaderPort(touched, vanished, before, now);
            if (bootPort.empty() && Clock::now() >= deadline) {
                error = "La carte n'est pas passée en mode programmation. Vérifier que la carte branchée est bien "
                        "celle choisie (" + profile.label + "), puis recommencer en appuyant une fois sur son bouton "
                        "reset dès que l'attente de la carte s'affiche.";
                return false;
            }
        }
    }

    // The port may be listed a little before it can be opened.
    std::unique_ptr<Transport> t;
    for (int i = 0; i < 15 && !t; ++i) {
        if (!wait(200)) { error = cancelled; return false; }
        t = openSerial(bootPort, profile.baud, error);
    }
    if (!t) return false;
    error.clear();
    bool ok = flashAvr109Protocol(*t, profile, progress, error);
    t->close();
    if (ok) {
        // The board leaves the bus and comes back under its usual name: wait
        // for it, so that the acquisition can be started at once. The program
        // is in place whether it is seen or not.
        bool usual = portId != bootPort;
        for (int i = 0; i < 50 && wait(100); ++i) {
            std::vector<PortInfo> now = listSerialPorts();
            const PortInfo* p = findPort(now, portId);
            if (p && (usual || !isArduinoBootloader(*p))) break;
        }
    }
    return ok;
}

} // namespace exao
