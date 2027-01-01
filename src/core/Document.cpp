// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Document.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>

namespace exao {

namespace {
const double kNaN = Value::nan();

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

struct Statement {
    enum Type { Plain, Init, Recur } type = Plain;
    int line = 0;
    std::string name, unit;
    Expr expr;
};

// Parses one memo line. Returns false for comments and blank lines.
bool parseStatement(const std::string& raw, int lineNo, Statement& st) {
    std::string line = trim(raw);
    if (line.empty() || line[0] == '\'' || line.compare(0, 3, "‘") == 0) return false;
    size_t eq = line.find('=');
    if (eq == std::string::npos) throw ExprError("écrire « nom = expression »");
    std::string lhs = trim(line.substr(0, eq));
    if (!lhs.empty() && lhs.back() == ':') lhs = trim(lhs.substr(0, lhs.size() - 1));
    std::string rhs = line.substr(eq + 1);
    size_t us = rhs.find('_');
    if (us != std::string::npos) {
        st.unit = trim(rhs.substr(us + 1));
        rhs = rhs.substr(0, us);
    }
    st.type = Statement::Plain;
    size_t br = lhs.find('[');
    if (br != std::string::npos) {
        std::string idx = trim(lhs.substr(br + 1));
        if (idx == "0]") st.type = Statement::Init;
        else if (idx == "i]") st.type = Statement::Recur;
        else throw ExprError("à gauche du signe =, seuls [0] et [i] sont permis");
        lhs = trim(lhs.substr(0, br));
    }
    if (!isValidName(lhs) || lhs.find('\'') != std::string::npos)
        throw ExprError("nom de grandeur invalide : « " + lhs + " » (lettres et chiffres uniquement)");
    st.name = lhs;
    st.line = lineNo;
    st.expr = Expr(rhs);
    return true;
}
} // namespace

std::string Quantity::label() const {
    const std::string& n = meaning.empty() ? name : meaning;
    return unit.empty() ? n : n + " (" + unit + ")";
}

// ------------------------------------------------------------------ Page ---
size_t Page::rows() const {
    size_t n = 0;
    for (auto& c : columns) n = std::max(n, c.second.size());
    return n;
}

bool Page::has(const std::string& name) const {
    return columns.count(name) || params.count(name) || calc.count(name);
}

Value Page::value(const std::string& name) const {
    auto c = columns.find(name);
    if (c != columns.end()) return Value(c->second);
    auto k = calc.find(name);
    if (k != calc.end()) return k->second;
    auto p = params.find(name);
    if (p != params.end()) return Value(p->second);
    throw ExprError("Grandeur inconnue : " + name);
}

Column Page::column(const std::string& name) const {
    if (!has(name)) return {};
    return value(name).column(rows());
}

Column Page::uncertainty(const std::string& name) const {
    auto it = u.find(name);
    if (it == u.end()) return {};
    return it->second.column(rows());
}

// -------------------------------------------------------------- Document ---
Document::Document() { pages.push_back(Page("Page 1")); }

Quantity* Document::find(const std::string& name) {
    for (auto& q : quantities) if (q.name == name) return &q;
    return nullptr;
}
const Quantity* Document::find(const std::string& name) const {
    for (auto& q : quantities) if (q.name == name) return &q;
    return nullptr;
}

std::vector<std::string> Document::names(Kind k) const {
    std::vector<std::string> r;
    for (auto& q : quantities) if (q.kind == k) r.push_back(q.name);
    return r;
}

std::vector<std::string> Document::allNames() const {
    std::vector<std::string> r;
    for (auto& q : quantities) r.push_back(q.name);
    return r;
}

std::vector<std::string> Document::columnNames(const Page& page) const {
    std::vector<std::string> r;
    for (auto& q : quantities) {
        if (q.kind == Kind::Experimental) r.push_back(q.name);
        else if (q.kind == Kind::Calculated) {
            auto it = page.calc.find(q.name);
            if (it != page.calc.end() && !it->second.scalar) r.push_back(q.name);
        }
    }
    return r;
}

void Document::addQuantity(const Quantity& q) {
    if (!isValidName(q.name) || q.name.find('\'') != std::string::npos)
        throw ExprError("Nom invalide : « " + q.name + " ». Utiliser des lettres et des "
                        "chiffres, en commençant par une lettre.");
    if (find(q.name)) throw ExprError("La grandeur « " + q.name + " » existe déjà");
    if (q.kind == Kind::Calculated)
        throw ExprError("Une grandeur calculée se définit dans les expressions");
    // experimental quantities stay grouped before the others
    auto pos = quantities.end();
    if (q.kind == Kind::Experimental)
        pos = std::find_if(quantities.begin(), quantities.end(),
                           [](const Quantity& x) { return x.kind != Kind::Experimental; });
    quantities.insert(pos, q);
    for (auto& p : pages) {
        if (q.kind == Kind::Experimental) p.columns[q.name] = Column(p.rows(), kNaN);
        else p.params[q.name] = kNaN;
    }
    modified = true;
    recompute();
}

void Document::removeQuantity(const std::string& name) {
    quantities.erase(std::remove_if(quantities.begin(), quantities.end(),
                                    [&](const Quantity& q) {
                                        return q.name == name && q.kind != Kind::Calculated;
                                    }),
                     quantities.end());
    for (auto& p : pages) { p.columns.erase(name); p.params.erase(name); }
    modified = true;
    recompute();
}

void Document::renameQuantity(const std::string& from, const std::string& to) {
    if (from == to) return;
    Quantity* q = find(from);
    if (!q || q->kind == Kind::Calculated) return;
    if (!isValidName(to) || to.find('\'') != std::string::npos || find(to))
        throw ExprError("Nom invalide ou déjà utilisé : « " + to + " »");
    q->name = to;
    for (auto& p : pages) {
        auto c = p.columns.find(from);
        if (c != p.columns.end()) { p.columns[to] = std::move(c->second); p.columns.erase(from); }
        auto k = p.params.find(from);
        if (k != p.params.end()) { p.params[to] = k->second; p.params.erase(from); }
    }
    modified = true;
    recompute();
}

Page& Document::addPage(const std::string& name) {
    Page p;
    p.name = name.empty() ? "Page " + std::to_string(pages.size() + 1) : name;
    for (auto& q : quantities) {
        if (q.kind == Kind::Experimental) p.columns[q.name] = {};
        else if (q.kind == Kind::Parameter) p.params[q.name] = kNaN;
    }
    pages.push_back(std::move(p));
    modified = true;
    return pages.back();
}

void Document::removePage(size_t index) {
    if (pages.size() > 1 && index < pages.size()) {
        pages.erase(pages.begin() + (long)index);
        modified = true;
    }
}

void Document::resize(Page& page, size_t rows) {
    for (auto& c : page.columns) c.second.resize(rows, kNaN);
}

void Document::setCell(Page& page, const std::string& name, size_t row, double v) {
    auto it = page.columns.find(name);
    if (it == page.columns.end()) return;
    if (row >= page.rows()) resize(page, row + 1);
    else if (it->second.size() < page.rows()) it->second.resize(page.rows(), kNaN);
    it->second[row] = v;
    modified = true;
}

void Document::deleteRows(Page& page, const std::vector<size_t>& rows) {
    size_t n = page.rows();
    std::vector<bool> keep(n, true);
    for (size_t r : rows) if (r < n) keep[r] = false;
    for (auto& c : page.columns) {
        c.second.resize(n, kNaN);
        Column out;
        for (size_t i = 0; i < n; ++i) if (keep[i]) out.push_back(c.second[i]);
        c.second = std::move(out);
    }
    modified = true;
    recompute();
}

void Document::sortBy(Page& page, const std::string& name) {
    Column key = page.column(name);
    if (key.empty()) return;
    std::vector<size_t> order(key.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (std::isnan(key[a])) return false;       // empty cells last
        if (std::isnan(key[b])) return true;
        return key[a] < key[b];
    });
    for (auto& c : page.columns) {
        c.second.resize(key.size(), kNaN);
        Column out(key.size());
        for (size_t i = 0; i < order.size(); ++i) out[i] = c.second[order[i]];
        c.second = std::move(out);
    }
    modified = true;
    recompute();
}

