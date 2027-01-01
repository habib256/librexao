// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "LineParser.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "Expr.h"
#include "FileIO.h"

namespace exao {

namespace {
std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
bool number(std::string f, double& v) {
    f = trim(f);
    // hexadecimal is never a measurement: it is found in the start-up messages
    // of the ESP32 ("load:0x3fff0030,len:4980")
    if (f.empty() || f.find_first_of("xX") != std::string::npos) return false;
    std::replace(f.begin(), f.end(), ',', '.');
    char* end = nullptr;
    v = std::strtod(f.c_str(), &end);
    if (end == f.c_str() || !trim(end).empty()) return false;
    return true;
}
// "0x403c8b2c"
bool hexadecimal(const std::string& f) {
    return f.size() > 2 && f[0] == '0' && (f[1] == 'x' || f[1] == 'X') &&
           f.find_first_not_of("0123456789abcdefABCDEF", 2) == std::string::npos;
}
bool isTimeName(std::string n) {
    for (char& c : n) c = (char)std::tolower((unsigned char)c);
    for (auto* t : {"t", "time", "temps", "ms", "millis", "us", "micros"})
        if (n == t) return true;
    return false;
}
void makeUnique(std::vector<std::string>& names) {
    for (size_t c = 0; c < names.size(); ++c)
        for (size_t k = 0; k < c; ++k)
            if (names[k] == names[c]) { names[c] += std::to_string(c + 1); k = (size_t)-1; }
}
} // namespace

void LineParser::reset() {
    pending_.clear();
    names_.clear();
    units_.clear();
    rows_.clear();
    messages_.clear();
    named_ = false;
    restart_ = false;
    rowsSeen_ = 0;
    rejected_ = 0;
}

void LineParser::feed(const char* data, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        char c = data[i];
        if (c == '\n' || c == '\r') {
            if (!pending_.empty()) line(pending_);
            pending_.clear();
        } else if (pending_.size() < 4096) {
            pending_ += c;
        }
    }
}

std::vector<std::vector<double>> LineParser::takeRows() {
    std::vector<std::vector<double>> r;
    r.swap(rows_);
    return r;
}

bool LineParser::takeRestart() {
    bool r = restart_;
    restart_ = false;
    return r;
}

std::vector<std::string> LineParser::takeMessages() {
    std::vector<std::string> r;
    r.swap(messages_);
    return r;
}

bool LineParser::header(const std::string& text) {
    std::vector<std::string> f = splitFields(text);
    if (f.empty()) return false;
    std::vector<std::string> names, units;
    for (auto& label : f) {
        double v;
        // a header holds no number, and no "label:value" either
        if (label.empty() || number(label, v) || hexadecimal(label) || label.find(':') != std::string::npos)
            return false;
        std::string n, u;
        splitNameUnit(label, n, u);
        names.push_back(n);
        units.push_back(u);
    }
    // Once the columns are known, a line with another number of labels is a
    // header only if it cannot be a message: a time first, or units everywhere
    // (the board was told to measure more channels). Among single values, a
    // lone word is a message.
    if (!names_.empty() && (named_ || rowsSeen_ > 0) && names.size() != names_.size()) {
        bool titles = names.size() > 1 &&
                      (isTimeName(names[0]) ||
                       std::none_of(units.begin(), units.end(), [](const std::string& u) { return u.empty(); }));
        if (!titles) return false;
    }
    if (rowsSeen_ > 0 && names.size() == 1) return false;
    makeUnique(names);
    if (rowsSeen_ > 0) {   // a new series begins
        rows_.clear();
        rowsSeen_ = 0;
        restart_ = true;
    }
    names_ = names;
    units_ = units;
    named_ = true;
    return true;
}

void LineParser::line(const std::string& raw) {
    std::string text = trim(raw);
    if (text.empty()) return;
    if (text[0] == '#') {
        std::string rest = trim(text.substr(1));
        if (rest.compare(0, 8, "LibrExAO") == 0) {
            // The measuring program has just started: whatever was understood
            // before came from the board's loader, or from a previous series.
            if (rowsSeen_ > 0) restart_ = true;
            names_.clear();
            units_.clear();
            rows_.clear();
            named_ = false;
            rowsSeen_ = 0;
            messages_.push_back(rest);
            return;
        }
        // "# t(s) U(V)" names the columns; other comments are messages
        if (rest.find_first_of("\t;,") != std::string::npos || names_.empty()) {
            if (!rest.empty() && rest.find(' ') == std::string::npos && header(rest)) return;
            if (rest.find_first_of("\t;,") != std::string::npos && header(rest)) return;
        }
        messages_.push_back(rest);
        return;
    }
    // "label:value" pairs
    if (text.find(':') != std::string::npos) {
        std::string t = text;
        std::replace(t.begin(), t.end(), '\t', ',');
        std::replace(t.begin(), t.end(), ';', ',');
        std::vector<std::string> f = splitFields(t, t.find(',') != std::string::npos ? ',' : ' ');
        std::vector<std::string> names, units;
        std::vector<double> row;
        bool ok = !f.empty();
        for (auto& x : f) {
            size_t c = x.find(':');
            double v;
            if (c == std::string::npos || !number(x.substr(c + 1), v)) { ok = false; break; }
            std::string n, u;
            splitNameUnit(x.substr(0, c), n, u);
            names.push_back(n);
            units.push_back(u);
            row.push_back(v);
        }
        if (ok) {
            if (names_.empty() || (!named_ && names_.size() == names.size())) {
                makeUnique(names);
                names_ = names;
                units_ = units;
                named_ = true;
            }
            if (row.size() == names_.size()) { rows_.push_back(row); ++rowsSeen_; }
            else ++rejected_;
            return;
        }
    }
    std::vector<std::string> f = splitFields(text);
    std::vector<double> row;
    bool numeric = !f.empty();
    for (auto& x : f) {
        double v;
        if (x.empty()) { row.push_back(Value::nan()); continue; }
        if (!number(x, v)) { numeric = false; break; }
        row.push_back(v);
    }
    if (numeric) {
        if (names_.empty()) {
            for (size_t c = 0; c < row.size(); ++c) names_.push_back("v" + std::to_string(c + 1));
            units_.assign(row.size(), "");
        }
        if (row.size() == names_.size()) { rows_.push_back(row); ++rowsSeen_; }
        else ++rejected_;                 // truncated line (start of a transmission)
        return;
    }
    if (header(text)) return;
    messages_.push_back(text);
}

} // namespace exao
