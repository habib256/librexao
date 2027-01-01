// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "FileIO.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#include <filesystem>
#endif

namespace exao {

namespace {
const double kNaN = Value::nan();

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find_first_of("\r\n", start);
        if (end == std::string::npos) end = text.size();
        lines.push_back(text.substr(start, end - start));
        if (end < text.size() && text[end] == '\r' && end + 1 < text.size() && text[end + 1] == '\n') ++end;
        start = end + 1;
    }
    if (!lines.empty() && lines.back().empty()) lines.pop_back();
    return lines;
}
bool validUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (n < 0 || i + n >= s.size() + (n == 0 ? 1 : 0)) return false;
        for (int k = 1; k <= n; ++k)
            if (((unsigned char)s[i + k] >> 6) != 2) return false;
        i += n + 1;
    }
    return true;
}
std::string num(double v) {
    if (std::isnan(v)) return "";
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.12g", v);
    return buf;
}
double toNumber(std::string f) {
    f = trim(f);
    if (f.empty()) return kNaN;
    std::replace(f.begin(), f.end(), ',', '.');
    char* end = nullptr;
    double v = std::strtod(f.c_str(), &end);
    if (end == f.c_str() || !trim(end).empty()) return kNaN;
    return v;
}
bool isNumberField(const std::string& f) { return !std::isnan(toNumber(f)); }
} // namespace

std::string cp1252ToUtf8(const std::string& s) {
    static const unsigned short hi[32] = {
        0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x8D, 0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};
    std::string r;
    for (unsigned char c : s) {
        unsigned cp = c < 0x80 ? c : (c < 0xA0 ? hi[c - 0x80] : c);
        if (cp < 0x80) r += (char)cp;
        else if (cp < 0x800) { r += (char)(0xC0 | (cp >> 6)); r += (char)(0x80 | (cp & 0x3F)); }
        else { r += (char)(0xE0 | (cp >> 12)); r += (char)(0x80 | ((cp >> 6) & 0x3F)); r += (char)(0x80 | (cp & 0x3F)); }
    }
    return r;
}

std::string utf8ToCp1252(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        unsigned cp = c;
        int n = 0;
        if (c >= 0xF0) { cp = c & 7; n = 3; }
        else if (c >= 0xE0) { cp = c & 15; n = 2; }
        else if (c >= 0xC0) { cp = c & 31; n = 1; }
        for (int k = 1; k <= n && i + k < s.size(); ++k) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        i += n + 1;
        if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF)) r += (char)cp;
        else if (cp == 0x3BC) r += (char)0xB5;      // Greek mu -> micro sign
        else if (cp == 0x2212) r += '-';
        else if (cp == 0x20AC) r += (char)0x80;
        else r += '?';
    }
    return r;
}

std::string readFile(const std::string& path) {
#if defined(_WIN32)
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
#else
    std::ifstream f(path, std::ios::binary);
#endif
    if (!f) throw IoError("Impossible d'ouvrir « " + path + " »");
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void writeFile(const std::string& path, const std::string& data) {
    // Written next to the target, then renamed: an interrupted save never
    // leaves a truncated file in place of the previous one.
    std::string tmp = path + ".tmp";
    {
#if defined(_WIN32)
        std::ofstream f(std::filesystem::u8path(tmp), std::ios::binary | std::ios::trunc);
#else
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
#endif
        if (!f) throw IoError("Impossible d'écrire « " + path + " »");
        f.write(data.data(), (std::streamsize)data.size());
        f.flush();
        if (!f) throw IoError("Erreur d'écriture dans « " + path + " »");
    }
#if defined(_WIN32)
    std::error_code ec;
    std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(path), ec);
    if (ec) throw IoError("Impossible d'écrire « " + path + " »");
#else
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        throw IoError("Impossible d'écrire « " + path + " »");
    }
#endif
}

