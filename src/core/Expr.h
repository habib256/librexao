// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Mathematical expression parser and evaluator. No scripting engine: a small
// recursive-descent parser over a fixed grammar, safe on untrusted files.
//
// Syntax, as a student writes it:
//   + - * / ^ (power), parentheses, unary minus
//   comparisons < <= > >= = <>, AND OR XOR NOT, if(test, a, b) / si(...)
//   decimal point; a decimal comma is accepted outside argument lists
//   names: letters and digits (case-sensitive), optional trailing ' or ''
//   indexing: x[i-1], where i is the current row (first row is 0)
//   function names are case-insensitive; see functionHelp() for the list
#pragma once

#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace exao {

struct ExprError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// A value is either one number (parameter, constant) or a column.
struct Value {
    bool scalar = true;
    double s = 0.0;
    std::vector<double> v;

    Value() = default;
    Value(double x) : scalar(true), s(x) {}
    Value(std::vector<double> col) : scalar(false), v(std::move(col)) {}

    size_t size() const { return scalar ? 1 : v.size(); }
    double at(size_t i) const { return scalar ? s : (i < v.size() ? v[i] : nan()); }
    // Column of length n (a scalar is repeated).
    std::vector<double> column(size_t n) const;
    static double nan();
};

struct Context {
    std::map<std::string, Value> vars;
    bool degrees = false;
};

class Expr {
public:
    Expr() = default;
    explicit Expr(const std::string& text);   // throws ExprError

    // Whole-column evaluation.
    Value eval(const Context& ctx) const;
    // Value at one row: columns are read at `row`; column functions (diff,
    // intg, moy...) are refused. Used by Euler loops and differential equations.
    double evalRow(const Context& ctx, long row) const;

    // Names used as variables (function names excluded; constants included
    // only when not shadowed, see isConstant()).
    const std::set<std::string>& names() const { return names_; }
    const std::set<std::string>& calls() const { return calls_; }  // lower case
    bool usesColumnFunction() const;
    const std::string& text() const { return text_; }
    bool empty() const { return !root_; }

    struct Node;

private:
    std::string text_;
    std::shared_ptr<Node> root_;
    std::set<std::string> names_;
    std::set<std::string> calls_;
};

bool isConstant(const std::string& name);
// Letter first, then letters and digits; optional trailing ' or ''.
bool isValidName(const std::string& name);
// Makes any label usable as a name ("Temp (°C)" -> "Temp"); never empty.
std::string sanitizeName(const std::string& label);

struct FunctionHelp { const char* signature; const char* help; };
const std::vector<FunctionHelp>& functionHelp();
const std::vector<std::pair<std::string, double>>& constants();

Value evaluate(const std::string& text, const Context& ctx);

} // namespace exao
