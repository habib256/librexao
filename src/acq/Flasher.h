// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Firmware upload: LibrExAO installs its own measuring program on a board by
// speaking the protocol of the board's bootloader, with no external tool.
//
// The flash…() functions block and report through FlashProgress; FlashJob runs
// them on a thread for the interface. They take a Transport so that the tests
// can drive them against simulated bootloaders.
//
// Common rules for the flash…() functions:
//  - return true only when the image was written AND verified;
//  - otherwise return false with `error` set to a French sentence for the user;
//  - check progress.cancel regularly and then return false promptly;
//  - reset the board with Transport::setLines(), whose failure is not an error
//    by itself (the bootloader may already be running; mocks have no lines);
//  - leave the board running its new program, and the transport open.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "SerialUtil.h"
#include "Transport.h"

namespace exao {

enum class FlashProtocol {
    Stk500v1,   // Uno, Nano (Optiboot, ATmegaBOOT)
    Stk500v2,   // Mega 2560
    Avr109,     // Leonardo, Micro (Caterina)
    EspRom,     // ESP32 family, loader in ROM
};

// A contiguous part of an image. `data` is not owned: it points to the images
// embedded in the program, or to storage that outlives the upload.
struct FirmwareSegment {
    uint32_t address = 0;
    const uint8_t* data = nullptr;
    size_t size = 0;
};

struct BoardProfile {
    std::string id;       // "uno", "nano-old", "mega2560", "esp32"…
    std::string label;    // shown to the user
    FlashProtocol protocol = FlashProtocol::Stk500v1;
    // Speed of the upload. AVR: speed of the bootloader. ESP32: speed to switch
    // to once connected — the port always arrives open at kEspRomBaud.
    int baud = 115200;
    int altBaud = 0;      // AVR: speed to try next when nothing answers at `baud` (0 = none)
    int pageSize = 0;     // AVR: flash page, in bytes; unused for ESP32
    uint32_t flashSize = 0;            // AVR: bytes available to the program, bootloader excluded
    uint8_t signature[3] = {0, 0, 0};  // AVR: checked before writing
    std::string chip;     // "atmega328p", "esp32", "esp32s3"…; ESP32: checked before writing
    std::vector<FirmwareSegment> segments;
    int sketchBaud = 115200;           // speed of the measuring program once installed
};

constexpr int kEspRomBaud = 115200;

// Shared between the thread that uploads and the one that displays.
struct FlashProgress {
    std::atomic<float> fraction{0.0f};   // 0 to 1, over the whole upload
    std::atomic<bool> cancel{false};
    void setStage(const std::string& text);   // French, e.g. "Écriture…"
    std::string stage() const;

private:
    mutable std::mutex mutex_;
    std::string stage_;
};

// ── FlashAvr.cpp ────────────────────────────────────────────────────────────
// The port is open at profile.baud.
bool flashAvrStk500v1(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error);
bool flashAvrStk500v2(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error);
// Opens the port itself: a touch at 1200 bauds restarts the board into its
// bootloader, which shows up as another USB port. Must not be open elsewhere.
bool flashAvr109(const std::string& portId, const BoardProfile& profile, FlashProgress& progress, std::string& error);
// The AVR109 dialogue itself, on the open port of the bootloader.
bool flashAvr109Protocol(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error);

// ── FlashEsp32.cpp ──────────────────────────────────────────────────────────
// The port is open at kEspRomBaud.
bool flashEsp32(Transport& t, const BoardProfile& profile, FlashProgress& progress, std::string& error);

// ── Flasher.cpp ─────────────────────────────────────────────────────────────
// Whether boards can be programmed from this build (false in the browser).
bool flashAvailable();

// Opens the port, runs the protocol of the profile and closes the port. Blocks.
bool flashBoard(const std::string& portId, const BoardProfile& profile, FlashProgress& progress, std::string& error);

// One upload at a time, on its own thread. All methods are for the thread that
// owns the job (the interface).
class FlashJob {
public:
    enum class State { Idle, Running, Done, Failed };
    using Task = std::function<bool(FlashProgress&, std::string& error)>;

    FlashJob() = default;
    ~FlashJob();   // cancels and waits
    FlashJob(const FlashJob&) = delete;
    FlashJob& operator=(const FlashJob&) = delete;

    // The port must be closed first: the acquisition session holds it
    // exclusively. False (and nothing changes) when a job is already running.
    bool start(const std::string& portId, const BoardProfile& profile);
    bool startTask(Task task);   // the same for any function (tests)
    void cancel();               // asks; the state becomes Failed when it stopped

    State state() const { return state_.load(); }
    float progress() const { return progress_ ? progress_->fraction.load() : 0.0f; }   // 0 to 1
    std::string stage() const { return progress_ ? progress_->stage() : ""; }
    std::string error() const;   // why it failed, "" otherwise

private:
    std::atomic<State> state_{State::Idle};
    std::unique_ptr<FlashProgress> progress_;
    std::thread thread_;
    std::string error_;          // written by the thread before state_ changes
};

} // namespace exao