void Document::setColumns(Page& page, const std::vector<std::string>& names,
                          const std::vector<Column>& data,
                          const std::vector<std::string>& units) {
    size_t n = 0;
    for (auto& c : data) n = std::max(n, c.size());
    for (size_t k = 0; k < names.size(); ++k) {
        Quantity* q = find(names[k]);
        std::string unit = k < units.size() ? units[k] : "";
        if (!q) {
            Quantity nq;
            nq.name = names[k];
            nq.unit = unit;
            auto pos = std::find_if(quantities.begin(), quantities.end(),
                                    [](const Quantity& x) { return x.kind != Kind::Experimental; });
            quantities.insert(pos, nq);
            for (auto& p : pages)
                if (&p != &page) p.columns[names[k]] = Column(p.rows(), kNaN);
        } else if (q->kind != Kind::Experimental) {
            throw ExprError("« " + names[k] + " » existe déjà et n'est pas une grandeur expérimentale");
        } else if (q->unit.empty()) {
            q->unit = unit;
        }
    }
    for (auto& q : quantities) {
        if (q.kind != Kind::Experimental) continue;
        Column c(n, kNaN);
        for (size_t k = 0; k < names.size(); ++k)
            if (names[k] == q.name && k < data.size()) { c = data[k]; c.resize(n, kNaN); }
        page.columns[q.name] = std::move(c);
    }
    modified = true;
    recompute();
}