// ------------------------------------------------------- sectioned files ---
namespace {
struct Section {
    char prefix;   // 'L' for the pound sign, '&' otherwise
    std::string name;
    std::vector<std::string> lines;
};

// "£6 NOM VAR" / "&17 VALEUR VAR": returns true and fills count and name.
bool sectionHeader(const std::string& line, char& prefix, size_t& count, std::string& name) {
    size_t p = 0;
    if (line.compare(0, 2, "£") == 0) { prefix = 'L'; p = 2; }
    else if (!line.empty() && line[0] == '&') { prefix = '&'; p = 1; }
    else return false;
    size_t d = p;
    while (d < line.size() && std::isdigit((unsigned char)line[d])) ++d;
    if (d == p || d >= line.size() || line[d] != ' ') return false;
    count = (size_t)std::strtoul(line.substr(p, d - p).c_str(), nullptr, 10);
    name = trim(line.substr(d + 1));
    return !name.empty();
}

void emit(std::string& out, char prefix, const std::string& name, const std::vector<std::string>& lines,
          const char* eol) {
    out += prefix == 'L' ? "£" : "&";
    out += std::to_string(lines.size()) + " " + name + eol;
    for (auto& l : lines) { out += l; out += eol; }
}

std::vector<std::string> memoLines(const std::string& memo) {
    std::vector<std::string> l = splitLines(memo);
    return l;
}
} // namespace

