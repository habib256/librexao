// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Expr.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <random>

#include "Analysis.h"

namespace exao {

namespace {
const double kPi = 3.14159265358979323846;
const double kNaN = std::numeric_limits<double>::quiet_NaN();

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
bool isLetter(unsigned char c) { return std::isalpha(c) || c >= 0x80; }
} // namespace

double Value::nan() { return kNaN; }

std::vector<double> Value::column(size_t n) const {
    if (scalar) return std::vector<double>(n, s);
    std::vector<double> r = v;
    r.resize(n, kNaN);
    return r;
}

const std::vector<std::pair<std::string, double>>& constants() {
    static const std::vector<std::pair<std::string, double>> k = {
        {"pi", kPi}, {"π", kPi}, {"e", 2.718281828459045},
        {"c0", 299792458.0}, {"G0", 6.67430e-11}, {"h0", 6.62607015e-34},
        {"kB", 1.380649e-23}, {"NA", 6.02214076e23}, {"R0", 8.314462618},
        {"g0", 9.80665}, {"qe", 1.602176634e-19}, {"eps0", 8.8541878128e-12},
        {"mu0", 1.25663706212e-6}, {"F0", 96485.33212},
    };
    return k;
}

bool isConstant(const std::string& name) {
    for (auto& c : constants()) if (c.first == name) return true;
    return false;
}

bool isValidName(const std::string& name) {
    size_t n = name.size();
    while (n > 0 && name[n - 1] == '\'') --n;
    if (n == 0 || name.size() - n > 2 || !isLetter((unsigned char)name[0])) return false;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!isLetter(c) && !std::isdigit(c)) return false;
    }
    return true;
}

std::string sanitizeName(const std::string& label) {
    std::string r;
    for (unsigned char c : label) {
        if (c == '(' || c == '[' || c == '/') break;       // unit follows
        if (isLetter(c) || (std::isdigit(c) && !r.empty())) r += (char)c;
    }
    return r.empty() ? "g" : r;
}

// ---------------------------------------------------------------- AST ------
struct Expr::Node {
    enum Kind { Num, Var, Neg, Not, Bin, Call, Index } kind = Num;
    double num = 0;
    std::string name;      // Var, Call (lower case), Index (target), Bin (operator)
    std::vector<std::shared_ptr<Node>> args;
};

namespace {
using NodeP = std::shared_ptr<Expr::Node>;

// ------------------------------------------------------------- parser ------
class Parser {
public:
    Parser(const std::string& s, std::set<std::string>& names, std::set<std::string>& calls)
        : s_(s), names_(names), calls_(calls) {}

    NodeP parse() {
        NodeP n = parseOr();
        skip();
        if (p_ < s_.size()) fail(std::string("caractère inattendu « ") + s_[p_] + " »");
        return n;
    }

private:
    const std::string& s_;
    size_t p_ = 0;
    int argDepth_ = 0;     // > 0 inside a function argument list
    int indexDepth_ = 0;   // > 0 inside [ ]
    std::set<std::string>& names_;
    std::set<std::string>& calls_;

    [[noreturn]] void fail(const std::string& why) const {
        throw ExprError("Erreur de syntaxe dans « " + s_ + " » : " + why);
    }
    void skip() { while (p_ < s_.size() && std::isspace((unsigned char)s_[p_])) ++p_; }
    bool eat(const char* tok) {
        skip();
        size_t n = std::char_traits<char>::length(tok);
        if (s_.compare(p_, n, tok) == 0) { p_ += n; return true; }
        return false;
    }
    // Case-insensitive keyword, not followed by a name character.
    bool eatWord(const char* w) {
        skip();
        size_t n = std::char_traits<char>::length(w);
        if (p_ + n > s_.size()) return false;
        for (size_t i = 0; i < n; ++i)
            if (std::tolower((unsigned char)s_[p_ + i]) != w[i]) return false;
        if (p_ + n < s_.size()) {
            unsigned char c = (unsigned char)s_[p_ + n];
            if (isLetter(c) || std::isdigit(c)) return false;
        }
        p_ += n;
        return true;
    }
    static NodeP bin(const char* op, NodeP a, NodeP b) {
        auto n = std::make_shared<Expr::Node>();
        n->kind = Expr::Node::Bin; n->name = op; n->args = {a, b};
        return n;
    }

