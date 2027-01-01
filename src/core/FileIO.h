// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// File formats.
//
//  .exao  native format: UTF-8 text made of counted sections, human-readable.
//  .rw3   Regressi files. The format is not published; the reader and writer
//         follow the structure observed in real files (counted sections
//         "£n NAME" / "&n NAME", Windows-1252 text). Quantities, units, the
//         expression memo, pages and values are exchanged; graph settings,
//         drawings and models are not.
//  .txt / .csv  tables with a header line: tab, semicolon, comma or spaces,
//         decimal point or comma, optional line of units (also the tabulated
//         layout documented by Regressi and exports of other ExAO software).
#pragma once

#include <string>
#include <vector>

#include "Document.h"

namespace exao {

struct IoError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Whole-file helpers (UTF-8 paths; binary-safe).
std::string readFile(const std::string& path);                 // throws IoError
void writeFile(const std::string& path, const std::string& data);  // throws IoError

// Sectioned formats.
Document parseSectioned(const std::string& bytes);             // .exao or .rw3
std::string writeNative(const Document& doc);                  // .exao, UTF-8
std::string writeRw3(const Document& doc);                     // Windows-1252

// Tables.
struct Table {
    std::vector<std::string> names, units, meanings;
    std::vector<Column> columns;
    std::string comment;
};
Table parseTable(const std::string& text);                     // throws IoError
// Adds the table as a new page (or fills the first page when it is empty).
void importTable(Document& doc, const Table& table, const std::string& pageName);
// Tab-separated export of one page (names, units, values).
std::string writeTable(const Document& doc, const Page& page, char sep = '\t',
                       bool decimalComma = false);

// Chooses the reader from the extension and the content. `doc` is replaced
// for .exao/.rw3; a table is imported as a new page when `append` is true.
Document loadDocument(const std::string& path);
void importInto(Document& doc, const std::string& path);
void saveDocument(Document& doc, const std::string& path);     // by extension

// Splits one text line into fields; `sep` 0 means "guess" (tab ; , spaces).
std::vector<std::string> splitFields(const std::string& line, char sep = 0);
char guessSeparator(const std::string& line);
// "t (s)", "t/s", "t [s]", "t_s" -> name "t", unit "s".
void splitNameUnit(const std::string& label, std::string& name, std::string& unit);

std::string cp1252ToUtf8(const std::string& s);
std::string utf8ToCp1252(const std::string& s);

} // namespace exao
