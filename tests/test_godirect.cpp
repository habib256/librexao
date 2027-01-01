// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Go Direct protocol, against a simulated sensor. The simulation follows the
// packets described by Vernier's published libraries; its byte values are
// written out here on purpose, independently of the implementation.
#include "GoDirect.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

#include "Acquisition.h"
#include "Expr.h"
#include "LineParser.h"
#include "check.h"

using namespace exao;
using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

namespace {

struct FakeSensor {
    int number;
    std::string name, unit;
    uint32_t minUs, typicalUs, exclusion;
    uint8_t mode = 0;
    uint32_t id = 42;
};

template <class T> void put(Bytes& b, T v) {   // the tests run on little-endian machines
    uint8_t raw[sizeof v];
    std::memcpy(raw, &v, sizeof v);
    b.insert(b.end(), raw, raw + sizeof v);
}
void putText(Bytes& b, const std::string& s, size_t size) {
    for (size_t i = 0; i < size; ++i) b.push_back(i < s.size() ? (uint8_t)s[i] : 0);
}

// State shared with the test, which outlives the device.
struct Fake {
    std::mutex mutex;
    std::vector<FakeSensor> sensors;
    uint32_t defaultMask = 2;
    uint32_t availableExtra = 0;
    std::deque<Bytes> reports;      // towards the computer
    Bytes incoming;
    std::vector<Bytes> commands;    // whole packets received
    uint32_t startMask = 0, periodUs = 0;
    bool measuring = false, unplugged = false, closed = false, mute = false;
    int ignoreInits = 0;
    uint8_t startStatus = 0, periodStatus = 0;
    int badChecksums = 0, badReports = 0, badCounters = 0;
    int lastCounter = -1;
    std::function<void(Fake&)> onStart;

    uint8_t lastCommand() {
        std::lock_guard<std::mutex> lock(mutex);
        return commands.empty() ? 0 : commands.back()[4];
    }
    // Commands, as far as received, all well formed.
    bool wellDriven() {
        std::lock_guard<std::mutex> lock(mutex);
        return badChecksums == 0 && badReports == 0 && badCounters == 0;
    }
    uint32_t lastPeriod() {
        std::lock_guard<std::mutex> lock(mutex);
        return periodUs;
    }

    // A packet cut into reports of 64 bytes, padded with garbage.
    void send(const Bytes& p) {
        for (size_t at = 0; at < p.size(); at += 63) {
            size_t n = std::min<size_t>(63, p.size() - at);
            Bytes r(64, 0xEE);
            r[0] = (uint8_t)n;
            std::copy(p.begin() + (long)at, p.begin() + (long)(at + n), r.begin() + 1);
            reports.push_back(r);
        }
    }
    void reply(uint8_t command, uint8_t counter, const Bytes& payload) {
        Bytes p = {0x98, (uint8_t)(payload.size() + 6), 0, 0, command, counter};
        p.insert(p.end(), payload.begin(), payload.end());
        send(p);
    }
    void measure(Bytes body) {   // type and what follows
        Bytes p = {0x20, (uint8_t)(body.size() + 4), 0, 0};
        p.insert(p.end(), body.begin(), body.end());
        send(p);
    }
    void normal(uint16_t mask, uint8_t count, const std::vector<float>& values) {
        Bytes b = {0x06};
        put(b, mask);
        b.push_back(count);
        b.push_back(0);
        for (float v : values) put(b, v);
        measure(b);
    }
    void wide(uint32_t mask, uint8_t count, const std::vector<float>& values) {
        Bytes b = {0x07};
        put(b, mask);
        b.push_back(count);
        b.push_back(0);
        for (float v : values) put(b, v);
        measure(b);
    }
    template <class T> void single(uint8_t type, uint8_t sensor, const std::vector<T>& values) {
        Bytes b = {type, 0, sensor, (uint8_t)values.size()};
        for (T v : values) put(b, v);
        measure(b);
    }

