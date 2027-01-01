// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Board profiles and embedded images.
#include <algorithm>
#include <set>

#include "Firmware.h"
#include "LineParser.h"
#include "check.h"

using namespace exao;

namespace {

uint32_t le(const uint8_t* p, int bytes) {
    uint32_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= (uint32_t)p[i] << (8 * i);
    return v;
}

// Address the processor jumps to on reset, in bytes; -1 if the image does not
// start with a jump.
long avrResetTarget(const FirmwareSegment& s) {
    if (s.size < 4) return -1;
    uint32_t op = le(s.data, 2);
    if ((op & 0xFE0E) == 0x940C) {   // JMP, 22-bit word address
        uint32_t high = ((op >> 3) & 0x3E) | (op & 1);
        return (long)(((high << 16) | le(s.data + 2, 2)) * 2);
    }
    if ((op & 0xF000) == 0xC000) return (long)((op & 0x0FFF) * 2 + 2);   // RJMP forwards
    return -1;
}

void checkAvr(const BoardProfile& p) {
    CHECK(p.segments.size() == 1);
    CHECK(p.segments[0].address == 0);
    CHECK(p.pageSize == 128 || p.pageSize == 256);
    CHECK(p.signature[0] == 0x1E);
    long target = avrResetTarget(p.segments[0]);
    CHECK(target > 0 && target < (long)p.segments[0].size);
}

// Espressif image: header of 24 bytes, segments (address, length, data), then
// a checksum at the end of a 16-byte block: 0xEF xor every data byte.
void checkEspImage(const FirmwareSegment& s, uint32_t chipId) {
    CHECK(s.size > 24);
    if (s.size <= 24) return;
    CHECK(s.data[0] == 0xE9);
    CHECK(s.data[2] == 2);                  // DIO
    CHECK(s.data[3] >> 4 == 2);             // 4 MB
    CHECK(le(s.data + 12, 2) == chipId);
    size_t at = 24;
    uint8_t sum = 0xEF;
    bool inside = true;
    for (int i = 0; i < s.data[1] && inside; ++i) {
        inside = at + 8 <= s.size;
        if (!inside) break;
        size_t length = le(s.data + at + 4, 4);
        at += 8;
        inside = length <= s.size - at;
        for (size_t k = 0; inside && k < length; ++k) sum ^= s.data[at + k];
        at += length;
    }
    CHECK(inside);
    size_t sumAt = at | 15;
    CHECK(inside && sumAt < s.size && s.data[sumAt] == sum);
}

void checkEsp(const BoardProfile& p, uint32_t bootloaderAt, uint32_t chipId) {
    CHECK(p.segments.size() == 4);
    if (p.segments.size() != 4) return;
    const FirmwareSegment &boot = p.segments[0], &table = p.segments[1], &select = p.segments[2],
                          &app = p.segments[3];
    CHECK(boot.address == bootloaderAt);
    CHECK(table.address == 0x8000);
    CHECK(select.address == 0xE000);
    CHECK(app.address == 0x10000);
    checkEspImage(boot, chipId);
    checkEspImage(app, chipId);
    // partition table: entries of 32 bytes; the first program area must be
    // where the image goes, and hold it; "otadata" must be at 0xE000
    bool appFits = false, selector = false;
    for (size_t i = 0; i + 32 <= table.size && le(table.data + i, 2) == 0x50AA; i += 32) {
        const uint8_t* e = table.data + i;
        uint32_t offset = le(e + 4, 4), size = le(e + 8, 4);
        CHECK(offset + size <= p.flashSize);
        if (e[2] == 0 && offset == app.address && app.size <= size) appFits = true;
        if (e[2] == 1 && e[3] == 0 && offset == select.address && select.size <= size) selector = true;
    }
    CHECK(appFits);
    CHECK(selector);
}

std::string guess(uint16_t vid, uint16_t pid) {
    PortInfo port;
    port.vid = vid;
    port.pid = pid;
    const BoardProfile* p = guessBoardProfile(port);
    return p ? p->id : "";
}

bool contains(const FirmwareSegment& s, const std::string& text) {
    return std::search(s.data, s.data + s.size, text.begin(), text.end()) != s.data + s.size;
}

} // namespace