Document parseSectioned(const std::string& bytes) {
    std::string text = validUtf8(bytes) ? bytes : cp1252ToUtf8(bytes);
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    std::vector<std::string> lines = splitLines(text);
    if (lines.empty()) throw IoError("Fichier vide");
    std::string head = lines[0];
    bool native = head.compare(0, 8, "LIBREXAO") == 0;
    if (!native && head.find("REGRESSI") == std::string::npos)
        throw IoError("Ce fichier n'est ni un document LibrExAO ni un fichier Regressi (.rw3)");

    std::vector<Section> secs;
    for (size_t i = 1; i < lines.size();) {
        char prefix; size_t count; std::string name;
        if (!sectionHeader(lines[i], prefix, count, name)) { ++i; continue; }
        Section s{prefix, name, {}};
        ++i;
        for (size_t k = 0; k < count && i < lines.size(); ++k, ++i) s.lines.push_back(lines[i]);
        secs.push_back(std::move(s));
    }

    Document doc;
    doc.pages.clear();
    std::vector<std::string> names, genres, units, meanings, uncert, digits;
    std::vector<std::string> pnames, punits, pmeanings, puncert;
    std::vector<std::string> expNames;   // order of the VALEUR VAR columns
    auto get = [&](const std::vector<std::string>& v, size_t i) { return i < v.size() ? trim(v[i]) : std::string(); };
    bool headerDone = false;
    auto finishHeader = [&]() {
        if (headerDone) return;
        headerDone = true;
        for (size_t i = 0; i < names.size(); ++i) {
            std::string nm = trim(names[i]);
            if (nm.empty()) continue;
            // genre 0: measured column; anything else is rebuilt from the memo
            if (get(genres, i) != "0" && !get(genres, i).empty()) continue;
            Quantity q;
            q.name = isValidName(nm) ? nm : sanitizeName(nm);
            q.unit = get(units, i);
            q.meaning = get(meanings, i);
            q.uncertainty = get(uncert, i);
            int d = std::atoi(get(digits, i).c_str());
            if (d >= 1 && d <= 15) q.digits = d;
            doc.quantities.push_back(q);
            expNames.push_back(q.name);
        }
        for (size_t i = 0; i < pnames.size(); ++i) {
            std::string nm = trim(pnames[i]);
            if (nm.empty()) continue;
            Quantity q;
            q.name = isValidName(nm) ? nm : sanitizeName(nm);
            q.kind = Kind::Parameter;
            q.unit = get(punits, i);
            q.meaning = get(pmeanings, i);
            q.uncertainty = get(puncert, i);
            doc.quantities.push_back(q);
        }
    };
    auto page = [&]() -> Page& {
        finishHeader();
        if (doc.pages.empty()) doc.pages.push_back(Page("Page 1"));
        return doc.pages.back();
    };
    for (auto& s : secs) {
        const std::string& n = s.name;
        if (n == "NOM VAR") names = s.lines;
        else if (n == "GENRE VAR") genres = s.lines;
        else if (n == "UNITE VAR") units = s.lines;
        else if (n == "SIGNIF VAR" && s.lines.size() >= names.size()) meanings = s.lines;
        else if (n == "PRECISION VAR") digits = s.lines;
        else if (n == "INCERT VAR") uncert = s.lines;
        else if (n == "NOM PARAM") pnames = s.lines;
        else if (n == "UNITE PARAM") punits = s.lines;
        else if (n == "SIGNIF PARAM") pmeanings = s.lines;
        else if (n == "INCERT PARAM") puncert = s.lines;
        else if (n == "MEMO GRANDEURS") {
            doc.memo.clear();
            for (auto& l : s.lines) doc.memo += l + "\n";
        } else if (n == "MODELE") {
            doc.modelText = s.lines.empty() ? "" : trim(s.lines[0]);
        } else if (n == "COMMENTAIRE") {
            for (auto& l : s.lines) doc.comment += l + "\n";
        } else if (n == "DEGRES") {
            doc.degrees = !s.lines.empty() && trim(s.lines[0]) == "1";
        } else if (n == "PAGE COMMENT" || n == "PAGE NOM") {
            finishHeader();
            if (n == "PAGE NOM" || doc.pages.empty() || !doc.pages.back().columns.empty() ||
                !doc.pages.back().comment.empty()) {
                if (n == "PAGE COMMENT" && !doc.pages.empty() && doc.pages.back().columns.empty() &&
                    doc.pages.back().comment.empty()) {
                    // comment of the page just opened by PAGE NOM
                } else {
                    doc.pages.push_back(Page("Page " + std::to_string(doc.pages.size() + 1)));
                }
            }
            if (n == "PAGE NOM") { if (!s.lines.empty()) doc.pages.back().name = trim(s.lines[0]); }
            else for (auto& l : s.lines) if (!trim(l).empty()) doc.pages.back().comment += l + "\n";
        } else if (n == "VALEUR VAR") {
            Page& p = page();
            if (!p.columns.empty()) {   // a second block of values: a new page
                doc.pages.push_back(Page("Page " + std::to_string(doc.pages.size() + 1)));
            }
            Page& q = doc.pages.back();
            for (auto& nm : expNames) q.columns[nm] = Column();
            for (auto& l : s.lines) {
                std::vector<std::string> f = splitFields(l, native ? '\t' : ' ');
                for (size_t c = 0; c < expNames.size(); ++c)
                    q.columns[expNames[c]].push_back(c < f.size() ? toNumber(f[c]) : kNaN);
            }
        } else if (n == "VALEUR PARAM") {
            Page& p = page();
            size_t k = 0;
            for (auto& q : doc.quantities)
                if (q.kind == Kind::Parameter) { p.params[q.name] = k < s.lines.size() ? toNumber(s.lines[k]) : kNaN; ++k; }
        }
    }
    finishHeader();
    if (doc.pages.empty()) doc.pages.push_back(Page("Page 1"));
    for (auto& p : doc.pages)
        for (auto& nm : expNames) if (!p.columns.count(nm)) p.columns[nm] = Column();
    doc.recompute();
    doc.modified = false;
    return doc;
}

