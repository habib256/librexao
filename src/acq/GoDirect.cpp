// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
//
// The protocol, as learnt from Vernier's published libraries: godirect-js and
// GDXLib (BSD 3-clause), godirect-py (GPL-3.0). No code was taken from them.
//
// USB: 64-byte reports without report number; the first byte is the number of
// bytes that follow, and a packet longer than 63 bytes spans several reports.
//
// Command:      58 length counter checksum | command parameters...
// Reply:        xx length   ..      ..     | command counter payload...
// Measurement:  20 length   ..      ..     | type ...
//
// `length` is that of the whole packet; the counter goes down by one at every
// command and comes back in the reply; the checksum is the sum of all the other
// bytes. Numbers are little-endian, times in microseconds.
#include "GoDirect.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#include "Expr.h"
#include "FileIO.h"

namespace exao {

namespace {

using Clock = std::chrono::steady_clock;
using Bytes = std::vector<uint8_t>;

constexpr uint16_t kVernierVid = 0x08F7;
constexpr uint16_t kGoDirectPid = 0x0010;
constexpr size_t kReportSize = 64;

enum Command : uint8_t {
    kGetStatus = 0x10,
    kStart = 0x18,
    kStop = 0x19,
    kInit = 0x1A,
    kSetPeriod = 0x1B,
    kGetSensorInfo = 0x50,
    kGetSensorIds = 0x51,
    kDisconnect = 0x54,
    kGetInfo = 0x55,
    kGetDefaultSensors = 0x56,
};

constexpr uint8_t kMeasurementPacket = 0x20;
enum MeasurementType : uint8_t {
    kNormalReal32 = 0x06,
    kWideReal32 = 0x07,
    kSingleReal32 = 0x08,
    kSingleInt32 = 0x09,
    kAperiodicReal32 = 0x0A,
    kAperiodicInt32 = 0x0B,
    kStartTime = 0x0C,
    kDropped = 0x0D,
    kPeriod = 0x0E,
};

double seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

uint64_t getLe(const uint8_t* p, int bytes) {
    uint64_t v = 0;
    for (int i = bytes; i-- > 0;) v = v << 8 | p[i];
    return v;
}
void putLe(Bytes& b, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) b.push_back((uint8_t)(v >> (8 * i)));
}
double getFloat(const uint8_t* p) {
    uint32_t u = (uint32_t)getLe(p, 4);
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}
double getDouble(const uint8_t* p) {
    uint64_t u = getLe(p, 8);
    double d;
    std::memcpy(&d, &u, sizeof d);
    return d;
}

bool isUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i++];
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : c >= 0xE0 && c < 0xF0 ? 2
                 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        if (more < 0) return false;
        for (; more > 0; --more, ++i)
            if (i >= s.size() || ((unsigned char)s[i] & 0xC0) != 0x80) return false;
    }
    return true;
}