    NodeP parseOr() {
        NodeP a = parseAnd();
        for (;;) {
            if (eatWord("or")) a = bin("or", a, parseAnd());
            else if (eatWord("xor")) a = bin("xor", a, parseAnd());
            else return a;
        }
    }
    NodeP parseAnd() {
        NodeP a = parseCmp();
        while (eatWord("and")) a = bin("and", a, parseCmp());
        return a;
    }
    NodeP parseCmp() {
        NodeP a = parseAdd();
        skip();
        static const char* ops[] = {"<=", ">=", "<>", "!=", "==", "≤", "≥", "≠", "<", ">", "="};
        static const char* canon[] = {"<=", ">=", "<>", "<>", "=", "<=", ">=", "<>", "<", ">", "="};
        for (int i = 0; i < 11; ++i)
            if (eat(ops[i])) return bin(canon[i], a, parseAdd());
        return a;
    }
    NodeP parseAdd() {
        NodeP a = parseMul();
        for (;;) {
            if (eat("+")) a = bin("+", a, parseMul());
            else if (eat("-") || eat("−")) a = bin("-", a, parseMul());
            else return a;
        }
    }
    NodeP parseMul() {
        NodeP a = parseUnary();
        for (;;) {
            if (eat("*") || eat("×") || eat("·")) a = bin("*", a, parseUnary());
            else if (eat("/") || eat("÷")) a = bin("/", a, parseUnary());
            else return a;
        }
    }
    NodeP parseUnary() {
        if (eat("-") || eat("−")) {
            auto n = std::make_shared<Expr::Node>();
            n->kind = Expr::Node::Neg; n->args = {parseUnary()};
            return n;
        }
        if (eat("+")) return parseUnary();
        return parsePow();
    }
    NodeP parsePow() {
        NodeP a = parsePrimary();
        for (;;) {   // postfix ² ³
            if (eat("²")) a = bin("^", a, number(2));
            else if (eat("³")) a = bin("^", a, number(3));
            else break;
        }
        if (eat("^") || eat("**")) return bin("^", a, parseUnary());  // right assoc.
        return a;
    }
    static NodeP number(double v) {
        auto n = std::make_shared<Expr::Node>();
        n->num = v;
        return n;
    }
    NodeP parsePrimary() {
        skip();
        if (p_ >= s_.size()) fail("expression incomplète");
        unsigned char c = (unsigned char)s_[p_];
        if (c == '(') {
            ++p_;
            int saved = argDepth_;
            argDepth_ = 0;
            NodeP n = parseOr();
            argDepth_ = saved;
            if (!eat(")")) fail("parenthèse fermante manquante");
            return n;
        }
        if (std::isdigit(c) || c == '.') return parseNumber();
        if (isLetter(c)) return parseName();
        fail(std::string("caractère inattendu « ") + (char)c + " »");
    }
    NodeP parseNumber() {
        size_t start = p_;
        std::string txt;
        while (p_ < s_.size() && std::isdigit((unsigned char)s_[p_])) txt += s_[p_++];
        bool frac = false;
        if (p_ < s_.size() && s_[p_] == '.') frac = true;
        // decimal comma: only outside argument lists, and followed by a digit
        else if (p_ + 1 < s_.size() && s_[p_] == ',' && argDepth_ == 0 && indexDepth_ == 0
                 && std::isdigit((unsigned char)s_[p_ + 1]))
            frac = true;
        if (frac) {
            ++p_;
            txt += '.';
            while (p_ < s_.size() && std::isdigit((unsigned char)s_[p_])) txt += s_[p_++];
        }
        if (p_ < s_.size() && (s_[p_] == 'e' || s_[p_] == 'E')) {
            size_t q = p_ + 1;
            if (q < s_.size() && (s_[q] == '+' || s_[q] == '-')) ++q;
            if (q < s_.size() && std::isdigit((unsigned char)s_[q])) {
                txt += 'e';
                if (s_[p_ + 1] == '+' || s_[p_ + 1] == '-') txt += s_[p_ + 1];
                p_ = q;
                while (p_ < s_.size() && std::isdigit((unsigned char)s_[p_])) txt += s_[p_++];
            }
        }
        if (txt.empty() || txt == ".") { p_ = start; fail("nombre invalide"); }
        return number(std::strtod(txt.c_str(), nullptr));
    }
    NodeP parseName() {
        std::string name;
        while (p_ < s_.size()) {
            unsigned char c = (unsigned char)s_[p_];
            if (isLetter(c) || std::isdigit(c)) { name += (char)c; ++p_; }
            else break;
        }
        // the multiplication dot and similar UTF-8 operators must not be eaten
        for (const char* op : {"×", "·", "÷", "−", "²", "³", "≤", "≥", "≠"}) {
            size_t k = name.find(op);
            if (k != std::string::npos) { p_ -= name.size() - k; name.resize(k); }
        }
        if (name.empty()) fail("nom attendu");
        int primes = 0;
        while (p_ < s_.size() && s_[p_] == '\'' && primes < 2) { name += '\''; ++p_; ++primes; }
        skip();
        auto n = std::make_shared<Expr::Node>();
        if (p_ < s_.size() && s_[p_] == '(' && primes == 0) {
            ++p_;
            n->kind = Expr::Node::Call;
            n->name = lower(name);
            if (n->name == "si") n->name = "if";
            calls_.insert(n->name);
            ++argDepth_;
            if (!eat(")")) {
                do { n->args.push_back(parseOr()); } while (eat(",") || eat(";"));
                if (!eat(")")) fail("parenthèse fermante manquante après " + name + "(");
            }
            --argDepth_;
            return n;
        }
        if (p_ < s_.size() && s_[p_] == '[') {
            ++p_;
            n->kind = Expr::Node::Index;
            n->name = name;
            names_.insert(name);
            ++indexDepth_;
            n->args.push_back(parseOr());
            --indexDepth_;
            if (!eat("]")) fail("crochet fermant manquant");
            return n;
        }
        n->kind = Expr::Node::Var;
        n->name = name;
        // inside [ ], i is the current row, not a quantity
        if (!(indexDepth_ > 0 && name == "i")) names_.insert(name);
        return n;
    }
};

// ---------------------------------------------------------- evaluation -----
struct Ev {
    const Context& ctx;
    long row;        // >= 0: scalar evaluation at this row
    bool inIndex;
};

Value map1(const Value& a, const std::function<double(double)>& f) {
    if (a.scalar) return Value(f(a.s));
    std::vector<double> r(a.v.size());
    for (size_t i = 0; i < r.size(); ++i) r[i] = f(a.v[i]);
    return Value(std::move(r));
}

Value map2(const Value& a, const Value& b, const std::function<double(double, double)>& f) {
    if (a.scalar && b.scalar) return Value(f(a.s, b.s));
    size_t n = a.scalar ? b.v.size() : a.v.size();
    if (!a.scalar && !b.scalar && a.v.size() != b.v.size())
        throw ExprError("Les grandeurs n'ont pas le même nombre de lignes");
    std::vector<double> r(n);
    for (size_t i = 0; i < n; ++i) r[i] = f(a.at(i), b.at(i));
    return Value(std::move(r));
}

Value map3(const Value& a, const Value& b, const Value& c,
           const std::function<double(double, double, double)>& f) {
    if (a.scalar && b.scalar && c.scalar) return Value(f(a.s, b.s, c.s));
    size_t n = 0;
    for (const Value* v : {&a, &b, &c})
        if (!v->scalar) {
            if (n && v->v.size() != n)
                throw ExprError("Les grandeurs n'ont pas le même nombre de lignes");
            n = v->v.size();
        }
    std::vector<double> r(n);
    for (size_t i = 0; i < n; ++i) r[i] = f(a.at(i), b.at(i), c.at(i));
    return Value(std::move(r));
}

const std::vector<double>& col(const Value& v, const char* fn) {
    if (v.scalar) throw ExprError(std::string(fn) + "() attend une grandeur-colonne");
    return v.v;
}
int asInt(const Value& v) { return (int)std::lround(v.at(0)); }

std::mt19937& rng() {
    static std::mt19937 g(20270101u);
    return g;
}

double besselJ(int n, double x) {
    if (std::fabs(x) >= 30) return 0.0;
    // integral representation, Simpson's rule
    const int steps = 200;
    double s = 0;
    for (int k = 0; k <= steps; ++k) {
        double t = kPi * k / steps;
        double f = std::cos(n * t - x * std::sin(t));
        s += f * (k == 0 || k == steps ? 1 : (k % 2 ? 4 : 2));
    }
    return s / (3.0 * steps);
}

struct Fn {
    int minArgs, maxArgs;
    bool column;   // mixes rows: refused in row mode, no uncertainty propagation
    std::function<Value(const std::vector<Value>&, bool degrees)> f;
};

Value scalarOf(const std::vector<double>& c, const std::function<double(const std::vector<double>&)>& f) {
    std::vector<double> fin;
    for (double x : c) if (std::isfinite(x)) fin.push_back(x);
    return Value(fin.empty() ? kNaN : f(fin));
}

// Slope (which = 1) or intercept (which = 0) of the regression line y = a x + b.
double linreg(const std::vector<double>& x, const std::vector<double>& y, int which) {
    std::vector<double> c = polyfit(x, y, 1);
    return c.empty() ? kNaN : c[which];
}

const std::map<std::string, Fn>& functions() {
    static std::map<std::string, Fn> F;
    if (!F.empty()) return F;
    auto el = [](double (*f)(double)) {
        return Fn{1, 1, false, [f](const std::vector<Value>& a, bool) { return map1(a[0], f); }};
    };
    auto trig = [](double (*f)(double)) {
        return Fn{1, 1, false, [f](const std::vector<Value>& a, bool deg) {
            return map1(a[0], [f, deg](double x) { return f(deg ? x * kPi / 180 : x); });
        }};
    };
    auto atrig = [](double (*f)(double)) {
        return Fn{1, 1, false, [f](const std::vector<Value>& a, bool deg) {
            return map1(a[0], [f, deg](double x) { return deg ? f(x) * 180 / kPi : f(x); });
        }};
    };
    auto stat = [](const char* name, std::function<double(const std::vector<double>&)> f) {
        std::string nm = name;
        return Fn{1, 1, true, [nm, f](const std::vector<Value>& a, bool) {
            return scalarOf(col(a[0], nm.c_str()), f);
        }};
    };
    F["sin"] = trig(std::sin); F["cos"] = trig(std::cos); F["tan"] = trig(std::tan);
    F["asin"] = F["arcsin"] = atrig(std::asin);
    F["acos"] = F["arccos"] = atrig(std::acos);
    F["atan"] = F["arctan"] = atrig(std::atan);
    F["atan2"] = Fn{2, 2, false, [](const std::vector<Value>& a, bool deg) {
        return map2(a[0], a[1], [deg](double y, double x) {
            double r = std::atan2(y, x);
            return deg ? r * 180 / kPi : r;
        });
    }};
    F["sh"] = F["sinh"] = el(std::sinh); F["ch"] = F["cosh"] = el(std::cosh);
    F["th"] = F["tanh"] = el(std::tanh);
    F["exp"] = el(std::exp); F["ln"] = el(std::log); F["log"] = F["log10"] = el(std::log10);
    F["log2"] = el(std::log2);
    F["sqrt"] = F["rac"] = el(std::sqrt); F["abs"] = el(std::fabs);
    F["int"] = F["ent"] = F["floor"] = el(std::floor); F["ceil"] = el(std::ceil);
    F["round"] = F["arrondi"] = el(std::round); F["erf"] = el(std::erf);
    F["sqr"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) { return x * x; });
    }};
    F["frac"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) { return x - std::floor(x); });
    }};
    F["sign"] = F["sgn"] = F["signe"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) { return x > 0 ? 1.0 : (x < 0 ? -1.0 : 0.0); });
    }};
    F["sinc"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) { return x == 0 ? 1.0 : std::sin(x) / x; });
    }};
    F["ech"] = F["heaviside"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) { return x < 0 ? 0.0 : 1.0; });
    }};
    F["not"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) { return x == 0 ? 1.0 : 0.0; });
    }};
    F["bessel"] = Fn{2, 2, false, [](const std::vector<Value>& a, bool) {
        return map2(a[0], a[1], [](double n, double x) { return besselJ((int)std::lround(n), x); });
    }};
    F["j1c"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) {
            if (std::fabs(x) >= 15) return 0.0;
            return x == 0 ? 0.5 : besselJ(1, x) / x;
        });
    }};
    F["gauss"] = Fn{3, 3, false, [](const std::vector<Value>& a, bool) {
        return map3(a[0], a[1], a[2], [](double x, double m, double s) {
            return std::exp(-0.5 * (x - m) * (x - m) / (s * s)) / (s * std::sqrt(2 * kPi));
        });
    }};
    F["poisson"] = Fn{2, 2, false, [](const std::vector<Value>& a, bool) {
        return map2(a[0], a[1], [](double n, double l) {
            return std::exp(n * std::log(l) - l - std::lgamma(n + 1));
        });
    }};
    F["creneau"] = Fn{2, 3, false, [](const std::vector<Value>& a, bool) {
        Value r = a.size() > 2 ? a[2] : Value(0.5);
        return map3(a[0], a[1], r, [](double t, double f, double duty) {
            double ph = t * f - std::floor(t * f);
            return ph < duty ? 1.0 : 0.0;
        });
    }};
    F["triangle"] = Fn{2, 3, false, [](const std::vector<Value>& a, bool) {
        Value r = a.size() > 2 ? a[2] : Value(0.5);
        return map3(a[0], a[1], r, [](double t, double f, double duty) {
            double ph = t * f - std::floor(t * f);
            if (duty <= 0) return 1 - ph;
            if (duty >= 1) return ph;
            return ph < duty ? ph / duty : (1 - ph) / (1 - duty);
        });
    }};
    F["rand"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) {
            return x * std::uniform_real_distribution<double>(0, 1)(rng());
        });
    }};
    F["noise"] = F["bruit"] = Fn{1, 1, false, [](const std::vector<Value>& a, bool) {
        return map1(a[0], [](double x) {
            return x * std::uniform_real_distribution<double>(-1, 1)(rng());
        });
    }};
    F["if"] = Fn{3, 3, false, [](const std::vector<Value>& a, bool) {
        return map3(a[0], a[1], a[2], [](double c, double x, double y) { return c != 0 ? x : y; });
    }};
    // ---- column functions
    F["diff"] = F["deriv"] = Fn{2, 4, true, [](const std::vector<Value>& a, bool) {
        return Value(derivative(col(a[0], "diff"), col(a[1], "diff"),
                                a.size() > 2 ? asInt(a[2]) : 2, a.size() > 3 ? asInt(a[3]) : 3));
    }};
    F["diff2"] = Fn{2, 3, true, [](const std::vector<Value>& a, bool) {
        return Value(secondDerivative(col(a[0], "diff2"), col(a[1], "diff2"),
                                      a.size() > 2 ? asInt(a[2]) : 5));
    }};
    F["intg"] = F["integ"] = Fn{2, 2, true, [](const std::vector<Value>& a, bool) {
        return Value(integral(col(a[0], "intg"), col(a[1], "intg")));
    }};
    F["aire"] = Fn{2, 2, true, [](const std::vector<Value>& a, bool) {
        auto r = integral(col(a[0], "aire"), col(a[1], "aire"));
        return Value(r.empty() ? kNaN : r.back());
    }};
    F["lisse"] = F["lissage"] = Fn{1, 2, true, [](const std::vector<Value>& a, bool) {
        return Value(smooth(col(a[0], "lisse"), a.size() > 1 ? asInt(a[1]) : 5));
    }};
    F["decale"] = Fn{2, 2, true, [](const std::vector<Value>& a, bool) {
        return Value(shift(col(a[0], "decale"), asInt(a[1])));
    }};
    F["cumul"] = Fn{1, 1, true, [](const std::vector<Value>& a, bool) {
        std::vector<double> r = col(a[0], "cumul");
        double s = 0;
        for (double& x : r) { if (std::isfinite(x)) s += x; x = s; }
        return Value(std::move(r));
    }};
    F["delta"] = Fn{1, 1, true, [](const std::vector<Value>& a, bool) {
        const auto& c = col(a[0], "delta");
        std::vector<double> r(c.size(), kNaN);
        for (size_t i = 1; i < c.size(); ++i) r[i] = c[i] - c[i - 1];
        return Value(std::move(r));
    }};
    auto mean = [](const std::vector<double>& c) {
        double s = 0; for (double x : c) s += x; return s / c.size();
    };
    F["moy"] = F["mean"] = F["moyenne"] = stat("moy", mean);
    F["somme"] = F["sum"] = stat("somme", [](const std::vector<double>& c) {
        double s = 0; for (double x : c) s += x; return s;
    });
    F["stdev"] = F["ecart"] = F["ecarttype"] = stat("stdev", [](const std::vector<double>& c) {
        return statistics(c).stddev;
    });
    F["eff"] = stat("eff", [](const std::vector<double>& c) {
        double s = 0; for (double x : c) s += x * x; return std::sqrt(s / c.size());
    });
    F["mediane"] = stat("mediane", [](const std::vector<double>& c) { return statistics(c).median; });
    F["max"] = stat("max", [](const std::vector<double>& c) { return *std::max_element(c.begin(), c.end()); });
    F["min"] = stat("min", [](const std::vector<double>& c) { return *std::min_element(c.begin(), c.end()); });
    F["init"] = F["premier"] = Fn{1, 1, true, [](const std::vector<Value>& a, bool) {
        const auto& c = col(a[0], "init");
        return Value(c.empty() ? kNaN : c.front());
    }};
    F["dernier"] = Fn{1, 1, true, [](const std::vector<Value>& a, bool) {
        const auto& c = col(a[0], "dernier");
        return Value(c.empty() ? kNaN : c.back());
    }};
    F["npoints"] = Fn{1, 1, true, [](const std::vector<Value>& a, bool) {
        return Value((double)a[0].size());
    }};
    auto posOf = [](bool wantMax) {
        return Fn{2, 2, true, [wantMax](const std::vector<Value>& a, bool) {
            const auto& y = col(a[0], "posmax");
            const auto& x = col(a[1], "posmax");
            long best = -1;
            for (size_t i = 0; i < y.size() && i < x.size(); ++i)
                if (std::isfinite(y[i]) && (best < 0 || (wantMax ? y[i] > y[best] : y[i] < y[best])))
                    best = (long)i;
            return Value(best < 0 ? kNaN : x[best]);
        }};
    };
    F["posmax"] = posOf(true); F["posmin"] = posOf(false);
    F["pente"] = Fn{2, 2, true, [](const std::vector<Value>& a, bool) {
        return Value(linreg(col(a[0], "pente"), col(a[1], "pente"), 1));
    }};
    F["origine"] = Fn{2, 2, true, [](const std::vector<Value>& a, bool) {
        return Value(linreg(col(a[0], "origine"), col(a[1], "origine"), 0));
    }};
    F["freq"] = Fn{2, 2, true, [](const std::vector<Value>& a, bool) {
        return Value(signalFrequency(col(a[0], "freq"), col(a[1], "freq")));
    }};
    return F;
}