static std::string writeSectioned(const Document& doc, bool native) {
    const char* eol = native ? "\n" : "\r\n";
    std::string out = native ? "LIBREXAO 1" : "EVARISTE REGRESSI WINDOWS 1.0";
    out += eol;
    std::vector<std::string> names, genres, units, meanings, uncert, digits, fmt;
    std::vector<std::string> exp;
    for (auto& q : doc.quantities) {
        if (q.kind == Kind::Parameter) continue;
        names.push_back(q.name);
        genres.push_back(q.kind == Kind::Experimental ? "0" : "1");
        units.push_back(q.unit);
        meanings.push_back(q.meaning);
        uncert.push_back(q.kind == Kind::Experimental ? q.uncertainty : "");
        digits.push_back(std::to_string(q.digits));
        fmt.push_back("0");
        if (q.kind == Kind::Experimental) exp.push_back(q.name);
    }
    emit(out, 'L', "NOM VAR", names, eol);
    emit(out, 'L', "GENRE VAR", genres, eol);
    emit(out, 'L', "UNITE VAR", units, eol);
    emit(out, 'L', "FORMAT VAR", fmt, eol);
    emit(out, 'L', "PRECISION VAR", digits, eol);
    emit(out, 'L', "SIGNIF VAR", meanings, eol);
    if (native) {
        emit(out, 'L', "INCERT VAR", uncert, eol);
        std::vector<std::string> pn, pu, pm, pi;
        for (auto& q : doc.quantities)
            if (q.kind == Kind::Parameter) {
                pn.push_back(q.name); pu.push_back(q.unit); pm.push_back(q.meaning); pi.push_back(q.uncertainty);
            }
        if (!pn.empty()) {
            emit(out, 'L', "NOM PARAM", pn, eol);
            emit(out, 'L', "UNITE PARAM", pu, eol);
            emit(out, 'L', "SIGNIF PARAM", pm, eol);
            emit(out, 'L', "INCERT PARAM", pi, eol);
        }
        emit(out, 'L', "DEGRES", {doc.degrees ? "1" : "0"}, eol);
        if (!doc.modelText.empty()) emit(out, 'L', "MODELE", {doc.modelText}, eol);
        if (!doc.comment.empty()) emit(out, 'L', "COMMENTAIRE", splitLines(doc.comment), eol);
    } else {
        emit(out, 'L', "TRIGO", {"0"}, eol);
        emit(out, 'L', "uniteSI", {"0"}, eol);
    }
    emit(out, 'L', "MEMO GRANDEURS", memoLines(doc.memo), eol);
    if (!native) emit(out, 'L', "ACQUISITION", {"CLAVIER", ""}, eol);
    for (auto& p : doc.pages) {
        if (native) emit(out, 'L', "PAGE NOM", {p.name}, eol);
        std::vector<std::string> comment = splitLines(p.comment);
        if (comment.empty()) comment.push_back("");
        emit(out, 'L', "PAGE COMMENT", comment, eol);
        std::vector<std::string> rows;
        size_t n = p.rows();
        for (size_t r = 0; r < n; ++r) {
            std::string line;
            for (size_t c = 0; c < exp.size(); ++c) {
                auto it = p.columns.find(exp[c]);
                double v = it != p.columns.end() && r < it->second.size() ? it->second[r] : kNaN;
                if (native) { if (c) line += '\t'; line += num(v); }
                else { line += std::isnan(v) ? "0" : num(v); line += ' '; }
            }
            rows.push_back(line);
        }
        emit(out, '&', "VALEUR VAR", rows, eol);
        if (native) {
            std::vector<std::string> pv;
            for (auto& q : doc.quantities)
                if (q.kind == Kind::Parameter) {
                    auto it = p.params.find(q.name);
                    pv.push_back(num(it == p.params.end() ? kNaN : it->second));
                }
            if (!pv.empty()) emit(out, '&', "VALEUR PARAM", pv, eol);
        }
    }
    return native ? out : utf8ToCp1252(out);
}

std::string writeNative(const Document& doc) { return writeSectioned(doc, true); }
std::string writeRw3(const Document& doc) { return writeSectioned(doc, false); }

// ---------------------------------------------------------------- tables ---
char guessSeparator(const std::string& line) {
    if (line.find('\t') != std::string::npos) return '\t';
    if (line.find(';') != std::string::npos) return ';';
    size_t commas = std::count(line.begin(), line.end(), ',');
    if (commas) {
        // "1,5 2,3": commas are decimal marks when the fields are split by spaces
        std::vector<std::string> sp;
        std::istringstream ss(line);
        std::string f;
        bool allNum = true;
        while (ss >> f) { sp.push_back(f); if (!isNumberField(f)) allNum = false; }
        if (sp.size() > 1 && allNum) return ' ';
        return ',';
    }
    return ' ';
}