// A text field of fixed size, filled with zeros. Characters that separate
// fields or units in LibrExAO's lines are replaced.
std::string getText(const uint8_t* p, size_t size) {
    std::string s, out;
    for (size_t i = 0; i < size && p[i]; ++i) s += (char)p[i];
    if (!isUtf8(s)) s = cp1252ToUtf8(s);
    for (char c : s) {
        bool blank = (unsigned char)c <= ' ' || c == 0x7F || std::strchr(",;()[]\"", c);
        if (!blank) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

} // namespace

std::string goDirectColumnName(const std::string& sensorName, int number) {
    std::vector<std::string> words(1);
    for (unsigned char c : sensorName) {
        if (std::isalnum(c) || c >= 0x80) words.back() += (char)c;
        else if (!words.back().empty()) words.emplace_back();
    }
    if (words.back().empty()) words.pop_back();
    // "X-axis acceleration": the quantity first, then the axis
    if (words.size() > 2 && words[0].size() == 1 && std::isalpha((unsigned char)words[0][0]) &&
        (words[1] == "axis" || words[1] == "Axis")) {
        words.push_back(words[0]);
        words.erase(words.begin(), words.begin() + 2);
    }
    std::string name;
    for (std::string w : words) {
        if (!name.empty()) w[0] = (char)std::toupper((unsigned char)w[0]);
        name += w;
    }
    if (!name.empty() && std::isdigit((unsigned char)name[0])) name = "v" + name;
    if (!isValidName(name)) return "voie" + std::to_string(number);
    if (name == "t" || isConstant(name)) name += std::to_string(number);
    return name;
}

struct GoDirectTransport::Impl {
    std::unique_ptr<HidDevice> device;
    std::thread thread;
    std::atomic<bool> quit{false};

    enum class Phase { Connecting, Open, Closed };
    std::atomic<Phase> phase{Phase::Connecting};
    // Written by the thread before `phase` becomes Open, constant afterwards.
    std::vector<GoDirectSensor> sensors;

    mutable std::mutex mutex;           // protects the five members below
    std::string out;                    // text for read()
    std::string in;                     // text from write()
    std::string errorText, label;
    std::vector<int> selection;

    // ── Everything below belongs to the thread. ──────────────────────────────
    struct Request {
        Bytes body;                                    // command and parameters
        std::function<void()> onSend;                  // may be empty
        std::function<bool(const Bytes&)> onReply;     // payload; false = unusable
        int timeoutMs = 5000;
        int tries = 1;
    };
    std::deque<Request> queue;
    bool waiting = false;               // queue.front() was sent
    Clock::time_point deadline;
    uint8_t counter = 0xFF;
    bool initialised = false, lost = false;

    Bytes packet;                       // being received, over several reports
    Clock::time_point lastReport;

    std::string orderCode, serial;
    int battery = -1;
    uint32_t defaultMask = 0;
    std::vector<std::string> columnNames;   // one per sensor
    double requestedMs = 0;             // 0 = none asked for

    // Current series
    struct Channel {
        int number = 0;
        bool periodic = true;
        uint64_t next = 0;              // index of its next sample
        double last = std::numeric_limits<double>::quiet_NaN();
    };
    struct Row {
        std::vector<double> values;
        std::vector<bool> present;
        Clock::time_point created;
    };
    bool startWanted = false;           // a START was queued, and no STOP since
    bool collecting = false;            // the START was sent
    std::vector<Channel> channels;
    std::deque<Row> rows;               // incomplete rows, from index `base`
    uint64_t base = 0;
    uint64_t periodUs = 0;
    Clock::time_point started;
    double minLag = 0;                  // shortest delay seen between a sample and its arrival
    bool lagKnown = false, realign = false, dropReported = false, badReported = false;

    // ── Text ─────────────────────────────────────────────────────────────────
    void emit(const std::string& line) {
        std::lock_guard<std::mutex> lock(mutex);
        out += line + "\n";
    }
    void note(const std::string& text) { emit("# " + text); }

    void fail(const std::string& message) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (errorText.empty()) errorText = message;
        }
        lost = true;
        phase = Phase::Closed;
    }

    // The sensor answers but will not measure: ends the session, and lets run()
    // leave the sensor idle.
    void refuse(const std::string& message) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (errorText.empty()) errorText = message;
        }
        phase = Phase::Closed;
        quit = true;
    }
    // First byte of the reply: command not recognised, or ignored.
    static bool refused(const Bytes& reply) { return !reply.empty() && (reply[0] & 0x03) != 0; }

    const GoDirectSensor* sensor(int number) const {
        for (auto& s : sensors) if (s.number == number) return &s;
        return nullptr;
    }

    void emitHeader(const std::vector<int>& numbers) {
        std::string h = "t(s)";
        for (int n : numbers)
            for (size_t i = 0; i < sensors.size(); ++i)
                if (sensors[i].number == n) {
                    h += "\t" + columnNames[i];
                    if (!sensors[i].unit.empty()) h += "(" + sensors[i].unit + ")";
                }
        emit(h);
    }

    void emitRow(double t, const std::vector<double>& values) {
        char buf[40];
        std::snprintf(buf, sizeof buf, "%.6f", t);
        std::string line = buf;
        for (double v : values) {
            if (std::isfinite(v)) {   // single precision; counts in full
                std::snprintf(buf, sizeof buf, v == std::floor(v) && std::fabs(v) < 1e10 ? "\t%.0f" : "\t%.7g", v);
                line += buf;
            } else {
                line += "\tnan";
            }
        }
        emit(line);
    }

    // ── Packets ──────────────────────────────────────────────────────────────
    bool sendCommand(const Bytes& body) {
        if (body[0] == kInit) counter = 0xFF;
        --counter;
        Bytes p = {0x58, (uint8_t)(body.size() + 4), counter, 0};
        p.insert(p.end(), body.begin(), body.end());
        uint8_t sum = 0;
        for (uint8_t b : p) sum = (uint8_t)(sum + b);
        p[3] = sum;
        for (size_t at = 0; at < p.size(); at += kReportSize - 1) {
            size_t n = std::min(p.size() - at, kReportSize - 1);
            uint8_t report[1 + kReportSize] = {0};   // report number 0, then the report
            report[1] = (uint8_t)n;
            std::copy(p.begin() + (long)at, p.begin() + (long)(at + n), report + 2);
            if (!device->write(report, sizeof report)) return false;
        }
        return true;
    }

    void receiveReport(const uint8_t* report, size_t size) {
        if (size < 2) return;
        // A packet begun long ago lost its end: this report starts another one.
        if (!packet.empty() && seconds(Clock::now() - lastReport) > 0.5) packet.clear();
        lastReport = Clock::now();
        // Packets start with a report; what follows their end is padding.
        packet.insert(packet.end(), report + 1, report + size);
        size_t length = packet.size() > 1 ? packet[1] : 0;
        if (length < 5) { packet.clear(); return; }
        if (packet.size() < length) return;
        Bytes p;
        p.swap(packet);
        p.resize(length);
        if (p[0] == kMeasurementPacket) {
            measurement(p);
        } else if (length >= 6 && waiting && p[4] == queue.front().body[0] && p[5] == counter) {
            Request r = std::move(queue.front());
            queue.pop_front();
            waiting = false;
            if (r.onReply && !r.onReply(Bytes(p.begin() + 6, p.end())))
                fail("Réponse inattendue du capteur Go Direct");
        }
    }

    // ── Measurements ─────────────────────────────────────────────────────────
    void measurement(const Bytes& p) {
        if (!collecting) return;
        uint8_t type = p[4];
        std::vector<int> numbers;
        size_t count = 0, at = 0;
        switch (type) {
            case kNormalReal32:
            case kWideReal32: {
                int maskBytes = type == kWideReal32 ? 4 : 2;
                at = 5 + (size_t)maskBytes + 2;
                if (p.size() < at) break;
                uint32_t mask = (uint32_t)getLe(&p[5], maskBytes);
                for (int i = 0; i < 32; ++i) if (mask >> i & 1) numbers.push_back(i);
                count = p[5 + (size_t)maskBytes];
                break;
            }
            case kSingleReal32:
            case kSingleInt32:
            case kAperiodicReal32:
            case kAperiodicInt32:
                at = 8;
                if (p.size() < at) break;
                numbers.push_back(p[6]);
                count = p[7];
                break;
            case kDropped:
                realign = true;
                if (!dropReported) note("des mesures ont été perdues par le capteur : période trop courte ?");
                dropReported = true;
                return;
            default:   // start time, period, future types: nothing to record
                return;
        }
        if (numbers.empty() || count == 0 || p.size() < at + 4 * numbers.size() * count) {
            if (!badReported) note("paquet de mesures illisible ignoré");
            badReported = true;
            return;
        }
        bool isInt = type == kSingleInt32 || type == kAperiodicInt32;
        bool aperiodic = type == kAperiodicReal32 || type == kAperiodicInt32;
        if (!aperiodic) followClock(numbers, count);
        for (size_t k = 0; k < count; ++k)
            for (int n : numbers) {
                double v = isInt ? (double)(int32_t)(uint32_t)getLe(&p[at], 4) : getFloat(&p[at]);
                at += 4;
                for (size_t c = 0; c < channels.size(); ++c)
                    if (channels[c].number == n) store(c, v, aperiodic);
            }
        flushRows();
    }

    // The index of a sample is its rank, so that the clock of the sensor rules.
    // After samples were lost the rank is no longer known: the computer's clock
    // tells how many periods went by.
    void followClock(const std::vector<int>& numbers, size_t count) {
        const Channel* ch = nullptr;
        for (auto& c : channels) if (c.number == numbers[0]) ch = &c;
        if (!ch || periodUs == 0) return;
        double period = periodUs / 1e6, now = seconds(Clock::now() - started);
        uint64_t first = std::max(ch->next, base);
        if (realign) {
            realign = false;
            double end = std::floor((now - minLag) / period + 0.5) + 1;   // index after this packet
            double target = end - (double)count;
            if (target > (double)first) {
                while (!rows.empty()) emitFront();
                base = (uint64_t)target;
                for (auto& c : channels) c.next = base;
                first = base;
            }
        }
        double lag = now - (double)(first + count - 1) * period;
        if (!lagKnown || lag < minLag) minLag = lag;
        lagKnown = true;
    }

    void store(size_t c, double v, bool aperiodic) {
        Channel& ch = channels[c];
        ch.last = v;
        ch.periodic = !aperiodic;
        if (aperiodic) {
            bool anyPeriodic = false;
            for (auto& o : channels) anyPeriodic = anyPeriodic || o.periodic;
            if (anyPeriodic) return;
            std::vector<double> values;
            for (auto& o : channels) values.push_back(o.last);
            emitRow(seconds(Clock::now() - started), values);
            return;
        }
        uint64_t index = std::max(ch.next, base);
        ch.next = index + 1;
        while (base + rows.size() <= index)
            rows.push_back({std::vector<double>(channels.size()), std::vector<bool>(channels.size()), Clock::now()});
        Row& row = rows[(size_t)(index - base)];
        row.values[c] = v;
        row.present[c] = true;
    }

    void emitFront() {
        Row& row = rows.front();
        for (size_t c = 0; c < channels.size(); ++c)
            if (!row.present[c])
                row.values[c] = channels[c].periodic ? std::numeric_limits<double>::quiet_NaN() : channels[c].last;
        emitRow((double)(base * periodUs) / 1e6, row.values);
        rows.pop_front();
        ++base;
    }

    // Sensors may come in separate packets: a row waits for all of them, but
    // neither for ever nor behind an unbounded queue.
    void flushRows() {
        double patience = std::max(1.0, 2.0 * periodUs / 1e6);
        while (!rows.empty()) {
            bool complete = true;
            for (size_t c = 0; c < channels.size(); ++c)
                if (channels[c].periodic && !rows.front().present[c]) complete = false;
            if (!complete && rows.size() <= 256 && seconds(Clock::now() - rows.front().created) < patience) break;
            emitFront();
        }
    }

    // ── Selection and commands ───────────────────────────────────────────────
    void select(const std::vector<int>& wanted) {
        std::vector<int> kept;
        for (int n : wanted) {
            const GoDirectSensor* s = sensor(n);
            if (!s) { note("voie " + std::to_string(n) + " inconnue"); continue; }
            if (std::find(kept.begin(), kept.end(), n) != kept.end()) continue;
            int rival = -1;
            for (int k : kept)
                if ((s->exclusionMask >> k & 1) || (sensor(k)->exclusionMask >> n & 1)) rival = k;
            if (rival >= 0) {
                note("voie " + std::to_string(n) + " écartée : incompatible avec la voie " + std::to_string(rival));
                continue;
            }
            kept.push_back(n);
        }
        std::sort(kept.begin(), kept.end());
        if (!kept.empty()) {
            std::lock_guard<std::mutex> lock(mutex);
            selection = kept;
        }
        std::string text = "voies mesurées :";
        for (int n : selection) text += " " + std::to_string(n);
        note(text);
    }

    void selectDefault() {
        std::vector<int> wanted;
        for (auto& s : sensors) if (defaultMask >> s.number & 1) wanted.push_back(s.number);
        if (wanted.empty()) wanted.push_back(sensors[0].number);
        select(wanted);
    }

    // The period asked for, within what the selected sensors can do.
    uint64_t usablePeriodUs(const std::vector<int>& numbers) const {
        double lo = 0, hi = 0, step = 0, typical = 0;
        for (int n : numbers) {
            const GoDirectSensor* s = sensor(n);
            lo = std::max(lo, s->minPeriodMs);
            if (s->maxPeriodMs > 0) hi = hi > 0 ? std::min(hi, s->maxPeriodMs) : s->maxPeriodMs;
            step = std::max(step, s->granularityMs);
            typical = std::max(typical, s->typicalPeriodMs);
        }
        double ms = requestedMs > 0 ? requestedMs : typical > 0 ? typical : 100.0;
        if (hi > 0) ms = std::min(ms, hi);
        ms = std::max(ms, lo);
        if (step > 0) {
            ms = std::floor(ms / step + 0.5) * step;
            if (ms < lo - 1e-9) ms += step;
        }
        return (uint64_t)std::max(1.0, std::floor(ms * 1000.0 + 0.5));
    }

    void start() {
        if (startWanted) stop();
        startWanted = true;
        std::vector<int> numbers = selection;   // only this thread writes it
        uint64_t us = usablePeriodUs(numbers);
        uint32_t mask = 0;
        for (int n : numbers) mask |= 1u << n;

        Bytes setPeriod = {kSetPeriod, 0xFF, 0x00};   // 0xFF: all the channels
        putLe(setPeriod, us, 8);
        queue.push_back({setPeriod, {}, [this](const Bytes& r) {
            if (refused(r)) refuse("Le capteur Go Direct refuse la période demandée");
            return true;
        }});

        Bytes go = {kStart, 0xFF, 0x01};   // 0x01: first sample at time 0
        putLe(go, mask, 4);
        putLe(go, 0, 8);                   // start now
        auto onSend = [this, numbers, us] {
            channels.clear();
            for (int n : numbers) {
                Channel c;
                c.number = n;
                c.periodic = !sensor(n)->aperiodic;
                channels.push_back(c);
            }
            rows.clear();
            base = 0;
            periodUs = us;
            lagKnown = realign = dropReported = badReported = false;
            minLag = 0;
            started = Clock::now();
            collecting = true;
            char buf[64];
            std::snprintf(buf, sizeof buf, "période : %.6g ms", us / 1000.0);
            std::string text = buf;
            if (requestedMs > 0 && std::fabs(us / 1000.0 - requestedMs) > 1e-3) text += " (limite du capteur)";
            note(text);
            emitHeader(numbers);
        };
        auto onReply = [this](const Bytes& r) {
            if (refused(r)) refuse("Le capteur Go Direct refuse de démarrer la mesure");
            return true;
        };
        queue.push_back({go, onSend, onReply});
    }

    static Bytes stopBody() { return {kStop, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF}; }

    void stop() {
        if (!startWanted) return;
        startWanted = collecting = false;
        rows.clear();
        queue.push_back({stopBody(), [this] { collecting = false; }, [](const Bytes&) { return true; }});
    }

    void command(const std::string& line) {
        size_t at = line.find_first_not_of(" \t");
        if (at == std::string::npos) return;
        const char* arg = line.c_str() + at + 1;
        switch (line[at]) {
            case 'P': case 'p': {
                double ms = std::atof(arg);
                if (ms > 0 && std::isfinite(ms)) requestedMs = ms;
                break;
            }
            case 'V': case 'v': {
                std::vector<int> wanted;
                while (*arg) {
                    if (std::isdigit((unsigned char)*arg)) {
                        char* end = nullptr;
                        wanted.push_back((int)std::min(std::strtol(arg, &end, 10), 999L));
                        arg = end;
                    } else {
                        ++arg;
                    }
                }
                if (wanted.empty()) selectDefault();
                else select(wanted);
                break;
            }
            case 'G': case 'g': start(); break;
            case 'S': case 's': stop(); break;
            case '?': {
                std::vector<int> numbers;
                if (collecting) for (auto& c : channels) numbers.push_back(c.number);
                emitHeader(collecting ? numbers : selection);
                break;
            }
            default: break;
        }
    }

    void takeCommands() {
        std::vector<std::string> lines;
        {
            std::lock_guard<std::mutex> lock(mutex);
            size_t eol;
            while ((eol = in.find_first_of("\r\n")) != std::string::npos) {
                lines.push_back(in.substr(0, eol));
                in.erase(0, eol + 1);
            }
        }
        for (auto& l : lines) command(l);
    }

    // ── Initialisation ───────────────────────────────────────────────────────
    void begin() {
        // INIT is followed by a fixed sequence: A5, then 4A 06 49 07 ... 42 0E 41
        Bytes init = {kInit, 0xA5};
        for (uint8_t k = 0; k < 9; ++k) {
            init.push_back((uint8_t)(0x4A - k));
            init.push_back((uint8_t)(0x06 + k));
        }
        init.push_back(0x41);
        // A sensor just plugged in, or left measuring, may miss the first one.
        queue.push_back({init, {}, [this](const Bytes&) { initialised = true; return true; }, 2000, 3});
        queue.push_back({{kGetStatus}, {}, [this](const Bytes& r) {
            if (r.size() >= 12) battery = r[10];
            return true;
        }});
        queue.push_back({{kGetInfo}, {}, [this](const Bytes& r) {
            if (r.size() < 64) return false;
            orderCode = getText(&r[0], 16);
            serial = getText(&r[16], 16);
            std::string name = getText(&r[32], 32);
            std::string text = "Vernier Go Direct " + (orderCode.empty() ? name : orderCode + " " + serial);
            std::lock_guard<std::mutex> lock(mutex);
            if (!orderCode.empty() || !name.empty()) label = text;
            return true;
        }});
        queue.push_back({{kGetDefaultSensors}, {}, [this](const Bytes& r) {
            if (r.size() < 4) return false;
            defaultMask = (uint32_t)getLe(&r[0], 4);
            return true;
        }});
        queue.push_back({{kGetSensorIds}, {}, [this](const Bytes& r) {
            if (r.size() < 4) return false;
            uint32_t mask = (uint32_t)getLe(&r[0], 4);
            int last = -1;
            for (int i = 0; i < 32; ++i) if (mask >> i & 1) last = i;
            if (last < 0) { fail("Ce capteur Go Direct n'annonce aucune voie de mesure"); return true; }
            for (int i = 0; i <= last; ++i)
                if (mask >> i & 1)
                    queue.push_back({{kGetSensorInfo, (uint8_t)i}, {}, [this, i, last](const Bytes& p) {
                        if (!sensorInfo(i, p)) return false;
                        if (i == last) ready();
                        return true;
                    }});
            return true;
        }});
    }

    bool sensorInfo(int number, const Bytes& r) {
        if (r.size() < 148) return false;
        if (getLe(&r[2], 4) == 0) return true;   // a channel that exists, with no sensor behind
        GoDirectSensor s;
        s.number = number;
        s.aperiodic = r[7] == 1;
        s.name = getText(&r[8], 60);
        s.unit = getText(&r[68], 32);
        s.minValue = getDouble(&r[108]);
        s.maxValue = getDouble(&r[116]);
        s.minPeriodMs = getLe(&r[124], 4) / 1000.0;
        s.maxPeriodMs = (double)getLe(&r[128], 8) / 1000.0;
        s.typicalPeriodMs = getLe(&r[136], 4) / 1000.0;
        s.granularityMs = getLe(&r[140], 4) / 1000.0;
        s.exclusionMask = (uint32_t)getLe(&r[144], 4);
        sensors.push_back(s);
        return true;
    }

    void ready() {
        if (sensors.empty()) { fail("Ce capteur Go Direct n'annonce aucune voie de mesure"); return; }
        for (auto& s : sensors) {
            std::string n = goDirectColumnName(s.name, s.number);
            while (std::find(columnNames.begin(), columnNames.end(), n) != columnNames.end())
                n += std::to_string(s.number);
            columnNames.push_back(n);
        }
        note("LibrExAO 1 godirect");
        note("capteur : " + orderCode + " " + serial);
        if (battery >= 0 && battery <= 100) note("batterie : " + std::to_string(battery) + " %");
        for (auto& s : sensors)
            note("voie " + std::to_string(s.number) + " : " + s.name + (s.unit.empty() ? "" : " (" + s.unit + ")"));
        selectDefault();
        phase = Phase::Open;
    }

    // ── Thread ───────────────────────────────────────────────────────────────
    void step(int timeoutMs) {
        if (!waiting && !queue.empty()) {
            Request& r = queue.front();
            if (r.onSend) r.onSend();
            waiting = true;
            deadline = Clock::now() + std::chrono::milliseconds(r.timeoutMs);
            if (!sendCommand(r.body)) { fail("Capteur Go Direct débranché, ou envoi impossible"); return; }
        }
        uint8_t report[kReportSize + 1];
        int n = device->read(report, sizeof report, timeoutMs);
        if (n < 0) { fail("Capteur Go Direct débranché"); return; }
        if (n > 0) receiveReport(report, (size_t)n);
        if (collecting) flushRows();
        if (waiting && Clock::now() > deadline) {
            waiting = false;   // sent again, or given up
            if (--queue.front().tries <= 0) fail("Le capteur Go Direct ne répond pas");
        }
    }

    // Leaves the sensor idle, so that it can be opened again and sleep.
    void finish() {
        queue.clear();
        waiting = collecting = false;
        auto yes = [](const Bytes&) { return true; };
        queue.push_back({stopBody(), {}, yes});
        queue.push_back({{kDisconnect}, {}, yes});
        int wait = initialised ? 150 : 0;   // for each of the two replies
        while (!lost && !queue.empty()) {
            size_t left = queue.size();
            Clock::time_point until = Clock::now() + std::chrono::milliseconds(wait);
            do step(wait ? 5 : 0);
            while (!lost && queue.size() == left && Clock::now() < until);
            if (queue.size() == left) { queue.pop_front(); waiting = false; }
        }
    }

    void run() {
        begin();
        while (!quit && !lost) {
            if (phase == Phase::Open) takeCommands();
            step(5);
        }
        if (!lost) finish();
    }
};