Value ev(const Expr::Node& n, Ev& e);

double evScalar(const Expr::Node& n, Ev& e) {
    Value v = ev(n, e);
    return v.at(0);
}

Value lookup(const std::string& name, Ev& e) {
    if (e.inIndex && name == "i") return Value((double)e.row);
    auto it = e.ctx.vars.find(name);
    if (it != e.ctx.vars.end()) {
        if (e.row >= 0 && !it->second.scalar) {
            const auto& c = it->second.v;
            return Value(e.row < (long)c.size() ? c[e.row] : kNaN);
        }
        return it->second;
    }
    if (name == "iLigne" && e.row >= 0) return Value((double)e.row);
    for (auto& c : constants()) if (c.first == name) return Value(c.second);
    throw ExprError("Grandeur inconnue : " + name);
}

Value ev(const Expr::Node& n, Ev& e) {
    using K = Expr::Node;
    switch (n.kind) {
        case K::Num: return Value(n.num);
        case K::Var: return lookup(n.name, e);
        case K::Neg: return map1(ev(*n.args[0], e), [](double x) { return -x; });
        case K::Not: return map1(ev(*n.args[0], e), [](double x) { return x == 0 ? 1.0 : 0.0; });
        case K::Bin: {
            Value a = ev(*n.args[0], e), b = ev(*n.args[1], e);
            const std::string& op = n.name;
            if (op == "+") return map2(a, b, [](double x, double y) { return x + y; });
            if (op == "-") return map2(a, b, [](double x, double y) { return x - y; });
            if (op == "*") return map2(a, b, [](double x, double y) { return x * y; });
            if (op == "/") return map2(a, b, [](double x, double y) { return y == 0 ? kNaN : x / y; });
            if (op == "^") return map2(a, b, [](double x, double y) { return std::pow(x, y); });
            if (op == "<") return map2(a, b, [](double x, double y) { return (double)(x < y); });
            if (op == "<=") return map2(a, b, [](double x, double y) { return (double)(x <= y); });
            if (op == ">") return map2(a, b, [](double x, double y) { return (double)(x > y); });
            if (op == ">=") return map2(a, b, [](double x, double y) { return (double)(x >= y); });
            if (op == "=") return map2(a, b, [](double x, double y) { return (double)(x == y); });
            if (op == "<>") return map2(a, b, [](double x, double y) { return (double)(x != y); });
            if (op == "and") return map2(a, b, [](double x, double y) { return (double)(x != 0 && y != 0); });
            if (op == "or") return map2(a, b, [](double x, double y) { return (double)(x != 0 || y != 0); });
            if (op == "xor") return map2(a, b, [](double x, double y) { return (double)((x != 0) != (y != 0)); });
            throw ExprError("Opérateur inconnu : " + op);
        }
        case K::Index: {
            auto it = e.ctx.vars.find(n.name);
            if (it == e.ctx.vars.end()) throw ExprError("Grandeur inconnue : " + n.name);
            const Value& target = it->second;
            auto at = [&](long row) {
                Ev sub{e.ctx, row, true};
                double idx = evScalar(*n.args[0], sub);
                if (!std::isfinite(idx)) return kNaN;
                long k = std::lround(idx);
                if (target.scalar) return target.s;
                return (k >= 0 && k < (long)target.v.size()) ? target.v[k] : kNaN;
            };
            if (e.row >= 0) return Value(at(e.row));
            if (target.scalar) return target;
            std::vector<double> r(target.v.size());
            for (size_t i = 0; i < r.size(); ++i) r[i] = at((long)i);
            return Value(std::move(r));
        }
        case K::Call: {
            auto& F = functions();
            auto it = F.find(n.name);
            if (it == F.end()) throw ExprError("Fonction inconnue : " + n.name + "()");
            const Fn& fn = it->second;
            if ((int)n.args.size() < fn.minArgs || (int)n.args.size() > fn.maxArgs)
                throw ExprError("Mauvais nombre d'arguments pour " + n.name + "()");
            if (fn.column && e.row >= 0)
                throw ExprError(n.name + "() n'est pas utilisable dans une équation "
                                "différentielle ni dans une boucle d'Euler");
            std::vector<Value> args;
            args.reserve(n.args.size());
            for (auto& a : n.args) args.push_back(ev(*a, e));
            try {
                return fn.f(args, e.ctx.degrees);
            } catch (const std::invalid_argument& ex) {
                throw ExprError(n.name + "() : " + ex.what());
            }
        }
    }
    throw ExprError("Expression non prise en charge");
}
} // namespace