std::vector<std::string> splitFields(const std::string& line, char sep) {
    if (!sep) sep = guessSeparator(line);
    std::vector<std::string> f;
    if (sep == ' ') {
        std::istringstream ss(line);
        std::string t;
        while (ss >> t) f.push_back(t);
        return f;
    }
    std::string cur;
    bool quoted = false;
    for (char c : line) {
        if (c == '"') quoted = !quoted;
        else if (c == sep && !quoted) { f.push_back(trim(cur)); cur.clear(); }
        else cur += c;
    }
    f.push_back(trim(cur));
    return f;
}

void splitNameUnit(const std::string& labelIn, std::string& name, std::string& unit) {
    std::string label = trim(labelIn);
    unit.clear();
    size_t p = label.find_first_of("([");
    if (p != std::string::npos) {
        size_t q = label.find_first_of(")]", p);
        unit = trim(label.substr(p + 1, (q == std::string::npos ? label.size() : q) - p - 1));
        label = trim(label.substr(0, p));
    } else if ((p = label.find('/')) != std::string::npos || (p = label.find('_')) != std::string::npos) {
        unit = trim(label.substr(p + 1));
        label = trim(label.substr(0, p));
    }
    name = isValidName(label) ? label : sanitizeName(label);
}

Table parseTable(const std::string& bytes) {
    std::string text = validUtf8(bytes) ? bytes : cp1252ToUtf8(bytes);
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    std::vector<std::string> lines = splitLines(text);
    // The data block: the longest run of lines made of numbers only.
    size_t first = lines.size();
    char sep = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (trim(lines[i]).empty()) continue;
        char s = guessSeparator(lines[i]);
        std::vector<std::string> f = splitFields(lines[i], s);
        bool numeric = !f.empty();
        int filled = 0;
        for (auto& x : f) {
            if (x.empty()) continue;
            if (!isNumberField(x)) numeric = false;
            ++filled;
        }
        if (numeric && filled > 0) { first = i; sep = s; break; }
    }
    if (first == lines.size()) throw IoError("Aucune donnée numérique trouvée dans le fichier");
    Table t;
    size_t ncol = splitFields(lines[first], sep).size();
    // Header lines just above the data: names, then optionally units and meanings.
    std::vector<std::vector<std::string>> head;
    for (size_t i = first; i-- > 0 && head.size() < 3;) {
        if (trim(lines[i]).empty()) break;
        char hs = lines[i].find(sep) != std::string::npos ? sep : guessSeparator(lines[i]);
        std::vector<std::string> f = splitFields(lines[i], hs);
        if (f.size() != ncol && !(ncol == 1 && f.size() >= 1)) break;
        head.insert(head.begin(), f);
    }
    for (size_t i = 0; i + head.size() < first; ++i)
        if (!trim(lines[i]).empty()) t.comment += trim(lines[i]) + "\n";
    t.names.resize(ncol); t.units.resize(ncol); t.meanings.resize(ncol);
    for (size_t c = 0; c < ncol; ++c) {
        std::string label = !head.empty() && c < head[0].size() ? head[0][c] : "";
        if (label.empty()) { t.names[c] = "c" + std::to_string(c + 1); }
        else splitNameUnit(label, t.names[c], t.units[c]);
        if (head.size() > 1 && c < head[1].size() && t.units[c].empty()) t.units[c] = head[1][c];
        if (head.size() > 2 && c < head[2].size()) t.meanings[c] = head[2][c];
        // names must be distinct
        for (size_t k = 0; k < c; ++k)
            if (t.names[k] == t.names[c]) { t.names[c] += std::to_string(c + 1); k = (size_t)-1; }
    }
    t.columns.assign(ncol, Column());
    for (size_t i = first; i < lines.size(); ++i) {
        if (trim(lines[i]).empty()) break;       // a blank line ends the table
        std::vector<std::string> f = splitFields(lines[i], sep);
        bool any = false;
        for (auto& x : f) if (isNumberField(x)) any = true;
        if (!any) break;
        for (size_t c = 0; c < ncol; ++c) t.columns[c].push_back(c < f.size() ? toNumber(f[c]) : kNaN);
    }
    return t;
}