Context Document::context(const Page& page) const {
    Context ctx;
    ctx.degrees = degrees;
    size_t n = page.rows();
    for (auto& c : page.columns) { Column v = c.second; v.resize(n, kNaN); ctx.vars[c.first] = Value(std::move(v)); }
    for (auto& p : page.params) ctx.vars[p.first] = Value(p.second);
    for (auto& k : page.calc) ctx.vars[k.first] = k.second;
    return ctx;
}

// Standard uncertainty of expr by propagation of variances (independent
// inputs), with partial derivatives taken numerically.
static bool propagate(const Expr& expr, const Context& ctx,
                      const std::map<std::string, Value>& u, Value& out) {
    if (expr.usesColumnFunction()) return false;
    bool any = false;
    Value variance(0.0);
    for (auto& name : expr.names()) {
        auto iu = u.find(name);
        auto iv = ctx.vars.find(name);
        if (iu == u.end() || iv == ctx.vars.end()) continue;
        Context hi = ctx, lo = ctx;
        Value& xh = hi.vars[name];
        Value& xl = lo.vars[name];
        size_t n = iv->second.size();
        std::vector<double> h(n);
        for (size_t i = 0; i < n; ++i) {
            double x = iv->second.at(i);
            h[i] = x != 0 ? std::fabs(x) * 1e-6 : 1e-9;
            if (xh.scalar) { xh.s = x + h[i]; xl.s = x - h[i]; }
            else { xh.v[i] = x + h[i]; xl.v[i] = x - h[i]; }
        }
        Value fh = expr.eval(hi), fl = expr.eval(lo);
        size_t m = std::max({fh.size(), iu->second.size(), variance.size()});
        bool scalar = fh.scalar && iu->second.scalar && variance.scalar;
        std::vector<double> acc(m);
        for (size_t i = 0; i < m; ++i) {
            double d = (fh.at(i) - fl.at(i)) / (2 * h[std::min(i, n - 1)]);
            double t = d * iu->second.at(i);
            acc[i] = variance.at(i) + t * t;
        }
        variance = scalar ? Value(acc[0]) : Value(std::move(acc));
        any = true;
    }
    if (!any) return false;
    if (variance.scalar) out = Value(std::sqrt(variance.s));
    else {
        for (double& x : variance.v) x = std::sqrt(x);
        out = variance;
    }
    return true;
}

