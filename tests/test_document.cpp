// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Document.h"
#include "check.h"

using namespace exao;

int main() {
    Document doc;
    Quantity t; t.name = "t"; t.unit = "s";
    Quantity x; x.name = "x"; x.unit = "m";
    doc.addQuantity(t);
    doc.addQuantity(x);
    CHECK_THROWS(doc.addQuantity(t));                 // duplicate
    Quantity bad; bad.name = "2x";
    CHECK_THROWS(doc.addQuantity(bad));
    Page& p = doc.pages[0];
    for (int i = 0; i < 6; ++i) {
        doc.setCell(p, "t", i, i * 0.5);
        doc.setCell(p, "x", i, 4.9 * (i * 0.5) * (i * 0.5));
    }
    CHECK(p.rows() == 6);

    // memo: comments, unit after the underscore, a constant, order of lines
    doc.memo = "' chute libre\n"
               "v=diff(x,t)_m/s\n"
               "g=9.81_m/s2\n"
               "Ec=0.5*2*v^2_J\n"
               "vmax=max(v)\n";
    doc.recompute();
    CHECK(doc.memoErrors.empty());
    CHECK(doc.find("v") && doc.find("v")->kind == Kind::Calculated);
    CHECK(doc.find("v")->unit == "m/s");
    CHECK(doc.find("Ec")->unit == "J");
    CHECK_NEAR(p.column("v")[2], 9.8, 1e-9);
    CHECK(p.value("g").scalar);
    CHECK_NEAR(p.value("g").s, 9.81, 0);
    CHECK_NEAR(p.column("Ec")[2], 9.8 * 9.8, 1e-6);
    CHECK_NEAR(p.value("vmax").s, 24.5, 1e-9);
    // a scalar result is not listed among the columns
    auto cols = doc.columnNames(p);
    CHECK(cols.size() == 4);                          // t x v Ec

    // errors are reported with their line, the other lines still work
    doc.memo = "a=2*x\nb=inconnu+1\nc=(1+\nd=a+1\n";
    doc.recompute();
    CHECK(doc.memoErrors.size() == 2);
    CHECK(p.has("a") && p.has("d") && !p.has("b"));
    CHECK_NEAR(p.column("d")[1], 2 * 4.9 * 0.25 + 1, 1e-12);
    CHECK(p.errors.count("b"));

    // a calculated name cannot shadow a measured one
    doc.memo = "x=2*t\n";
    doc.recompute();
    CHECK(doc.memoErrors.size() == 1);
    CHECK(doc.find("x")->kind == Kind::Experimental);

    // Euler's method, as written in class
    Document eu;
    Quantity te; te.name = "t"; te.unit = "s";
    eu.addQuantity(te);
    for (int i = 0; i <= 100; ++i) eu.setCell(eu.pages[0], "t", i, i * 0.01);
    eu.memo = "g=-9.81\n"
              "dt=t[1]-t[0]\n"
              "y[0]=0_m\n"
              "v[0]=5_m/s\n"
              "v[i]=v[i-1]+g*dt\n"
              "y[i]=y[i-1]+v[i-1]*dt\n"
              "yth=5*t+g*t*t/2\n";
    eu.recompute();
    CHECK(eu.memoErrors.empty());
    for (auto& e : eu.memoErrors) std::printf("  %s\n", e.c_str());
    Column v = eu.pages[0].column("v"), y = eu.pages[0].column("y"), yth = eu.pages[0].column("yth");
    CHECK(v.size() == 101);
    CHECK_NEAR(v[0], 5, 0);
    CHECK_NEAR(v[100], 5 - 9.81, 1e-9);               // exact for a constant acceleration
    CHECK_NEAR(y[0], 0, 0);
    CHECK_NEAR(y[100], yth[100], 0.06);               // first-order method
    CHECK(eu.find("y")->unit == "m");

    // uncertainties: entered, then propagated
    Document ud;
    Quantity U; U.name = "U"; U.unit = "V"; U.uncertainty = "0.1";
    Quantity I; I.name = "I"; I.unit = "A"; I.uncertainty = "0.01*I";
    ud.addQuantity(U);
    ud.addQuantity(I);
    ud.setCell(ud.pages[0], "U", 0, 10);
    ud.setCell(ud.pages[0], "I", 0, 2);
    ud.memo = "R=U/I_Ω\nP=U*I_W\n";
    ud.recompute();
    Page& up = ud.pages[0];
    CHECK_NEAR(up.uncertainty("U")[0], 0.1, 1e-12);
    CHECK_NEAR(up.uncertainty("I")[0], 0.02, 1e-12);
    // u(R)/R = sqrt((0.1/10)² + (0.02/2)²)
    CHECK_NEAR(up.uncertainty("R")[0], 5 * std::sqrt(2e-4), 1e-6);
    CHECK_NEAR(up.uncertainty("P")[0], 20 * std::sqrt(2e-4), 1e-6);
    CHECK(up.uncertainty("nope").empty());

    // parameters and pages
    Quantity m; m.name = "m"; m.unit = "kg"; m.kind = Kind::Parameter;
    doc.memo = "p=m*x\n";
    doc.addQuantity(m);
    doc.pages[0].params["m"] = 2;
    Page& p2 = doc.addPage();
    doc.pages[1].params["m"] = 3;
    doc.setCell(doc.pages[1], "t", 0, 0);
    doc.setCell(doc.pages[1], "x", 0, 10);
    doc.recompute();
    CHECK_NEAR(doc.pages[0].column("p")[2], 2 * 4.9, 1e-12);
    CHECK_NEAR(doc.pages[1].column("p")[0], 30, 1e-12);
    (void)p2;

    // editing
    doc.sortBy(doc.pages[0], "x");
    doc.deleteRows(doc.pages[0], {0, 1});
    CHECK(doc.pages[0].rows() == 4);
    CHECK_NEAR(doc.pages[0].columns["t"][0], 1.0, 0);
    doc.renameQuantity("x", "z");
    CHECK(doc.find("z") && !doc.find("x"));
    CHECK_THROWS(doc.renameQuantity("z", "t"));
    doc.removeQuantity("z");
    CHECK(!doc.pages[0].columns.count("z"));
    doc.removePage(1);
    CHECK(doc.pages.size() == 1);

    // formatting
    CHECK(formatWithUncertainty(9.8123, 0.1234) == "9.81 ± 0.13");
    CHECK(formatWithUncertainty(1234.5, 12) == "1234 ± 12" || formatWithUncertainty(1234.5, 12) == "1235 ± 12");
    CHECK(formatWithUncertainty(0.001234, 0.000011) == "0.001234 ± 0.000011");
    CHECK(formatNumber(3.14159, 3) == "3.14");
    CHECK(formatNumber(std::nan(""), 3).empty());
    CHECK_NEAR(parseNumber("3,14"), 3.14, 1e-12);
    CHECK_NEAR(parseNumber("12.5µ"), 12.5e-6, 1e-18);
    CHECK_NEAR(parseNumber("4.7k"), 4700, 1e-9);
    CHECK(std::isnan(parseNumber("abc")));
    return report("document");
}