int main() {
    const auto& all = boardProfiles();
    std::set<std::string> ids, labels;
    for (const auto& p : all) {
        std::printf("%-9s %-31s baud %d/%d page %d flash %u", p.id.c_str(), p.label.c_str(), p.baud,
                    p.altBaud, p.pageSize, (unsigned)p.flashSize);
        for (const auto& s : p.segments) std::printf("  0x%x:%zu", (unsigned)s.address, s.size);
        std::printf("\n");

        CHECK(ids.insert(p.id).second);
        CHECK(labels.insert(p.label).second);
        CHECK(findBoardProfile(p.id) == &p);
        CHECK(p.baud > 0);
        CHECK(p.sketchBaud == 115200);
        CHECK(!p.chip.empty());
        CHECK(!p.segments.empty());
        uint32_t end = 0;   // ascending, without overlap, within the flash
        for (const auto& s : p.segments) {
            CHECK(s.data != nullptr && s.size > 0);
            CHECK(s.address >= end);
            end = s.address + (uint32_t)s.size;
            CHECK(end <= p.flashSize);
        }
        // the program answers with the banner the software expects
        CHECK(contains(p.segments.back(), "# LibrExAO 1 "));
        if (p.protocol != FlashProtocol::EspRom) checkAvr(p);
    }

    for (const char* id : {"uno", "nano", "mega2560", "leonardo", "micro", "esp32", "esp32s3", "esp32c3"})
        CHECK(ids.count(id) == 1);
    CHECK(findBoardProfile("inconnue") == nullptr);
    if (ids.size() != 8 || all.size() != 8) return report("firmware");

    CHECK(findBoardProfile("uno")->protocol == FlashProtocol::Stk500v1);
    CHECK(findBoardProfile("nano")->protocol == FlashProtocol::Stk500v1);
    CHECK(findBoardProfile("nano")->altBaud == 57600);
    CHECK(findBoardProfile("mega2560")->protocol == FlashProtocol::Stk500v2);
    CHECK(findBoardProfile("leonardo")->protocol == FlashProtocol::Avr109);
    CHECK(findBoardProfile("micro")->protocol == FlashProtocol::Avr109);
    checkEsp(*findBoardProfile("esp32"), 0x1000, 0);
    checkEsp(*findBoardProfile("esp32s3"), 0x0, 9);
    checkEsp(*findBoardProfile("esp32c3"), 0x0, 5);

    CHECK(guess(0x2341, 0x0043) == "uno");
    CHECK(guess(0x2A03, 0x0043) == "uno");
    CHECK(guess(0x2341, 0x0042) == "mega2560");
    CHECK(guess(0x2341, 0x8036) == "leonardo");
    CHECK(guess(0x2341, 0x0036) == "leonardo");
    CHECK(guess(0x2341, 0x8037) == "micro");
    CHECK(guess(0x1A86, 0x7523).empty());    // CH340
    CHECK(guess(0x10C4, 0xEA60).empty());    // CP2102
    CHECK(guess(0x0403, 0x6001).empty());    // FT232
    CHECK(guess(0x303A, 0x1001).empty());    // any recent Espressif chip
    CHECK(guess(0x2341, 0x0070).empty());    // Nano ESP32: another flash layout
    CHECK(guess(0x1234, 0x0043).empty());
    CHECK(guess(0, 0).empty());

    // What the ESP32 program prints must not be taken for column titles before
    // the real ones come.
    LineParser parser;
    const std::string sent = "# LibrExAO 1 esp32\n"
                             "# Wi-Fi : réseau LibrExAO-12AB adresse 192.168.4.1 port 3333\n"
                             "t(s)\tV34(V)\tV35(V)\n0.0000\t1.2510\t0.1420\n0.0200\t1.2520\t0.1420\n";
    parser.feed(sent.data(), sent.size());
    CHECK(parser.names().size() == 3 && parser.names()[1] == "V34");
    CHECK(parser.takeRows().size() == 2);
    CHECK(parser.rejected() == 0);

    return report("firmware");
}
