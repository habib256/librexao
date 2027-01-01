// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Curve fitting ("modélisation"): a function or a differential equation is
// adjusted to the measurements by Levenberg-Marquardt least squares.
//
// A model is written as on the blackboard:
//     y(x) = a*x + b
//     u(t) = E*(1 - exp(-t/tau))
// or, for a differential equation of order 1 or 2 (derivative with respect
// to the abscissa):
//     y' = -y/tau
//     x'' = -w0^2*x - 2*lam*x'
// Names that are not quantities of the document are the parameters to adjust.
// A differential equation adds its initial conditions as parameters, named
// <y>0 and <y>p0.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "Analysis.h"
#include "Expr.h"

namespace exao {

struct FitParam {
    std::string name;
    double value = 1.0;
    bool fixed = false;
    double u = 0.0;      // standard uncertainty
    double ci95 = 0.0;   // half-width of the Student 95 % confidence interval
};

struct FitResult {
    std::vector<FitParam> params;
    Column x, y, yModel, residuals;   // points actually used
    int n = 0;
    double sigma = 0;        // residual standard deviation
    double r2 = 0;           // coefficient of determination
    double relError = 0;     // rms(residuals) / rms(y), in percent
    double chi2Reduced = 0;  // NaN when no uncertainty was given
    bool converged = false;
    std::vector<std::string> warnings;
};

struct PredefinedModel { const char* name; const char* pattern; const char* help; };
// Patterns use {x} and {y} for the names of the plotted quantities.
const std::vector<PredefinedModel>& predefinedModels();
std::string instantiate(const std::string& pattern, const std::string& x, const std::string& y);

class Model {
public:
    // `known`: names of the document's quantities (never adjusted).
    Model(const std::string& text, const std::vector<std::string>& known);

    int order() const { return order_; }            // 0: function, 1 or 2: ODE
    const std::string& yName() const { return y_; }
    const std::string& xName() const { return x_; }
    // A differential equation takes its abscissa from the graph.
    void setAbscissa(const std::string& x);
    const std::vector<std::string>& paramNames() const { return params_; }

    // Model values at x. `base` supplies the document's scalars (parameters,
    // constants); `params` the adjusted ones.
    Column compute(const Column& x, const std::map<std::string, double>& params,
                   const Context& base) const;
    // Plausible starting values from the data.
    std::map<std::string, double> guess(const Column& x, const Column& y) const;
    // ux / uy: standard uncertainties, may be empty. `start` gives values and
    // fixed flags; parameters missing from it start from guess().
    FitResult fit(const Column& x, const Column& y, const Column& ux, const Column& uy,
                  const std::vector<FitParam>& start, const Context& base) const;

private:
    std::string text_, x_, y_;
    int order_ = 0;
    Expr expr_;
    std::vector<std::string> known_, params_;
    void findParams();
};

} // namespace exao
