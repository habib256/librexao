// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Analysis.h"
#include "Expr.h"
#include "check.h"

using namespace exao;

static double num(const std::string& s, const Context& ctx = {}) { return evaluate(s, ctx).at(0); }

int main() {
    // arithmetic and precedence
    CHECK_NEAR(num("1+2*3"), 7, 0);
    CHECK_NEAR(num("(1+2)*3"), 9, 0);
    CHECK_NEAR(num("2^3^2"), 512, 0);        // right associative
    CHECK_NEAR(num("-2^2"), -4, 0);          // power binds tighter than the sign
    CHECK_NEAR(num("2^-1"), 0.5, 0);
    CHECK_NEAR(num("10/4"), 2.5, 0);
    CHECK_NEAR(num("3,5+1"), 4.5, 0);        // decimal comma
    CHECK_NEAR(num("1.5e3"), 1500, 0);
    CHECK_NEAR(num("2E-2"), 0.02, 1e-15);
    CHECK_NEAR(num("3²"), 9, 0);
    CHECK_NEAR(num("2×3"), 6, 0);
    CHECK(std::isnan(num("1/0")));

    // functions: case-insensitive names, degrees
    CHECK_NEAR(num("SIN(pi/2)"), 1, 1e-12);
    CHECK_NEAR(num("Sqrt(16)+sqr(3)"), 13, 0);
    CHECK_NEAR(num("ln(e)"), 1, 1e-12);
    CHECK_NEAR(num("log(1000)"), 3, 1e-12);
    CHECK_NEAR(num("atan2(1,1)"), 0.7853981633974483, 1e-12);
    CHECK_THROWS(num("max(2,3)"));           // max() takes one column
    Context deg; deg.degrees = true;
    CHECK_NEAR(num("sin(30)", deg), 0.5, 1e-12);
    CHECK_NEAR(num("asin(0.5)", deg), 30, 1e-9);
    CHECK_NEAR(num("sinc(0)"), 1, 0);
    CHECK_NEAR(num("bessel(0,0)"), 1, 1e-9);
    CHECK_NEAR(num("bessel(1,1)"), 0.4400505857, 1e-6);

    // comparisons and conditions
    CHECK_NEAR(num("if(2<3,10,20)"), 10, 0);
    CHECK_NEAR(num("si(2>=3,10,20)"), 20, 0);
    CHECK_NEAR(num("if(1<2 and 2<3,1,0)"), 1, 0);
    CHECK_NEAR(num("if(1>2 OR 2<3,1,0)"), 1, 0);
    CHECK_NEAR(num("if(1=1 xor 2=2,1,0)"), 0, 0);
    CHECK_NEAR(num("if(1<>2,1,0)"), 1, 0);
    // the comma separates arguments inside a call, it is not a decimal mark
    CHECK_NEAR(num("if(1,2,3)"), 2, 0);

    // variables, columns, broadcasting
    Context ctx;
    ctx.vars["t"] = Value(Column{0, 1, 2, 3, 4});
    ctx.vars["x"] = Value(Column{0, 1, 4, 9, 16});
    ctx.vars["m"] = Value(2.0);
    ctx.vars["i"] = Value(Column{10, 20, 30, 40, 50});   // an intensity named i
    Value v = evaluate("m*x+1", ctx);
    CHECK(!v.scalar && v.v.size() == 5);
    CHECK_NEAR(v.v[3], 19, 0);
    CHECK_NEAR(evaluate("moy(x)", ctx).s, 6, 1e-12);
    CHECK_NEAR(evaluate("max(x)-min(x)", ctx).s, 16, 0);
    CHECK_NEAR(evaluate("somme(t)", ctx).s, 10, 0);
    CHECK_NEAR(evaluate("posmax(x,t)", ctx).s, 4, 0);
    CHECK_NEAR(evaluate("pente(t,x)", ctx).s, 4, 1e-9);

    // derivative of t² is 2t, exact for a parabola, ends included
    Value d = evaluate("diff(x,t)", ctx);
    for (int k = 0; k < 5; ++k) CHECK_NEAR(d.v[k], 2.0 * k, 1e-9);
    Value prim = evaluate("intg(t,t)", ctx);
    CHECK_NEAR(prim.v[4], 8, 1e-12);

    // indexing: i is the row inside brackets, the quantity outside
    Value ix = evaluate("x[i+1]-x[i]", ctx);
    CHECK_NEAR(ix.v[0], 1, 0);
    CHECK_NEAR(ix.v[3], 7, 0);
    CHECK(std::isnan(ix.v[4]));              // no row after the last one
    CHECK_NEAR(evaluate("x[0]+i", ctx).v[1], 20, 0);
    CHECK_NEAR(evaluate("t[1]-t[0]", ctx).at(2), 1, 0);

    // row evaluation
    Expr e("x[i-1]+m");
    CHECK_NEAR(e.evalRow(ctx, 2), 3, 0);
    CHECK(std::isnan(e.evalRow(ctx, 0)));
    CHECK_THROWS(Expr("diff(x,t)").evalRow(ctx, 1));

    // names and calls
    Expr n("a*sin(w*t)+x'");
    CHECK(n.names().count("a") && n.names().count("w") && n.names().count("t"));
    CHECK(n.names().count("x'"));
    CHECK(!n.names().count("sin"));
    CHECK(n.calls().count("sin"));
    CHECK(Expr("diff(x,t)").usesColumnFunction());
    CHECK(!Expr("2*x").usesColumnFunction());
    CHECK(isValidName("Uc") && isValidName("x2") && isValidName("y'") && isValidName("θ"));
    CHECK(!isValidName("2x") && !isValidName("a_b") && !isValidName("") && !isValidName("x'''"));
    CHECK(sanitizeName("Temp (°C)") == "Temp");
    CHECK(sanitizeName("12") == "g");

    // errors
    CHECK_THROWS(Expr(""));
    CHECK_THROWS(Expr("1+"));
    CHECK_THROWS(Expr("(1+2"));
    CHECK_THROWS(Expr("2 $ 3"));
    CHECK_THROWS(evaluate("inconnu+1", ctx));
    CHECK_THROWS(evaluate("foo(1)", ctx));
    CHECK_THROWS(evaluate("sin(1,2)", ctx));
    Context bad = ctx;
    bad.vars["y"] = Value(Column{1, 2});
    CHECK_THROWS(evaluate("x+y", bad));
    return report("expr");
}
