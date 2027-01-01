// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Byte transports to a measuring device. All calls are non-blocking so the
// interface can poll them once per frame, natively and in the browser alike.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace exao {

class Transport {
public:
    virtual ~Transport() = default;
    // False once the link is lost or was never established; see error().
    virtual bool isOpen() const = 0;
    // True while the link is being established (browser permission prompt,
    // TCP connection in progress). isOpen() is false meanwhile.
    virtual bool isConnecting() const { return false; }
    // Reads what is available, up to `max` bytes. Never blocks.
    virtual size_t read(char* buffer, size_t max) = 0;
    virtual bool write(const std::string& data) = 0;
    virtual void close() = 0;
    virtual std::string error() const { return ""; }
    virtual std::string description() const = 0;

    // Serial-port controls, used to reset a board and talk to its bootloader.
    // Links that have no such notion (TCP, simulator) keep these defaults.
    //
    // Changes the speed of an open port. Let the last exchange complete first:
    // bytes still being sent may go out at either speed. In the browser the
    // port is reopened in the background: isConnecting() is true meanwhile.
    virtual bool setBaud(int /*baud*/) { return false; }
    // Drives both modem control lines; true = asserted (low level on the pin).
    virtual bool setLines(bool /*dtr*/, bool /*rts*/) { return false; }
    // Drops the bytes received and not read yet.
    virtual void flushInput() {}
};

struct PortInfo {
    std::string id;      // what openSerial() takes: /dev/cu.usbmodem1101, COM3...
    std::string label;   // shown to the user
    uint16_t vid = 0, pid = 0;   // USB identifiers, 0 when unknown or not USB
};

// Serial ports present. In the browser the list holds one entry: the port is
// chosen in the browser's own dialog when openSerial() is called.
std::vector<PortInfo> listSerialPorts();
std::unique_ptr<Transport> openSerial(const std::string& id, int baud, std::string& error);

// TCP client (ESP32 over Wi-Fi). Not available in the browser.
bool tcpAvailable();
std::unique_ptr<Transport> openTcp(const std::string& host, int port, std::string& error);

// Whether serial ports can be used at all (false in browsers without Web Serial).
bool serialAvailable();

} // namespace exao