    void received(const Bytes& p) {
        commands.push_back(p);
        uint8_t sum = 0;
        for (size_t i = 0; i < p.size(); ++i) if (i != 3) sum = (uint8_t)(sum + p[i]);
        if (p[0] != 0x58 || sum != p[3]) { ++badChecksums; return; }
        if (p[4] == 0x1A) {
            static const Bytes init = {0x1a, 0xa5, 0x4a, 0x06, 0x49, 0x07, 0x48, 0x08, 0x47, 0x09, 0x46,
                                       0x0a, 0x45, 0x0b, 0x44, 0x0c, 0x43, 0x0d, 0x42, 0x0e, 0x41};
            if (Bytes(p.begin() + 4, p.end()) != init || p[2] != 0xFE) ++badChecksums;
            if (ignoreInits > 0) { --ignoreInits; return; }
        } else if (lastCounter >= 0 && p[2] != (uint8_t)(lastCounter - 1)) {
            ++badCounters;
        }
        lastCounter = p[2];
        if (mute) return;
        Bytes r;
        switch (p[4]) {
            case 0x10:
                r = {0, 0, 1, 2, 3, 0, 1, 4, 5, 0, 83, 0};
                break;
            case 0x55:
                putText(r, "GDX-TST", 16);
                putText(r, "0F100123", 16);
                putText(r, "GDX-TST 0F100123", 32);
                r.resize(64 + 88, 0);
                break;
            case 0x56: put(r, defaultMask); break;
            case 0x51: {
                uint32_t m = availableExtra;
                for (auto& s : sensors) m |= 1u << s.number;
                put(r, m);
                break;
            }
            case 0x50: {
                FakeSensor s{p[5], "", "", 0, 0, 0, 0, 0};
                for (auto& x : sensors) if (x.number == p[5]) s = x;
                r.push_back((uint8_t)s.number);
                r.push_back(0);
                put(r, s.id);
                r.push_back(0);
                r.push_back(s.mode);
                putText(r, s.name, 60);
                putText(r, s.unit, 32);
                put(r, 0.1); put(r, -50.0); put(r, 50.0);
                put(r, s.minUs);
                put(r, (uint64_t)3600000000ull);
                put(r, s.typicalUs);
                put(r, (uint32_t)1000);
                put(r, s.exclusion);
                if (r.size() != 148) ++badReports;
                break;
            }
            case 0x1B:
                if (p.size() != 15 || p[5] != 0xFF) { ++badReports; return; }
                std::memcpy(&periodUs, &p[7], 4);
                r = {periodStatus};
                break;
            case 0x18:
                if (p.size() != 19 || p[5] != 0xFF || p[6] != 0x01) { ++badReports; return; }
                std::memcpy(&startMask, &p[7], 4);
                r = {startStatus};
                measuring = startStatus == 0;
                break;
            case 0x19: if (p.size() != 11) ++badReports; measuring = false; r = {0}; break;
            default: r = {0}; break;
        }
        reply(p[4], p[2], r);
        if (p[4] == 0x18 && measuring && onStart) onStart(*this);
    }
};

class FakeDevice : public HidDevice {
public:
    explicit FakeDevice(Fake& f) : f_(f) {}
    bool write(const uint8_t* data, size_t size) override {
        std::lock_guard<std::mutex> lock(f_.mutex);
        if (f_.unplugged) return false;
        if (size != 65 || data[0] != 0 || data[1] == 0 || data[1] > 63) { ++f_.badReports; return true; }
        f_.incoming.insert(f_.incoming.end(), data + 2, data + 2 + data[1]);
        if (f_.incoming.size() >= 2 && f_.incoming.size() >= f_.incoming[1]) {
            Bytes p;
            p.swap(f_.incoming);
            f_.received(p);
        }
        return true;
    }
    int read(uint8_t* buffer, size_t max, int timeoutMs) override {
        auto until = Clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(f_.mutex);
                if (f_.unplugged) return -1;
                if (!f_.reports.empty()) {
                    Bytes r = f_.reports.front();
                    f_.reports.pop_front();
                    size_t n = std::min(max, r.size());
                    std::copy(r.begin(), r.begin() + (long)n, buffer);
                    return (int)n;
                }
            }
            if (Clock::now() >= until) return 0;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    void close() override { f_.closed = true; }

private:
    Fake& f_;
};

void sleepFor(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Session {
    std::unique_ptr<GoDirectTransport> t;
    std::string text;
    explicit Session(Fake& f) : t(std::make_unique<GoDirectTransport>(std::make_unique<FakeDevice>(f), "test")) {}
    void drain() {
        char buf[100];
        while (size_t n = t->read(buf, sizeof buf)) text.append(buf, n);
    }
    bool open(int ms = 3000) {
        for (int i = 0; i < ms && t->isConnecting(); ++i) sleepFor(1);
        drain();
        return t->isOpen();
    }
    // Waits until the text holds `s`.
    bool expect(const std::string& s, int ms = 3000) {
        for (int i = 0; i < ms; ++i) {
            drain();
            if (text.find(s) != std::string::npos) return true;
            sleepFor(1);
        }
        std::printf("missing \"%s\" in:\n%s\n", s.c_str(), text.c_str());
        return false;
    }
    std::vector<std::vector<double>> rows(size_t n, LineParser& p, int ms = 3000) {
        std::vector<std::vector<double>> r;
        for (int i = 0; i < ms && r.size() < n; ++i) {
            drain();
            p.feed(text.data(), text.size());
            text.clear();
            for (auto& x : p.takeRows()) r.push_back(x);
            sleepFor(1);
        }
        return r;
    }
};

bool has(const std::string& text, const std::string& s) { return text.find(s) != std::string::npos; }

Fake& motion(Fake& f) {
    f.sensors = {{1, "Force", "N", 1000, 20000, 0},
                 {2, "X-axis acceleration", "m/s\xC2\xB2", 1000, 20000, 1u << 5},
                 {3, "Y-axis acceleration", "m/s\xC2\xB2", 4000, 50000, 0},
                 {5, "Acceleration (high, X)", "m/s\xC2\xB2", 1000, 20000, 1u << 2}};
    return f;
}

void testNames() {
    CHECK(goDirectColumnName("Force", 1) == "Force");
    CHECK(goDirectColumnName("X-axis acceleration", 2) == "accelerationX");
    CHECK(goDirectColumnName("Relative Humidity", 2) == "RelativeHumidity");
    CHECK(goDirectColumnName("CO2 Gas", 1) == "CO2Gas");
    CHECK(goDirectColumnName("2nd probe", 1) == "v2ndProbe");
    CHECK(goDirectColumnName("", 4) == "voie4");
    CHECK(goDirectColumnName(" -/ ", 4) == "voie4");
    CHECK(goDirectColumnName("t", 4) == "t4");
    CHECK(goDirectColumnName("e", 4) == "e4");
    for (const char* n : {"Light and UV", "Temp\xC3\xA9rature", "a_b", "50%", "Gate 1 State"})
        CHECK(isValidName(goDirectColumnName(n, 1)));
}

void testOpening() {
    Fake f;
    motion(f);
    f.availableExtra = 1u << 7;   // announced, but without any sensor behind
    Session s(f);
    CHECK(s.open());
    CHECK(has(s.text, "# LibrExAO 1 godirect\n"));
    CHECK(has(s.text, "# capteur : GDX-TST 0F100123\n"));
    CHECK(has(s.text, "# batterie : 83 %\n"));
    CHECK(has(s.text, "# voie 1 : Force (N)\n"));
    CHECK(has(s.text, "# voie 2 : X-axis acceleration (m/s\xC2\xB2)\n"));
    CHECK(has(s.text, "# voie 5 : Acceleration high X (m/s\xC2\xB2)\n"));
    CHECK(!has(s.text, "# voie 7"));
    CHECK(has(s.text, "# voies mesurées : 1\n"));
    CHECK(s.t->description() == "Vernier Go Direct GDX-TST 0F100123");
    CHECK(s.t->sensors().size() == 4);
    const GoDirectSensor& a = s.t->sensors()[2];
    CHECK(a.number == 3 && a.name == "Y-axis acceleration");
    CHECK_NEAR(a.minPeriodMs, 4, 0);
    CHECK_NEAR(a.typicalPeriodMs, 50, 0);
    CHECK_NEAR(a.maxPeriodMs, 3600000, 0);
    CHECK_NEAR(a.minValue, -50, 0);
    CHECK_NEAR(a.maxValue, 50, 0);
    CHECK(s.t->selectedSensors() == std::vector<int>{1});
    // none of the information lines may be taken for a header or for data
    LineParser p;
    p.feed(s.text.data(), s.text.size());
    CHECK(!p.hasColumns());
    CHECK(p.takeMessages().size() == 8);

    s.t->close();
    CHECK(!s.t->isOpen() && !s.t->isConnecting() && f.closed);
    CHECK(!s.t->write("G\n"));
    size_t n = f.commands.size();
    CHECK(n >= 2 && f.commands[n - 2][4] == 0x19 && f.commands[n - 1][4] == 0x54);
    CHECK(f.wellDriven());
    s.t->close();   // harmless
}

void testMeasure() {
    Fake f;
    motion(f);
    Session s(f);
    CHECK(s.open());
    f.onStart = [](Fake& d) {
        d.measure({0x0C, 1, 2, 3, 4, 5, 6, 7, 8});   // start time: ignored
        d.normal(1 << 1, 3, {1.5f, -2.25f, 1e-5f});
        d.measure({0x0E, 1, 2, 3, 4});               // period: ignored
        d.measure({0x33, 1, 2, 3, 4});               // unknown: ignored
        d.normal(1 << 1, 1, {4.0f});
        d.normal(1 << 1, 20, {1.0f});                // announces more than it holds
        d.single<float>(0x08, 1, {5.0f});
    };
    s.t->write("P 1");   // a command in two parts
    s.t->write("0\nG\n");
    CHECK(s.expect("# période : 10 ms\nt(s)\tForce(N)\n"));
    CHECK(s.expect("0.000000\t1.5\n0.010000\t-2.25\n0.020000\t1e-05\n0.030000\t4\n"));
    CHECK(s.expect("# paquet de mesures illisible ignoré\n"));
    CHECK(s.expect("0.040000\t5\n"));
    CHECK(f.periodUs == 10000 && f.startMask == 2);

    // a second start stops the first one, and time starts again
    s.text.clear();
    f.onStart = [](Fake& d) { d.normal(1 << 1, 1, {7.0f}); };
    s.t->write("g\r\n");
    CHECK(s.expect("t(s)\tForce(N)\n0.000000\t7\n"));
    s.t->write("S\n");
    for (int i = 0; i < 1000 && f.lastCommand() != 0x19; ++i) sleepFor(1);
    sleepFor(20);
    s.drain();
    s.text.clear();
    { std::lock_guard<std::mutex> lock(f.mutex); CHECK(!f.measuring); f.normal(1 << 1, 1, {8.0f}); }
    s.t->write("?\n");
    CHECK(s.expect("t(s)\tForce(N)\n"));
    CHECK(!has(s.text, "\t8"));   // measured after the stop
    CHECK(f.wellDriven());
}

void testPeriod() {
    Fake f;
    motion(f);
    Session s(f);
    CHECK(s.open());
    s.t->write("G\n");   // nothing asked for: typical period
    CHECK(s.expect("# période : 20 ms\n"));
    s.t->write("V 1,3\nG\n");
    CHECK(s.expect("# période : 50 ms\n"));
    s.t->write("P 0.5\nG\n");   // the slowest of the two sensors decides
    CHECK(s.expect("# période : 4 ms (limite du capteur)\n"));
    s.t->write("V 1\nG\n");
    CHECK(s.expect("# période : 1 ms (limite du capteur)\n"));
    s.t->write("P 7.4\nG\n");   // multiple of the granularity
    CHECK(s.expect("# période : 7 ms (limite du capteur)\n"));
    s.t->write("P 9999999999\nG\n");
    CHECK(s.expect("# période : 3.6e+06 ms (limite du capteur)\n"));
    s.t->write("P -3\nP abc\nP 30\nG\n");
    CHECK(s.expect("# période : 30 ms\n"));
    for (int i = 0; i < 1000 && f.lastPeriod() != 30000; ++i) sleepFor(1);
    CHECK(f.lastPeriod() == 30000);
    CHECK(f.wellDriven());
}

void testChannels() {
    Fake f;
    motion(f);
    Session s(f);
    CHECK(s.open());
    s.text.clear();
    s.t->write("V 3 2 1 2,5,9\n");
    CHECK(s.expect("# voies mesurées : 1 2 3\n"));
    CHECK(has(s.text, "# voie 5 écartée : incompatible avec la voie 2\n"));
    CHECK(has(s.text, "# voie 9 inconnue\n"));
    CHECK((s.t->selectedSensors() == std::vector<int>{1, 2, 3}));
    f.onStart = [](Fake& d) {
        d.normal(0x0E, 2, {1, 2, 3, 4, 5, 6});             // all at once
        d.wide(0x0A, 1, {7, 9});                           // in two packets
        d.single<float>(0x08, 2, {8, 11});                 // one ahead
        d.normal(0x0A, 1, {10, 12});
        d.wide(0x2E, 1, {13, 14, 15, 99});                 // with a sensor not asked for
    };
    s.text.clear();
    s.t->write("P 100\nG\n");
    LineParser p;
    auto r = s.rows(5, p);
    CHECK((p.names() == std::vector<std::string>{"t", "Force", "accelerationX", "accelerationY"}));
    CHECK((p.units() == std::vector<std::string>{"s", "N", "m/s\xC2\xB2", "m/s\xC2\xB2"}));
    CHECK(f.startMask == 0x0E);
    CHECK(r.size() == 5);
    for (size_t i = 0; i < r.size(); ++i) {
        CHECK_NEAR(r[i][0], 0.1 * (double)i, 1e-9);
        for (size_t c = 1; c < 4; ++c) CHECK_NEAR(r[i][c], 3.0 * (double)i + (double)c, 1e-6);
    }
    // a sensor that goes silent does not hold the others back for ever
    { std::lock_guard<std::mutex> lock(f.mutex); f.normal(0x0A, 1, {16, 18}); }
    r = s.rows(1, p);
    CHECK(r.size() == 1);
    if (r.size() == 1) {
        CHECK_NEAR(r[0][0], 0.5, 1e-9);
        CHECK_NEAR(r[0][1], 16, 0);
        CHECK(std::isnan(r[0][2]));
        CHECK_NEAR(r[0][3], 18, 0);
    }
    // ... and comes back on the right row
    { std::lock_guard<std::mutex> lock(f.mutex); f.normal(0x0E, 1, {19, 20, 21}); }
    r = s.rows(1, p);
    CHECK(r.size() == 1);
    if (r.size() == 1) { CHECK_NEAR(r[0][0], 0.6, 1e-9); CHECK_NEAR(r[0][2], 20, 0); }

    s.t->write("V\n");
    CHECK(s.expect("# voies mesurées : 1\n"));
}

void testDropped() {
    Fake f;
    motion(f);
    Session s(f);
    CHECK(s.open());
    f.onStart = [](Fake& d) { d.normal(2, 1, {0}); };
    s.t->write("P 100\nG\n");
    LineParser p;
    CHECK(s.rows(1, p).size() == 1);
    sleepFor(1000);   // ten periods, of which only the last one arrives
    { std::lock_guard<std::mutex> lock(f.mutex); f.measure({0x0D, 0, 0, 0}); f.normal(2, 2, {1, 2}); }
    auto r = s.rows(2, p);
    CHECK(r.size() == 2);
    if (r.size() == 2) {
        CHECK(r[1][0] > 0.85 && r[1][0] < 1.65);   // wide: a loaded machine sleeps longer
        CHECK_NEAR(r[1][0] - r[0][0], 0.1, 1e-9);
    }
    bool told = false;
    for (auto& m : p.takeMessages()) told = told || has(m, "perdues");
    CHECK(told);
}

void testEvents() {
    Fake f;
    f.defaultMask = 0;   // no default: the first sensor
    f.sensors = {{0, "Gate State", "", 0, 0, 0, 1}, {1, "Speed", "m/s", 1000, 100000, 0, 1},
                 {2, "Temperature", "\xB0" "C", 1000, 100000, 0, 0}};   // unit in Latin-1
    Session s(f);
    CHECK(s.open());
    CHECK((s.t->selectedSensors() == std::vector<int>{0}));
    CHECK(has(s.text, "# voie 2 : Temperature (°C)\n"));
    s.t->write("V 0,1\n");
    f.onStart = [](Fake& d) {
        d.single<int32_t>(0x0B, 0, {-1});
        d.single<float>(0x0A, 1, {2.5f});
        d.single<int32_t>(0x0B, 0, {123456789});
    };
    s.t->write("G\n");
    CHECK(s.expect("\tnan\n"));
    CHECK(s.expect("\t123456789\t2.5\n"));
    LineParser p;
    auto r = s.rows(3, p);
    CHECK(r.size() == 3);
    if (r.size() == 3) {
        CHECK(r[0][1] == -1 && std::isnan(r[0][2]));
        CHECK(r[1][1] == -1 && r[1][2] == 2.5);
        CHECK(r[0][0] >= 0 && r[0][0] <= r[2][0] && r[2][0] < 2);   // computer's clock
    }
    // together with a periodic sensor, events fill the regular rows
    f.onStart = [](Fake& d) {
        d.single<int32_t>(0x0B, 0, {1});
        d.single<float>(0x08, 2, {20.5f});
        d.single<int32_t>(0x0B, 0, {0});
        d.single<int32_t>(0x09, 2, {-21});
    };
    s.t->write("V 0,2\nP 200\nG\n");
    CHECK(s.expect("t(s)\tGateState\tTemperature(°C)\n0.000000\t1\t20.5\n0.200000\t0\t-21\n"));
}

std::unique_ptr<Transport> device(Fake& f) {
    return std::make_unique<GoDirectTransport>(std::make_unique<FakeDevice>(f), "test");
}
bool ended(const Acquisition& acq) {
    return acq.state() == Acquisition::State::Finished || acq.state() == Acquisition::State::Error;
}
bool pollUntil(Acquisition& acq, const std::function<bool()>& done, int ms = 6000) {
    for (int i = 0; i < ms; ++i) {
        acq.poll();
        if (done()) return true;
        sleepFor(1);
    }
    return false;
}
void unplug(Fake& f) { std::lock_guard<std::mutex> lock(f.mutex); f.unplugged = true; }

// Sessions that end before their term: nothing measured is lost, and the user
// is told why.
void testInterrupted() {
    {   // unplugged while measuring
        Fake f;
        motion(f);
        f.onStart = [](Fake& d) { d.normal(2, 3, {1, 2, 3}); };
        Acquisition acq;
        acq.start(device(f), AcqConfig());
        CHECK(pollUntil(acq, [&] { return acq.rows() == 3; }));
        CHECK(!acq.takeResults());   // not ended yet
        unplug(f);
        CHECK(pollUntil(acq, [&] { return ended(acq); }));
        CHECK(acq.state() == Acquisition::State::Finished && acq.rows() == 3);
        CHECK(has(acq.error(), "débranché"));
        CHECK(has(acq.status(), "Interrompu") && has(acq.status(), "débranché") && has(acq.status(), "3 points"));
        CHECK(!acq.log().empty() && has(acq.log().back(), "débranché"));
        CHECK(acq.takeResults());
        CHECK(!acq.takeResults());   // once only
    }
    for (bool pulled : {false, true}) {   // point by point: stopped, or unplugged
        Fake f;
        motion(f);
        f.onStart = [](Fake& d) { d.normal(2, 1, {4}); };
        Acquisition acq;
        AcqConfig c;
        c.pointByPoint = true;
        acq.start(device(f), c);
        CHECK(pollUntil(acq, [&] { return !acq.latest().empty(); }));
        CHECK(acq.capturePoint({"x"}, {5}) && acq.capturePoint({"x"}, {6}));
        // the value typed is the abscissa; the sensor's time is left out
        CHECK((acq.names() == std::vector<std::string>{"x", "Force"}));
        CHECK((acq.units() == std::vector<std::string>{"", "N"}));
        CHECK((acq.columns()[0] == Column{5, 6}) && (acq.columns()[1] == Column{4, 4}));
        if (pulled) unplug(f);
        else acq.stop();
        CHECK(pollUntil(acq, [&] { return ended(acq); }));
        CHECK(acq.state() == Acquisition::State::Finished && acq.rows() == 2);
        CHECK(acq.error().empty() == !pulled);
        CHECK(acq.takeResults());
    }
    {   // nothing measured: nothing to transfer
        Fake f;
        motion(f);
        Acquisition acq;
        acq.start(device(f), AcqConfig());
        CHECK(pollUntil(acq, [&] { return acq.state() == Acquisition::State::Running; }));
        acq.stop();
        CHECK(acq.state() == Acquisition::State::Finished && !acq.takeResults());
    }
}

// The channels were chosen on one sensor, and another one took its place.
void testSwapped() {
    GoDirectDeviceInfo a, b;
    a.path = "/dev/hidraw3"; a.serial = "0F100123";
    b.path = "/dev/hidraw4"; b.serial = "0F100999";
    const std::vector<GoDirectDeviceInfo> both = {a, b};
    CHECK(findGoDirect(both, a.path, a.serial) == &both[0]);
    CHECK(findGoDirect(both, b.path, b.serial) == &both[1]);
    CHECK(findGoDirect({}, a.path, a.serial) == nullptr);
    b.path = a.path;
    CHECK(findGoDirect({b}, a.path, a.serial) == nullptr);   // same path, other sensor

    for (bool same : {true, false}) {
        Fake f;
        motion(f);
        Acquisition acq;
        AcqConfig c;
        c.device = std::string("Vernier Go Direct GDX-TST ") + (same ? "0F100123" : "0F100999");
        acq.start(device(f), c);
        CHECK(pollUntil(acq, [&] { return ended(acq) || f.lastCommand() == 0x18; }));
        CHECK(acq.state() == (same ? Acquisition::State::Running : Acquisition::State::Error));
        CHECK(same || (has(acq.status(), "a changé") && f.startMask == 0 && f.closed));
    }
}

void testTrouble() {
    {   // the first INIT is lost
        Fake f;
        motion(f);
        f.ignoreInits = 1;
        Session s(f);
        CHECK(s.open(5000));
        CHECK(f.wellDriven());
    }
    for (bool period : {false, true}) {   // start or period refused: no measurement, and it is said
        Fake f;
        motion(f);
        (period ? f.periodStatus : f.startStatus) = 0x02;
        Acquisition acq;
        acq.start(device(f), AcqConfig());
        CHECK(pollUntil(acq, [&] { return ended(acq); }));
        CHECK(acq.state() == Acquisition::State::Error);
        CHECK(has(acq.status(), period ? "refuse la période" : "refuse de démarrer"));
        size_t n = f.commands.size();   // left idle all the same
        CHECK(n >= 2 && f.commands[n - 2][4] == 0x19 && f.commands[n - 1][4] == 0x54);
        CHECK(f.closed && f.wellDriven() && (period ? f.startMask == 0 : f.startMask == 2));
    }
    {   // the other bits of the status do not refuse anything
        Fake f;
        motion(f);
        f.periodStatus = f.startStatus = 0x0C;
        Session s(f);
        CHECK(s.open());
        s.t->write("G\n");
        CHECK(s.expect("t(s)\tForce(N)\n"));
        sleepFor(50);
        CHECK(s.t->isOpen());
    }
    {   // unplugged while measuring: what was measured can still be read
        Fake f;
        motion(f);
        Session s(f);
        CHECK(s.open());
        f.onStart = [](Fake& d) { d.normal(2, 1, {3}); };
        s.t->write("G\n");
        sleepFor(200);
        { std::lock_guard<std::mutex> lock(f.mutex); f.unplugged = true; }
        for (int i = 0; i < 1000 && s.t->isOpen(); ++i) sleepFor(1);
        CHECK(!s.t->isOpen() && !s.t->isConnecting());
        CHECK(has(s.t->error(), "débranché"));
        CHECK(s.expect("0.000000\t3\n"));
    }
    {   // closing does not wait for a device that never answers
        Fake f;
        f.mute = true;
        Session s(f);
        sleepFor(50);
        CHECK(s.t->isConnecting() && s.t->sensors().empty());
        auto t0 = Clock::now();
        s.t->close();
        CHECK(Clock::now() - t0 < std::chrono::milliseconds(500));
        CHECK(f.closed);
    }
    {   // stops answering once open: closing takes a bounded time
        Fake f;
        motion(f);
        Session s(f);
        CHECK(s.open());
        { std::lock_guard<std::mutex> lock(f.mutex); f.mute = true; }
        auto t0 = Clock::now();
        s.t.reset();
        CHECK(Clock::now() - t0 < std::chrono::milliseconds(900));
        CHECK(f.closed);
    }
    {
        GoDirectTransport t(nullptr, "");
        CHECK(!t.isOpen() && !t.isConnecting() && !t.error().empty());
    }
}

// The whole chain, as the application uses it, with a sensor in real time.
void testAcquisition() {
    Fake f;
    motion(f);
    std::atomic<bool> end{false};
    std::thread sensor([&] {
        float v = 0;
        bool was = false;
        while (!end) {
            {
                std::lock_guard<std::mutex> lock(f.mutex);
                if (f.measuring && !was) v = 0;
                was = f.measuring;
                if (f.measuring) { f.normal(2, 2, {v, v + 1}); v += 2; }
            }
            sleepFor(10);
        }
    });
    Acquisition acq;
    AcqConfig c;
    c.periodMs = 5;
    c.maxPoints = 50;
    acq.start(std::make_unique<GoDirectTransport>(std::make_unique<FakeDevice>(f), "test"), c);
    for (int i = 0; i < 6000; ++i) {
        acq.poll();
        if (acq.state() == Acquisition::State::Finished || acq.state() == Acquisition::State::Error) break;
        sleepFor(1);
    }
    CHECK(acq.state() == Acquisition::State::Finished);
    CHECK((acq.names() == std::vector<std::string>{"t", "Force"}));
    CHECK((acq.units() == std::vector<std::string>{"s", "N"}));
    CHECK(acq.rows() == 50);
    bool good = acq.rows() == 50;
    for (size_t i = 0; good && i < 50; ++i)
        good = std::fabs(acq.columns()[0][i] - 0.005 * (double)i) < 1e-9 && acq.columns()[1][i] == (double)i;
    CHECK(good);
    CHECK(!f.measuring && f.closed);
    end = true;
    sensor.join();
}

void testRealBus() {
    std::vector<GoDirectDeviceInfo> found = listGoDirect();
    std::vector<HidDeviceInfo> all = hidEnumerate(0, 0);
    std::printf("HID devices on this computer: %zu, of which Go Direct: %zu\n", all.size(), found.size());
    CHECK(hidAvailable() || all.empty());
    std::string error;
    CHECK(openGoDirect("/nonexistent", error) == nullptr);
    CHECK(!error.empty());
}

} // namespace

int main() {
    testNames();
    testOpening();
    testMeasure();
    testPeriod();
    testChannels();
    testDropped();
    testEvents();
    testTrouble();
    testInterrupted();
    testSwapped();
    testAcquisition();
    testRealBus();
    return report("godirect");
}
