// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Turns the text a microcontroller prints into rows of numbers.
//
// Accepted, with no configuration on the board's side:
//   12.5                      one value per line (Serial.println(x))
//   0.02<TAB>3.41<TAB>1.2     tab, semicolon, comma or space separated values
//   Temp:23.5,Hum:45          "label:value" pairs (Arduino serial plotter)
//   t(s);U(V);I(mA)           a header line naming the columns, before the data
//   # t(s)<TAB>U(V)           the same, as a comment line
//   # LibrExAO 1 arduino      the measuring program starts: columns forgotten
// Any other line is kept as a message for the user.
#pragma once

#include <string>
#include <vector>

namespace exao {

class LineParser {
public:
    void reset();
    void feed(const char* data, size_t size);

    // Column names and units, known after the first header or data line.
    const std::vector<std::string>& names() const { return names_; }
    const std::vector<std::string>& units() const { return units_; }
    bool hasColumns() const { return !names_.empty(); }
    // True once a header (or labelled values) named the columns.
    bool named() const { return named_; }

    // Rows received since the last call.
    std::vector<std::vector<double>> takeRows();
    // Lines that were not data, since the last call.
    std::vector<std::string> takeMessages();
    size_t rejected() const { return rejected_; }   // malformed data lines
    // True (once) when a header, or the announcement of the LibrExAO program,
    // arrived after data: the device restarted its series, and the rows
    // received before that line were dropped.
    bool takeRestart();

private:
    std::string pending_;
    std::vector<std::string> names_, units_;
    std::vector<std::vector<double>> rows_;
    std::vector<std::string> messages_;
    bool named_ = false;
    bool restart_ = false;
    size_t rowsSeen_ = 0;
    size_t rejected_ = 0;

    void line(const std::string& text);
    bool header(const std::string& text);
};

} // namespace exao
