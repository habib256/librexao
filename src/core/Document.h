// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Data model: a document holds quantities shared by all its pages; each page
// is one series of measurements (one experiment).
//
//   Experimental : a column of measurements (one value per row and per page)
//   Parameter    : one value per page (mass, resistance...)
//   Calculated   : defined by a line of the expression memo, "v=diff(x,t)_m/s"
//
// The memo is the source of truth for calculated quantities. Its lines are
//   ' a comment
//   name=expression_unit          (":=" accepted; the unit is optional)
//   name[0]=expression_unit       initial value of an Euler loop
//   name[i]=expression            recurrence: rows 1..n-1 are computed in turn
#pragma once

#include <map>
#include <string>
#include <vector>

#include "Analysis.h"
#include "Expr.h"

namespace exao {

enum class Kind { Experimental, Calculated, Parameter };

struct Quantity {
    std::string name;
    std::string unit;
    std::string meaning;      // long label shown on axes when not empty
    Kind kind = Kind::Experimental;
    std::string uncertainty;  // expression of the standard uncertainty; may be empty
    int digits = 4;           // significant digits shown
    std::string label() const;  // "name (unit)"
};

struct Page {
    Page() = default;
    explicit Page(std::string n) : name(std::move(n)) {}

    std::string name;
    std::string comment;
    std::map<std::string, Column> columns;   // experimental quantities
    std::map<std::string, double> params;    // experimental parameters
    // Results of Document::recompute() — not saved.
    std::map<std::string, Value> calc;
    std::map<std::string, Value> u;          // standard uncertainties
    std::map<std::string, std::string> errors;  // quantity -> message

    size_t rows() const;
    bool has(const std::string& name) const;
    // Column of rows() values (a scalar is repeated). Empty when unknown.
    Column column(const std::string& name) const;
    Value value(const std::string& name) const;   // throws ExprError when unknown
    Column uncertainty(const std::string& name) const;  // empty when undefined
};

class Document {
public:
    Document();

    std::vector<Quantity> quantities;  // calculated ones are rebuilt from the memo
    std::vector<Page> pages;
    std::string memo;
    std::string comment;
    std::string modelText;             // last model, saved with the file
    bool degrees = false;
    bool modified = false;
    std::vector<std::string> memoErrors;   // "line N: message"

    Quantity* find(const std::string& name);
    const Quantity* find(const std::string& name) const;
    std::vector<std::string> names(Kind k) const;
    // Experimental and calculated quantities that are columns on `page`.
    std::vector<std::string> columnNames(const Page& page) const;
    std::vector<std::string> allNames() const;

    // Editing. Names are validated; errors throw ExprError.
    void addQuantity(const Quantity& q);
    void removeQuantity(const std::string& name);
    void renameQuantity(const std::string& from, const std::string& to);
    Page& addPage(const std::string& name = "");
    void removePage(size_t index);
    void resize(Page& page, size_t rows);
    void setCell(Page& page, const std::string& name, size_t row, double v);
    void deleteRows(Page& page, const std::vector<size_t>& rows);
    void sortBy(Page& page, const std::string& name);
    // Replaces the measurements of a page; missing quantities are created.
    void setColumns(Page& page, const std::vector<std::string>& names,
                    const std::vector<Column>& data,
                    const std::vector<std::string>& units = {});

    // Evaluates the memo and the uncertainties on every page.
    void recompute();
    // Everything known on a page, for evaluating a model or a one-off expression.
    Context context(const Page& page) const;

private:
    void recomputePage(Page& page, bool firstPage);
};

// "9,81 ± 0,12": the uncertainty is rounded up to `digitsU` significant digits
// and the value to the same decimal place.
std::string formatWithUncertainty(double value, double u, int digitsU = 2);
// Number with `digits` significant digits; empty string for NaN.
std::string formatNumber(double v, int digits = 4);
// Accepts "3,14", "1.5e-3" and SI suffixes (12.5µ, 4.7k, 100n). NaN when invalid.
double parseNumber(const std::string& text);

} // namespace exao