GoDirectTransport::GoDirectTransport(std::unique_ptr<HidDevice> device, std::string label)
    : impl_(std::make_unique<Impl>()) {
    impl_->device = std::move(device);
    impl_->label = std::move(label);
    if (!impl_->device) {
        impl_->fail("Aucun capteur Go Direct");
        return;
    }
    try {
        impl_->thread = std::thread([p = impl_.get()] { p->run(); });
    } catch (const std::system_error&) {   // e.g. in the browser, without threads
        impl_->fail("Impossible de lancer la lecture du capteur Go Direct");
    }
}

GoDirectTransport::~GoDirectTransport() { GoDirectTransport::close(); }

bool GoDirectTransport::isOpen() const { return impl_->phase == Impl::Phase::Open; }
bool GoDirectTransport::isConnecting() const { return impl_->phase == Impl::Phase::Connecting; }

size_t GoDirectTransport::read(char* buffer, size_t max) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    size_t n = std::min(max, impl_->out.size());
    std::copy(impl_->out.begin(), impl_->out.begin() + (long)n, buffer);
    impl_->out.erase(0, n);
    return n;
}

bool GoDirectTransport::write(const std::string& commands) {
    if (!isOpen()) return false;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->in += commands;
    return true;
}

void GoDirectTransport::close() {
    impl_->quit = true;
    if (impl_->thread.joinable()) impl_->thread.join();
    impl_->phase = Impl::Phase::Closed;
    if (impl_->device) impl_->device->close();
    impl_->device.reset();
}

