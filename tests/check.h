// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Minimal test helpers: no framework, one executable per subject.
#pragma once

#include <cmath>
#include <cstdio>
#include <string>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                        \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                    \
    do {                                                                         \
        ++g_checks;                                                              \
        double va_ = (a), vb_ = (b);                                             \
        if (!(std::fabs(va_ - vb_) <= (tol))) {                                  \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s = %.12g, expected %.12g (tol %g)\n",     \
                        __FILE__, __LINE__, #a, va_, vb_, (double)(tol));        \
        }                                                                        \
    } while (0)

#define CHECK_THROWS(expr)                                                       \
    do {                                                                         \
        ++g_checks;                                                              \
        bool thrown_ = false;                                                    \
        try { (void)(expr); } catch (const std::exception&) { thrown_ = true; }  \
        if (!thrown_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s did not throw\n", __FILE__, __LINE__, #expr); \
        }                                                                        \
    } while (0)

static int report(const char* name) {
    std::printf("%s: %d checks, %d failure(s)\n", name, g_checks, g_failures);
    return g_failures ? 1 : 0;
}