// ------------------------------------------------------------------ API ----
Expr::Expr(const std::string& text) : text_(text) {
    bool blank = true;
    for (unsigned char c : text) if (!std::isspace(c)) blank = false;
    if (blank) throw ExprError("Expression vide");
    Parser p(text_, names_, calls_);
    root_ = p.parse();
}

Value Expr::eval(const Context& ctx) const {
    if (!root_) throw ExprError("Expression vide");
    Ev e{ctx, -1, false};
    return ev(*root_, e);
}

double Expr::evalRow(const Context& ctx, long row) const {
    if (!root_) throw ExprError("Expression vide");
    Ev e{ctx, row, false};
    return ev(*root_, e).at(0);
}

bool Expr::usesColumnFunction() const {
    auto& F = functions();
    for (auto& c : calls_) {
        auto it = F.find(c);
        if (it != F.end() && it->second.column) return true;
    }
    return false;
}

Value evaluate(const std::string& text, const Context& ctx) { return Expr(text).eval(ctx); }

const std::vector<FunctionHelp>& functionHelp() {
    static const std::vector<FunctionHelp> h = {
        {"sin(x) cos(x) tan(x)", "trigonométrie (degrés ou radians selon le réglage)"},
        {"asin(x) acos(x) atan(x) atan2(y,x)", "fonctions réciproques"},
        {"sh(x) ch(x) th(x)", "fonctions hyperboliques"},
        {"exp(x) ln(x) log(x)", "exponentielle, logarithme népérien, logarithme décimal"},
        {"sqrt(x) sqr(x) abs(x) sign(x)", "racine, carré, valeur absolue, signe"},
        {"int(x) frac(x) ceil(x) round(x)", "partie entière, fractionnaire, arrondis"},
        {"sinc(x) erf(x) bessel(n,x) j1c(x)", "sinus cardinal, fonction d'erreur, Bessel"},
        {"gauss(x,m,s) poisson(n,l)", "lois de probabilité"},
        {"if(test,a,b)", "a si le test est vrai, b sinon ; AND OR XOR NOT permis"},
        {"ech(x) creneau(t,f,r) triangle(t,f,r)", "échelon, créneau et triangle de fréquence f"},
        {"rand(x) noise(x)", "valeur aléatoire dans [0,x] ou [-x,x]"},
        {"x[i-1]  x[i+1]  x[0]", "valeur d'une autre ligne (i = ligne courante, la première est 0)"},
        {"diff(y,x) diff(y,x,p,n)", "dérivée dy/dx (lissage d'ordre p sur n points)"},
        {"diff2(y,x)", "dérivée seconde"},
        {"intg(y,x) aire(y,x)", "primitive (trapèzes) ; aire totale"},
        {"lisse(y,n)", "moyenne glissante sur n points"},
        {"moy(y) stdev(y) eff(y) mediane(y)", "moyenne, écart-type, valeur efficace, médiane"},
        {"min(y) max(y) somme(y) init(y)", "extremums, somme, valeur initiale"},
        {"posmax(y,x) posmin(y,x)", "valeur de x au maximum / minimum de y"},
        {"pente(x,y) origine(x,y)", "droite de régression y = a·x + b"},
        {"freq(y,t)", "fréquence d'un signal périodique"},
        {"cumul(y) delta(y) decale(y,n)", "somme cumulée, écart entre lignes, décalage"},
    };
    return h;
}

} // namespace exao