void Document::recompute() {
    memoErrors.clear();
    // Calculated quantities are rebuilt from the memo; display settings kept.
    std::map<std::string, Quantity> old;
    for (auto& q : quantities) if (q.kind == Kind::Calculated) old[q.name] = q;
    quantities.erase(std::remove_if(quantities.begin(), quantities.end(),
                                    [](const Quantity& q) { return q.kind == Kind::Calculated; }),
                     quantities.end());
    size_t lineNo = 0, start = 0;
    std::vector<std::string> seen;
    while (start <= memo.size()) {
        size_t end = memo.find('\n', start);
        if (end == std::string::npos) end = memo.size();
        ++lineNo;
        Statement st;
        try {
            if (parseStatement(memo.substr(start, end - start), (int)lineNo, st)) {
                const Quantity* ex = find(st.name);
                if (ex && ex->kind != Kind::Calculated) {
                    memoErrors.push_back("Ligne " + std::to_string(lineNo) + " : « " + st.name +
                                         " » est déjà une grandeur expérimentale");
                } else if (std::find(seen.begin(), seen.end(), st.name) == seen.end()) {
                    Quantity q = old.count(st.name) ? old[st.name] : Quantity{};
                    q.name = st.name;
                    q.kind = Kind::Calculated;
                    q.unit = st.unit;
                    quantities.push_back(q);
                    seen.push_back(st.name);
                } else if (!st.unit.empty()) {
                    find(st.name)->unit = st.unit;
                }
            }
        } catch (const ExprError& e) {
            memoErrors.push_back("Ligne " + std::to_string(lineNo) + " : " + e.what());
        }
        start = end + 1;
    }
    bool first = true;
    for (auto& p : pages) { recomputePage(p, first); first = false; }
}

void Document::recomputePage(Page& page, bool firstPage) {
    page.calc.clear();
    page.u.clear();
    page.errors.clear();
    size_t n = page.rows();
    for (auto& q : quantities) {
        if (q.kind == Kind::Experimental && !page.columns.count(q.name)) page.columns[q.name] = Column(n, kNaN);
        if (q.kind == Kind::Parameter && !page.params.count(q.name)) page.params[q.name] = kNaN;
    }
    Context ctx = context(page);
    Column rowIndex(n);
    std::iota(rowIndex.begin(), rowIndex.end(), 0.0);
    if (!ctx.vars.count("iLigne")) ctx.vars["iLigne"] = Value(rowIndex);
    if (!ctx.vars.count("Npoints")) ctx.vars["Npoints"] = Value((double)n);

    // uncertainties entered for experimental quantities and parameters
    for (auto& q : quantities) {
        if (q.kind == Kind::Calculated || q.uncertainty.find_first_not_of(" \t") == std::string::npos) continue;
        try {
            Value v = Expr(q.uncertainty).eval(ctx);
            if (v.scalar) v.s = std::fabs(v.s);
            else for (double& x : v.v) x = std::fabs(x);
            page.u[q.name] = v;
        } catch (const ExprError& e) {
            page.errors["u(" + q.name + ")"] = e.what();
        }
    }

    // memo statements, in order
    std::vector<Statement> sts;
    size_t lineNo = 0, start = 0;
    while (start <= memo.size()) {
        size_t end = memo.find('\n', start);
        if (end == std::string::npos) end = memo.size();
        ++lineNo;
        Statement st;
        try {
            if (parseStatement(memo.substr(start, end - start), (int)lineNo, st)) {
                const Quantity* q = find(st.name);
                if (q && q->kind == Kind::Calculated) sts.push_back(st);
            }
        } catch (const ExprError&) { /* reported by recompute() */ }
        start = end + 1;
    }
    long firstRecur = -1, lastRecur = -1;
    for (size_t k = 0; k < sts.size(); ++k)
        if (sts[k].type == Statement::Recur) {
            if (firstRecur < 0) firstRecur = (long)k;
            lastRecur = (long)k;
        }
    auto report = [&](const Statement& st, const std::string& msg) {
        if (!page.errors.count(st.name)) page.errors[st.name] = msg;
        if (firstPage) memoErrors.push_back("Ligne " + std::to_string(st.line) + " : " + msg);
    };
    auto store = [&](const std::string& name, Value v) {
        if (!v.scalar && v.v.size() != n) v.v.resize(n, kNaN);
        ctx.vars[name] = v;
        page.calc[name] = std::move(v);
    };
    auto column = [&](const std::string& name) -> Column& {
        Value& v = ctx.vars[name];
        if (v.scalar) { double s = ctx.vars.count(name) && page.calc.count(name) ? v.s : kNaN; v = Value(Column(n, s)); }
        return v.v;
    };

    for (long k = 0; k < (long)sts.size(); ++k) {
        const Statement& st = sts[k];
        if (k == firstRecur) {
            // Euler loop: every statement from the first to the last recurrence
            // line is executed row after row.
            std::vector<bool> failed(sts.size(), false);
            for (long j = firstRecur; j <= lastRecur; ++j)
                if (!page.calc.count(sts[j].name) || page.calc[sts[j].name].scalar) {
                    double init = page.calc.count(sts[j].name) ? page.calc[sts[j].name].s : kNaN;
                    Column c(n, kNaN);
                    if (sts[j].type != Statement::Recur) std::fill(c.begin(), c.end(), init);
                    else if (n) c[0] = init;
                    ctx.vars[sts[j].name] = Value(c);
                }
            for (size_t i = 0; i < n; ++i) {
                for (long j = firstRecur; j <= lastRecur; ++j) {
                    const Statement& s = sts[j];
                    if (failed[j] || s.type == Statement::Init) continue;
                    if (s.type == Statement::Recur && i == 0) continue;
                    try {
                        ctx.vars[s.name].v[i] = s.expr.evalRow(ctx, (long)i);
                    } catch (const ExprError& e) {
                        failed[j] = true;
                        report(s, e.what());
                    }
                }
            }
            for (long j = firstRecur; j <= lastRecur; ++j)
                if (sts[j].type != Statement::Init) page.calc[sts[j].name] = ctx.vars[sts[j].name];
            k = lastRecur;
            continue;
        }
        try {
            if (st.type == Statement::Init) {
                double v0 = st.expr.evalRow(ctx, 0);
                if (k < firstRecur) {
                    // value kept as the start of the loop that follows
                    Column c(n, kNaN);
                    if (n) c[0] = v0;
                    ctx.vars[st.name] = Value(c);
                    page.calc[st.name] = Value(v0);
                } else if (n) {
                    column(st.name)[0] = v0;
                    page.calc[st.name] = ctx.vars[st.name];
                }
                continue;
            }
            Value v = st.expr.eval(ctx);
            Value uv;
            bool hasU = propagate(st.expr, ctx, page.u, uv);
            store(st.name, std::move(v));
            if (hasU) page.u[st.name] = std::move(uv);
        } catch (const ExprError& e) {
            report(st, e.what());
        }
    }
    // an Init statement before a loop left a scalar marker: restore columns
    for (auto& c : page.calc)
        if (ctx.vars.count(c.first) && !ctx.vars[c.first].scalar && c.second.scalar &&
            firstRecur >= 0)
            c.second = ctx.vars[c.first];
}

