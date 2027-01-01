// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// USB HID devices. A thin layer over hidapi, which is compiled into the
// program, so that the protocols above it can be tested with a fake device.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace exao {

struct HidDeviceInfo {
    std::string path;      // what hidOpen() takes
    uint16_t vid = 0, pid = 0;
    std::string product;   // UTF-8
    std::string serial;    // UTF-8
};

class HidDevice {
public:
    virtual ~HidDevice() = default;
    // Sends one output report. data[0] is the report number, 0 when the device
    // does not number its reports (the byte is then not transmitted).
    virtual bool write(const uint8_t* data, size_t size) = 0;
    // Receives one input report, without report number if the device has none.
    // Returns its size, 0 when nothing came within timeoutMs (0 = do not
    // wait), -1 when the device is gone.
    virtual int read(uint8_t* buffer, size_t max, int timeoutMs) = 0;
    virtual void close() = 0;
};

// False in the browser and in builds configured with -DEXAO_HID=OFF.
bool hidAvailable();
// Devices present; 0 matches any identifier. Call this and hidOpen() from one
// thread only.
std::vector<HidDeviceInfo> hidEnumerate(uint16_t vid, uint16_t pid);
std::unique_ptr<HidDevice> hidOpen(const std::string& path, std::string& error);

} // namespace exao
