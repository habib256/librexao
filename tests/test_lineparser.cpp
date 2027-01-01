// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include <algorithm>
#include <chrono>
#include <thread>

#include "Acquisition.h"
#include "LineParser.h"
#include "check.h"

using namespace exao;

static void feed(LineParser& p, const std::string& s) { p.feed(s.data(), s.size()); }

int main() {
    {   // one value per line, as Serial.println(x) sends it; CRLF line ends
        LineParser p;
        feed(p, "12.5\r\n13\r\n");
        auto rows = p.takeRows();
        CHECK(rows.size() == 2 && rows[0].size() == 1);
        CHECK_NEAR(rows[1][0], 13, 0);
        CHECK(p.names().size() == 1 && p.names()[0] == "v1" && !p.named());
    }
    {   // tab-separated with a header, delivered in arbitrary chunks
        LineParser p;
        feed(p, "t(s)\tU(V)\tI(m");
        feed(p, "A)\n0.00\t1.5\t2\n0.0");
        CHECK(p.takeRows().size() == 1);
        feed(p, "2\t1.6\t3\n");
        auto rows = p.takeRows();
        CHECK(rows.size() == 1);
        CHECK_NEAR(rows[0][0], 0.02, 1e-12);
        CHECK(p.named() && p.names()[1] == "U" && p.units()[2] == "mA");
    }
    {   // comma-separated values (two temperature probes)
        LineParser p;
        feed(p, "21.5,22.0\n21.6,22.1\n");
        auto rows = p.takeRows();
        CHECK(rows.size() == 2 && rows[0].size() == 2);
        CHECK_NEAR(rows[1][1], 22.1, 1e-12);
    }
    {   // semicolons and decimal commas
        LineParser p;
        feed(p, "temps;tension\n0,5;3,25\n");
        auto rows = p.takeRows();
        CHECK(rows.size() == 1);
        CHECK_NEAR(rows[0][1], 3.25, 1e-12);
        CHECK(p.names()[0] == "temps");
    }
    {   // serial-plotter labels
        LineParser p;
        feed(p, "Temp:23.5,Hum:45\nTemp:23.6,Hum:44\n");
        auto rows = p.takeRows();
        CHECK(rows.size() == 2);
        CHECK(p.names()[0] == "Temp" && p.names()[1] == "Hum");
        CHECK_NEAR(rows[1][1], 44, 0);
        LineParser q;
        feed(q, "x:1 y:2\n");
        CHECK(q.takeRows().size() == 1 && q.names()[1] == "y");
    }
    {   // comment header, messages, truncated first line
        LineParser p;
        feed(p, "# LibrExAO 1\n# t(ms)\tA0(V)\n");
        CHECK(p.named() && p.names()[0] == "t" && p.units()[0] == "ms");
        auto msg = p.takeMessages();
        CHECK(msg.size() == 1 && msg[0] == "LibrExAO 1");
        feed(p, "7\n10\t1.25\nBonjour\n20\t1.30\n");
        CHECK(p.takeRows().size() == 2);
        CHECK(p.rejected() == 1);
        CHECK(p.takeMessages().size() == 1);
    }
    {   // duplicate and odd labels
        LineParser p;
        feed(p, "A0;A0;2e étage\n1;2;3\n");
        CHECK(p.names()[0] != p.names()[1]);
        CHECK(p.takeRows().size() == 1);
    }

    {   // the board restarts its series when told to go: earlier rows are dropped
        LineParser p;
        feed(p, "t(s)\tA0(V)\n0.0\t1\n0.5\t2\n");
        CHECK(p.takeRows().size() == 2);
        CHECK(!p.takeRestart());
        feed(p, "1.0\t3\nt(s)\tA0(V)\n0.0\t9\n");
        CHECK(p.takeRestart());
        CHECK(!p.takeRestart());
        auto rows = p.takeRows();
        CHECK(rows.size() == 1);
        CHECK_NEAR(rows[0][1], 9, 0);
    }

    {   // an ESP32 that restarts: the text of its ROM is not data
        LineParser p;
        feed(p, "ets Jul 29 2019 12:21:46\r\n\r\nrst:0x1 (POWERON_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)\r\n"
                "configsip: 0, SPIWP:0xee\r\nclk_drv:0x00,q_drv:0x00,d_drv:0x00,cs0_drv:0x00,hd_drv:0x00,wp_drv:0x00\r\n"
                "mode:DIO, clock div:2\r\nload:0x3fff0030,len:4980\r\nho 0 tail 12 room 4\r\n"
                "entry 0x400805b4\r\n");
        CHECK(!p.hasColumns());
        CHECK(p.takeRows().empty());
        feed(p, "# LibrExAO 1 esp32\nt(s)\tV34(V)\tV35(V)\n0.0000\t1.25\t0.5\n0.0200\t1.26\t0.5\n");
        CHECK(p.names().size() == 3 && p.names()[1] == "V34" && p.units()[1] == "V");
        CHECK(p.takeRows().size() == 2 && p.rejected() == 0);
    }
    {   // the ESP32-S3 and C3 speak otherwise
        LineParser p;
        feed(p, "ESP-ROM:esp32s3-20210327\nBuild:Mar 27 2021\nrst:0x1 (POWERON),boot:0x8 (SPI_FAST_FLASH_BOOT)\n"
                "SPIWP:0xee\nmode:DIO, clock div:1\nload:0x3fce2820,len:0x10cc\nentry 0x403c8b2c\n");
        CHECK(!p.hasColumns() && p.takeRows().empty());
    }
    {   // the announcement of the program clears what was misunderstood before
        LineParser p;
        feed(p, "bruit;parasite\n1;2\n");
        CHECK(p.takeRows().size() == 1);
        feed(p, "3;4\n# LibrExAO 1 arduino\n");
        CHECK(p.takeRestart() && !p.hasColumns() && p.takeRows().empty());
        feed(p, "t(s)\tA0(V)\tA1(V)\n0\t1\t2\n");
        CHECK(!p.takeRestart() && p.takeRows().size() == 1 && p.rejected() == 0);
    }
    {   // number of channels changed during the measurement ("C 3")
        LineParser p;
        feed(p, "t(s)\tA0(V)\n0.0\t1\n");
        feed(p, "Capteur absent, mesure impossible, vérifier\n");   // a message, not titles
        CHECK(p.names().size() == 2 && p.takeMessages().size() == 1);
        feed(p, "t(s)\tA0(V)\tA1(V)\tA2(V)\n0.0\t1\t2\t3\n");
        CHECK(p.takeRestart());
        CHECK(p.names().size() == 4 && p.takeRows().size() == 1 && p.rejected() == 0);
    }

    // a whole session on the built-in simulator
    {
        Acquisition acq;
        AcqConfig cfg;
        cfg.periodMs = 5;
        cfg.maxPoints = 40;
        acq.start(openSimulator(), cfg);
        for (int i = 0; i < 400 && acq.state() != Acquisition::State::Finished; ++i) {
            acq.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(acq.state() == Acquisition::State::Finished);
        CHECK(acq.rows() == 40);
        CHECK(acq.names().size() == 3 && acq.names()[0] == "t" && acq.names()[1] == "Uc");
        CHECK(acq.units()[0] == "s" && acq.units()[2] == "mA");
        CHECK_NEAR(acq.columns()[0][0], 0, 1e-9);            // time starts at zero
        CHECK(acq.columns()[0][39] > acq.columns()[0][0]);
        CHECK(acq.columns()[1][39] > acq.columns()[1][0]);   // the capacitor charges
    }
    {   // point by point, with a value typed by the user
        Acquisition acq;
        AcqConfig cfg;
        cfg.pointByPoint = true;
        cfg.periodMs = 5;
        acq.start(openSimulator(), cfg);
        for (int i = 0; i < 200 && acq.latest().empty(); ++i) {
            acq.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(!acq.latest().empty());
        CHECK(acq.rows() == 0);
        CHECK(acq.capturePoint({"d"}, {0.10}));
        acq.poll();
        CHECK(acq.capturePoint({"d"}, {0.20}));
        CHECK(acq.rows() == 2);
        // the value typed is the abscissa, and the device's time is left out
        CHECK((acq.names() == std::vector<std::string>{"d", "Uc", "i"}));
        CHECK((acq.units() == std::vector<std::string>{"", "V", "mA"}));
        CHECK_NEAR(acq.columns()[0][1], 0.20, 0);
        CHECK(acq.columns()[1][1] == acq.latest()[1] && acq.columns()[2][1] == acq.latest()[2]);
        acq.stop();
        CHECK(acq.error().empty() && acq.status() == "Terminé : 2 points");
        CHECK(acq.takeResults());
    }
    for (bool two : {false, true}) {   // point by point without a typed value
        struct Board : Transport {
            std::string out;
            explicit Board(std::string s) : out(std::move(s)) {}
            bool isOpen() const override { return true; }
            size_t read(char* b, size_t max) override {
                size_t n = std::min(max, out.size());
                std::copy_n(out.begin(), n, b);
                out.erase(0, n);
                return n;
            }
            bool write(const std::string&) override { return true; }
            void close() override {}
            std::string description() const override { return "board"; }
        };
        Acquisition acq;
        AcqConfig cfg;
        cfg.pointByPoint = true;
        acq.start(std::make_unique<Board>(two ? "t(s)\tP(hPa)\tT(K)\n1.5\t20\t30\n" : "t(s)\tP(hPa)\n1.5\t20\n"), cfg);
        acq.poll();
        CHECK(acq.capturePoint());
        // alone, a quantity keeps the time as its abscissa
        CHECK((acq.names() == (two ? std::vector<std::string>{"P", "T"} : std::vector<std::string>{"t", "P"})));
        CHECK((acq.units() == (two ? std::vector<std::string>{"hPa", "K"} : std::vector<std::string>{"s", "hPa"})));
        CHECK_NEAR(acq.columns()[0][0], two ? 20 : 1.5, 0);
        CHECK_NEAR(acq.columns()[1][0], two ? 30 : 20, 0);
    }
    {   // the lines of AcqConfig::setup leave before the period and the start
        struct Recorder : Transport {
            std::string& sent;
            std::string out = "# LibrExAO 1 godirect\n# voie 1 : Force (N)\n";
            bool open = true;
            explicit Recorder(std::string& s) : sent(s) {}
            bool isOpen() const override { return open; }
            size_t read(char* b, size_t max) override {
                size_t n = std::min(max, out.size());
                std::copy_n(out.begin(), n, b);
                out.erase(0, n);
                return n;
            }
            bool write(const std::string& d) override { sent += d; return true; }
            void close() override { open = false; }
            std::string description() const override { return "recorder"; }
        };
        std::string sent;
        Acquisition acq;
        AcqConfig cfg;
        cfg.periodMs = 20;
        cfg.setup = "V 1,3\n";
        acq.start(std::make_unique<Recorder>(sent), cfg);
        for (int i = 0; i < 300 && sent.empty(); ++i) {
            acq.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(sent == "V 1,3\nP 20\nG\n");
        acq.stop();
        CHECK(sent == "V 1,3\nP 20\nG\nS\n");
    }
    return report("lineparser");
}