void importTable(Document& doc, const Table& t, const std::string& pageName) {
    bool empty = doc.pages.size() == 1 && doc.pages[0].rows() == 0;
    std::vector<std::string> names = t.names;
    for (auto& n : names) {
        const Quantity* q = doc.find(n);
        if (q && q->kind != Kind::Experimental) n += "x";
    }
    Page& p = empty ? doc.pages[0] : doc.addPage(pageName);
    if (empty && !pageName.empty()) p.name = pageName;
    if (!t.comment.empty()) p.comment = t.comment;
    doc.setColumns(p, names, t.columns, t.units);
    for (size_t c = 0; c < names.size(); ++c) {
        Quantity* q = doc.find(names[c]);
        if (q && q->meaning.empty() && c < t.meanings.size()) q->meaning = t.meanings[c];
    }
}

std::string writeTable(const Document& doc, const Page& page, char sep, bool decimalComma) {
    std::vector<std::string> names = doc.columnNames(page);
    std::string out, unitsLine;
    for (size_t c = 0; c < names.size(); ++c) {
        const Quantity* q = doc.find(names[c]);
        if (c) { out += sep; unitsLine += sep; }
        out += names[c];
        unitsLine += q ? q->unit : "";
    }
    out += "\n" + unitsLine + "\n";
    std::vector<Column> cols;
    for (auto& n : names) cols.push_back(page.column(n));
    for (size_t r = 0; r < page.rows(); ++r) {
        for (size_t c = 0; c < cols.size(); ++c) {
            if (c) out += sep;
            std::string v = num(r < cols[c].size() ? cols[c][r] : kNaN);
            if (decimalComma) std::replace(v.begin(), v.end(), '.', ',');
            out += v;
        }
        out += "\n";
    }
    return out;
}

static std::string extension(const std::string& path) {
    size_t dot = path.find_last_of('.');
    size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return "";
    return lower(path.substr(dot + 1));
}
static std::string baseName(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string n = slash == std::string::npos ? path : path.substr(slash + 1);
    size_t dot = n.find_last_of('.');
    return dot == std::string::npos ? n : n.substr(0, dot);
}
static bool looksSectioned(const std::string& bytes) {
    return bytes.compare(0, 8, "LIBREXAO") == 0 || bytes.substr(0, 40).find("REGRESSI") != std::string::npos;
}

Document loadDocument(const std::string& path) {
    std::string bytes = readFile(path);
    if (looksSectioned(bytes)) return parseSectioned(bytes);
    Document doc;
    importTable(doc, parseTable(bytes), baseName(path));
    doc.modified = false;
    return doc;
}

void importInto(Document& doc, const std::string& path) {
    std::string bytes = readFile(path);
    if (looksSectioned(bytes)) {
        Document other = parseSectioned(bytes);
        for (auto& p : other.pages) {
            Table t;
            for (auto& q : other.quantities)
                if (q.kind == Kind::Experimental) {
                    t.names.push_back(q.name); t.units.push_back(q.unit); t.meanings.push_back(q.meaning);
                    t.columns.push_back(p.columns.count(q.name) ? p.columns.at(q.name) : Column());
                }
            importTable(doc, t, p.name);
        }
        return;
    }
    importTable(doc, parseTable(bytes), baseName(path));
}

void saveDocument(Document& doc, const std::string& path) {
    std::string ext = extension(path);
    if (ext == "rw3") writeFile(path, writeRw3(doc));
    else if (ext == "csv") writeFile(path, writeTable(doc, doc.pages.front(), ';', true));
    else if (ext == "txt" || ext == "tsv") writeFile(path, writeTable(doc, doc.pages.front(), '\t', false));
    else writeFile(path, writeNative(doc));
    if (ext != "csv" && ext != "txt" && ext != "tsv") doc.modified = false;
}

} // namespace exao
