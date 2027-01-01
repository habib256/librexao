// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// An acquisition session: reads a transport, parses the lines and builds
// columns of measurements that the application shows live, then transfers
// to a page of the document.
#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "Analysis.h"
#include "LineParser.h"
#include "Transport.h"

namespace exao {

enum class TimeSource {
    Auto,     // the device's first column when it is named like a time, else the computer's clock
    Device,   // first column sent by the device
    Host,     // a time column is added from the computer's clock
    None,     // no time column
};

struct AcqConfig {
    TimeSource timeSource = TimeSource::Auto;
    double duration = 0;         // seconds; 0 = until stopped
    int maxPoints = 0;           // 0 = unlimited
    bool pointByPoint = false;   // rows are kept only on capturePoint()
    // Commands of the LibrExAO firmware: sampling period and start. Boards
    // running any other sketch simply ignore them.
    bool sendCommands = true;
    double periodMs = 50;
    // Lines sent before the period and the start, each ended by '\n' ("V 1,3\n").
    std::string setup;
    // When not empty, what the transport must describe itself as once connected:
    // the settings were chosen for that very device.
    std::string device;
};

class Acquisition {
public:
    enum class State { Idle, Connecting, Running, Finished, Error };

    ~Acquisition();
    void start(std::unique_ptr<Transport> transport, const AcqConfig& config);
    void stop();
    // To call regularly (once per frame). Returns true when data changed.
    bool poll();

    State state() const { return state_; }
    std::string status() const;
    const std::vector<std::string>& names() const { return names_; }
    const std::vector<std::string>& units() const { return units_; }
    const std::vector<Column>& columns() const { return columns_; }
    size_t rows() const { return columns_.empty() ? 0 : columns_[0].size(); }
    // Latest values received, whatever the mode (live display).
    const std::vector<double>& latest() const { return latest_; }
    const std::vector<std::string>& latestNames() const { return parser_.names(); }
    const std::vector<std::string>& log() const { return log_; }
    // Why the session ended by itself before its term, "" otherwise. The rows
    // received until then are kept, and the state is Finished if there are any.
    const std::string& error() const { return error_; }
    // True once for each session ended with rows, however it ended: they are to
    // be transferred now, as the next start() forgets them.
    bool takeResults();
    double rate() const { return rate_; }   // rows per second, measured

    // Point-by-point mode: keeps the latest values as a new row, after `manual`,
    // the values typed by the user for the columns `manualNames`. The time sent
    // by the device is left out, unless there would be a single column.
    bool capturePoint(const std::vector<std::string>& manualNames = {},
                      const std::vector<double>& manual = {});
    void sendLine(const std::string& text);
    void clear();

private:
    using Clock = std::chrono::steady_clock;
    std::unique_ptr<Transport> transport_;
    LineParser parser_;
    AcqConfig config_;
    State state_ = State::Idle;
    std::string error_;
    std::vector<std::string> names_, units_, log_;
    std::vector<Column> columns_;
    std::vector<double> latest_;
    Clock::time_point opened_, t0_, rateMark_;
    bool taken_ = false;   // by takeResults()
    bool commandsSent_ = false, timed_ = false, hostTime_ = false, layoutDone_ = false;
    double timeScale_ = 1.0, deviceT0_ = 0;
    size_t rateCount_ = 0;
    double rate_ = 0;

    void layout();
    void addRow(const std::vector<double>& row);
    void note(const std::string& message);
};

// A built-in device for trying the software without hardware: charge of a
// capacitor through a resistor, with measurement noise, at 50 rows a second.
std::unique_ptr<Transport> openSimulator();

} // namespace exao
