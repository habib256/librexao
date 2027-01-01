// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Vernier Go Direct sensors on USB, without any Vernier software.
//
// The device is presented as a Transport speaking the same lines of text as
// the LibrExAO firmware, so that the acquisition session needs nothing new:
//
//     # LibrExAO 1 godirect
//     # capteur : GDX-XYZ 12345678       order code and serial number
//     # batterie : 83 %
//     # voie 1 : Force (N)               one line per sensor of the device
//     # voies mesurées : 1               current selection, separated by spaces
//     # période : 20 ms                  the one really used, after "G"
//     t(s)<TAB>Force(N)                  header, after "G" and "?"
//     0.000000<TAB>1.25                  one row per measurement
//
// The "# voie" lines give the sensor's own name; the header gives a name usable
// in LibrExAO's formulas (see goDirectColumnName). A missing value is "nan".
//
// Commands, one per line:
//     P <ms>      sampling period, brought into the range of the sensors
//     V 1,3       sensors to measure, by number; "V" alone: the default ones
//     G           start (t = 0)
//     S           stop
//     ?           header again
// P and V take effect at the next G. Without P, the typical period of the
// slowest sensor selected is used. Some sensors exclude each other: the first
// one listed wins, and a "#" line says which was left out.
//
// Time is the index of the sample times the period. Sensors that only report
// events (photogate...) have no period: their rows are dated by the computer
// when no periodic sensor is selected, else they repeat their last value.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "Hid.h"
#include "Transport.h"

namespace exao {

struct GoDirectSensor {
    int number = 0;              // number of the channel in the device
    std::string name, unit;      // UTF-8
    double minValue = 0, maxValue = 0;
    double minPeriodMs = 0;      // fastest sampling
    double maxPeriodMs = 0;
    double typicalPeriodMs = 0;  // suggested sampling
    double granularityMs = 0;    // periods are multiples of this (0 = any)
    uint32_t exclusionMask = 0;  // bit n set: cannot be measured together with sensor n
    bool aperiodic = false;      // reports events rather than regular samples
};

struct GoDirectDeviceInfo {
    std::string path;            // what openGoDirect() takes
    uint16_t vid = 0, pid = 0;
    std::string label;           // shown to the user
    std::string serial;
};

// Devices plugged in. Empty when HID is not available. Cheap enough to be
// called every few seconds by the interface; does not open the devices.
std::vector<GoDirectDeviceInfo> listGoDirect();

// The device with this path and this serial number, nullptr if it is gone. The
// path alone does not tell: Linux gives /dev/hidrawN to the next device plugged.
const GoDirectDeviceInfo* findGoDirect(const std::vector<GoDirectDeviceInfo>& devices, const std::string& path,
                                       const std::string& serial);

// Opens a device. Returns at once; isConnecting() is true while the device is
// being initialised and its sensors are read.
std::unique_ptr<Transport> openGoDirect(const std::string& path, std::string& error);

// Name of a column of measurements: letters and digits only, so that formulas
// can use it. "Relative Humidity" -> "RelativeHumidity", "X-axis acceleration"
// -> "accelerationX". `number` is used when the name gives nothing usable.
std::string goDirectColumnName(const std::string& sensorName, int number);

// The Go Direct protocol over any HidDevice. The dialogue runs on a thread of
// its own, the only one to use the device until close(): no call here waits
// for the sensor, except close(), which lets it stop measuring (a few
// milliseconds; about 0.3 s at most if it does not answer, plus the time of a
// report being sent).
class GoDirectTransport : public Transport {
public:
    GoDirectTransport(std::unique_ptr<HidDevice> device, std::string label);
    ~GoDirectTransport() override;

    bool isOpen() const override;
    bool isConnecting() const override;
    size_t read(char* buffer, size_t max) override;
    bool write(const std::string& commands) override;
    void close() override;
    std::string error() const override;
    std::string description() const override;

    // Known once isOpen() is true.
    const std::vector<GoDirectSensor>& sensors() const;
    // Numbers of the sensors measured.
    std::vector<int> selectedSensors() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace exao