std::string GoDirectTransport::error() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->errorText;
}
std::string GoDirectTransport::description() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->label;
}
const std::vector<GoDirectSensor>& GoDirectTransport::sensors() const {
    static const std::vector<GoDirectSensor> none;
    return isConnecting() ? none : impl_->sensors;
}
std::vector<int> GoDirectTransport::selectedSensors() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->selection;
}

std::vector<GoDirectDeviceInfo> listGoDirect() {
    std::vector<GoDirectDeviceInfo> out;
    for (auto& d : hidEnumerate(kVernierVid, kGoDirectPid)) {
        bool known = false;   // some systems list a device once per usage
        for (auto& o : out) known = known || o.path == d.path;
        if (known) continue;
        GoDirectDeviceInfo info;
        info.path = d.path;
        info.vid = d.vid;
        info.pid = d.pid;
        info.serial = d.serial;
        info.label = "Vernier Go Direct";
        if (!d.product.empty() && d.product.find("Go Direct") == std::string::npos) info.label += " " + d.product;
        if (!d.serial.empty() && d.product.find(d.serial) == std::string::npos) info.label += " n° " + d.serial;
        out.push_back(info);
    }
    return out;
}

const GoDirectDeviceInfo* findGoDirect(const std::vector<GoDirectDeviceInfo>& devices, const std::string& path,
                                       const std::string& serial) {
    for (auto& d : devices)
        if (d.path == path && d.serial == serial) return &d;
    return nullptr;
}

std::unique_ptr<Transport> openGoDirect(const std::string& path, std::string& error) {
    std::unique_ptr<HidDevice> device = hidOpen(path, error);
    if (!device) return nullptr;
    return std::make_unique<GoDirectTransport>(std::move(device), "Vernier Go Direct");
}

} // namespace exao
