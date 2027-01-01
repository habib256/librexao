// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Fit.h"
#include "check.h"

using namespace exao;

static const FitParam* param(const FitResult& r, const std::string& n) {
    for (auto& p : r.params) if (p.name == n) return &p;
    return nullptr;
}

int main() {
    const double pi = 3.14159265358979323846;
    Context base;
    // reproducible pseudo-noise
    unsigned seed = 12345;
    auto noise = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return ((seed >> 8) & 0xFFFF) / 65535.0 - 0.5;
    };

    // straight line, exact data: the parameters are found, u is ~0
    {
        Column x, y;
        for (int i = 0; i < 10; ++i) { x.push_back(i); y.push_back(2.5 * i - 1); }
        Model m("y(x) = a*x + b", {"x", "y"});
        CHECK(m.order() == 0 && m.paramNames().size() == 2);
        FitResult r = m.fit(x, y, {}, {}, {}, base);
        CHECK_NEAR(param(r, "a")->value, 2.5, 1e-9);
        CHECK_NEAR(param(r, "b")->value, -1, 1e-9);
        CHECK_NEAR(r.r2, 1, 1e-12);
        CHECK(r.converged);
    }
    // straight line with noise: compare with the closed-form regression
    {
        Column x, y;
        for (int i = 0; i < 20; ++i) { x.push_back(i); y.push_back(3 * i + 2 + noise()); }
        Model m("y(x)=a*x+b", {"x", "y"});
        FitResult r = m.fit(x, y, {}, {}, {}, base);
        double sx = 0, sy = 0, sxx = 0, sxy = 0, n = 20;
        for (int i = 0; i < 20; ++i) { sx += x[i]; sy += y[i]; sxx += x[i] * x[i]; sxy += x[i] * y[i]; }
        double a = (n * sxy - sx * sy) / (n * sxx - sx * sx), b = (sy - a * sx) / n;
        double sse = 0;
        for (int i = 0; i < 20; ++i) sse += (y[i] - a * x[i] - b) * (y[i] - a * x[i] - b);
        double ua = std::sqrt(sse / (n - 2) / (sxx - sx * sx / n));
        CHECK_NEAR(param(r, "a")->value, a, 1e-8);
        CHECK_NEAR(param(r, "b")->value, b, 1e-7);
        CHECK_NEAR(param(r, "a")->u, ua, 1e-6);
        CHECK_NEAR(param(r, "a")->ci95, ua * 2.101, 1e-4);   // Student, 18 degrees of freedom
        CHECK(std::isnan(r.chi2Reduced));
    }
    // fixed parameter
    {
        Column x = {1, 2, 3, 4}, y = {2.1, 3.9, 6.2, 7.8};
        Model m("y(x)=a*x+b", {"x", "y"});
        FitParam fb; fb.name = "b"; fb.value = 0; fb.fixed = true;
        FitResult r = m.fit(x, y, {}, {}, {fb}, base);
        CHECK_NEAR(param(r, "b")->value, 0, 0);
        CHECK(param(r, "b")->fixed);
        CHECK_NEAR(param(r, "a")->value, (2.1 + 7.8 + 18.6 + 31.2) / 30.0, 1e-9);
    }
    // capacitor charge, from the automatic starting values
    {
        Column t, u;
        for (int i = 0; i < 60; ++i) { t.push_back(i * 0.1); u.push_back(5 * (1 - std::exp(-t.back() / 1.3)) + 0.02 * noise()); }
        Model m(instantiate(predefinedModels()[7].pattern, "t", "u"), {"t", "u"});
        FitResult r = m.fit(t, u, {}, {}, {}, base);
        CHECK_NEAR(param(r, "tau")->value, 1.3, 0.02);
        CHECK_NEAR(param(r, "A")->value, 5, 0.03);
        CHECK(r.relError < 1);
    }
    // damped sine: frequency guessed from the spectrum
    {
        Column t, y;
        for (int i = 0; i < 400; ++i) {
            t.push_back(i * 0.005);
            y.push_back(3 * std::exp(-t.back() / 0.8) * std::sin(2 * pi * 4.2 * t.back() + 0.6) + 0.5 + 0.01 * noise());
        }
        Model m("y(t) = A*exp(-t/tau)*sin(2*pi*f*t + phi) + B", {"t", "y"});
        FitResult r = m.fit(t, y, {}, {}, {}, base);
        CHECK_NEAR(param(r, "f")->value, 4.2, 0.01);
        CHECK_NEAR(param(r, "tau")->value, 0.8, 0.02);
        CHECK_NEAR(std::fabs(param(r, "A")->value), 3, 0.05);
        CHECK_NEAR(param(r, "B")->value, 0.5, 0.01);
    }
    // weighted fit: chi2 close to 1 when the uncertainties are right
    {
        Column x, y, uy;
        for (int i = 0; i < 200; ++i) {
            x.push_back(i * 0.1);
            // sum of 12 uniform numbers: standard deviation 1
            double g = 0;
            for (int k = 0; k < 12; ++k) g += noise();
            y.push_back(1.5 * x.back() + 4 + 0.3 * g);
            uy.push_back(0.3);
        }
        Model m("y(x)=a*x+b", {"x", "y"});
        FitResult r = m.fit(x, y, {}, uy, {}, base);
        CHECK_NEAR(param(r, "a")->value, 1.5, 0.02);
        CHECK(r.chi2Reduced > 0.7 && r.chi2Reduced < 1.4);
        // uncertainty of the slope for a weighted line: sigma / sqrt(Sxx)
        double mx = 9.95, sxx = 0;
        for (double v : x) sxx += (v - mx) * (v - mx);
        CHECK_NEAR(param(r, "a")->u, 0.3 / std::sqrt(sxx), 1e-5);
        // uncertainty on x as well: larger effective variance, smaller chi2
        Column ux(200, 0.2);
        FitResult r2 = m.fit(x, y, ux, uy, {}, base);
        CHECK(r2.chi2Reduced < r.chi2Reduced);
        CHECK_NEAR(param(r2, "a")->value, 1.5, 0.02);
    }
    // first-order differential equation
    {
        Column t, u;
        for (int i = 0; i < 50; ++i) { t.push_back(i * 0.1); u.push_back(6 - 4 * std::exp(-t.back() / 0.9)); }
        Model m("u' = (E - u)/tau", {"t", "u"});
        m.setAbscissa("t");
        CHECK(m.order() == 1);
        CHECK(m.paramNames().size() == 3);            // E, tau, u0
        FitParam e; e.name = "E"; e.value = 5;
        FitParam tau; tau.name = "tau"; tau.value = 1;
        FitResult r = m.fit(t, u, {}, {}, {e, tau}, base);
        CHECK_NEAR(param(r, "E")->value, 6, 1e-3);
        CHECK_NEAR(param(r, "tau")->value, 0.9, 1e-3);
        CHECK_NEAR(param(r, "u0")->value, 2, 1e-3);
    }
    // second-order: damped oscillator
    {
        Column t, x;
        double w0 = 6, lam = 0.4, w = std::sqrt(w0 * w0 - lam * lam);
        for (int i = 0; i < 300; ++i) {
            t.push_back(i * 0.01);
            x.push_back(2 * std::exp(-lam * t.back()) * std::cos(w * t.back()));
        }
        Model m("x'' = -w0^2*x - 2*lam*x'", {"t", "x"});
        m.setAbscissa("t");
        CHECK(m.order() == 2);
        FitParam pw; pw.name = "w0"; pw.value = 5.5;
        FitParam pl; pl.name = "lam"; pl.value = 0.2;
        FitResult r = m.fit(t, x, {}, {}, {pw, pl}, base);
        CHECK_NEAR(std::fabs(param(r, "w0")->value), 6, 1e-3);
        CHECK_NEAR(param(r, "lam")->value, 0.4, 1e-3);
        CHECK_NEAR(param(r, "x0")->value, 2, 1e-3);
    }
    // document scalars are usable and are not adjusted
    {
        Context b2;
        b2.vars["R"] = Value(1000.0);
        Model m("u(t) = E*exp(-t/(R*C))", {"t", "u", "R"});
        CHECK(m.paramNames().size() == 2);
        Column t, u;
        for (int i = 0; i < 40; ++i) { t.push_back(i * 1e-4); u.push_back(5 * std::exp(-t.back() / (1000 * 2.2e-6))); }
        FitParam c; c.name = "C"; c.value = 1e-6;
        FitParam e; e.name = "E"; e.value = 4;
        FitResult r = m.fit(t, u, {}, {}, {c, e}, b2);
        CHECK_NEAR(param(r, "C")->value, 2.2e-6, 1e-9);
    }
    // errors
    CHECK_THROWS(Model("a*x+b", {}));
    CHECK_THROWS(Model("y(x) = a*(", {}));
    CHECK_THROWS(Model("y''' = 1", {}));
    CHECK_THROWS(Model("y(x) = moy(x)", {"x"}));
    {
        Model m("y(x)=a*x+b", {"x", "y"});
        CHECK_THROWS(m.fit(Column{1, 2}, Column{1, 2}, {}, {}, {}, base));   // not enough points
    }
    for (auto& pm : predefinedModels())    // every predefined model parses
        Model(instantiate(pm.pattern, "t", "u"), {"t", "u"});
    return report("fit");
}