// ---------------------------------------------------------------- format ---
std::string formatNumber(double v, int digits) {
    if (std::isnan(v)) return "";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*g", std::max(1, std::min(digits, 15)), v);
    return buf;
}

std::string formatWithUncertainty(double value, double u, int digitsU) {
    if (!std::isfinite(value)) return "—";
    if (!std::isfinite(u) || u <= 0) return formatNumber(value, 6);
    int rank = (int)std::floor(std::log10(u)) - (digitsU - 1);
    double f = std::pow(10.0, rank);
    double ur = std::ceil(u / f - 1e-9) * f;          // rounded up
    double vr = std::round(value / f) * f;
    if (vr == 0) vr = 0;                              // no "-0.00"
    char buf[128];
    if (rank <= 0 && rank >= -9 && std::fabs(vr) < 1e7) {
        std::snprintf(buf, sizeof buf, "%.*f ± %.*f", -rank, vr, -rank, ur);
    } else if (rank > 0 && rank <= 6) {
        std::snprintf(buf, sizeof buf, "%.0f ± %.0f", vr, ur);
    } else {
        int ex = vr != 0 ? (int)std::floor(std::log10(std::fabs(vr))) : rank;
        ex = std::max(ex, rank);
        int dec = ex - rank;
        double sc = std::pow(10.0, ex);
        std::snprintf(buf, sizeof buf, "(%.*f ± %.*f)e%d", dec, vr / sc, dec, ur / sc, ex);
    }
    return buf;
}

double parseNumber(const std::string& text) {
    std::string s = trim(text);
    if (s.empty()) return kNaN;
    std::replace(s.begin(), s.end(), ',', '.');
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) return kNaN;
    std::string rest = trim(end);
    if (rest.empty()) return v;
    static const std::pair<const char*, double> suffix[] = {
        {"p", 1e-12}, {"n", 1e-9}, {"µ", 1e-6}, {"μ", 1e-6}, {"u", 1e-6}, {"m", 1e-3},
        {"k", 1e3}, {"M", 1e6}, {"G", 1e9}};
    for (auto& sx : suffix) if (rest == sx.first) return v * sx.second;
    return kNaN;
}

} // namespace exao
