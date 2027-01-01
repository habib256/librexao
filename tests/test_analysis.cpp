// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Analysis.h"
#include "check.h"

using namespace exao;

int main() {
    const double pi = 3.14159265358979323846;
    // derivative: exact on a parabola with a non-uniform step
    Column x = {0, 0.1, 0.25, 0.5, 0.8, 1.0, 1.5}, y;
    for (double v : x) y.push_back(3 * v * v - 2 * v + 1);
    Column d = derivative(y, x);
    for (size_t i = 0; i < x.size(); ++i) CHECK_NEAR(d[i], 6 * x[i] - 2, 1e-9);
    Column d2 = secondDerivative(y, x, 5);
    for (size_t i = 0; i < x.size(); ++i) CHECK_NEAR(d2[i], 6, 1e-7);
    // smoothing derivative on noisy-free line, 5 points, order 1
    Column lin;
    for (double v : x) lin.push_back(4 * v + 1);
    for (double v : derivative(lin, x, 1, 5)) CHECK_NEAR(v, 4, 1e-9);
    CHECK(derivative(Column{1}, Column{1}).size() == 1);
    CHECK_NEAR(derivative(Column{1, 3}, Column{0, 1})[0], 2, 1e-12);

    // integral of 2x is x²
    Column two;
    for (double v : x) two.push_back(2 * v);
    Column I = integral(two, x);
    CHECK_NEAR(I.back(), 2.25, 1e-12);
    CHECK_NEAR(I.front(), 0, 0);

    // smoothing keeps a constant and a straight line
    Column c(10, 5.0);
    for (double v : smooth(c, 5)) CHECK_NEAR(v, 5, 1e-12);
    Column ramp;
    for (int i = 0; i < 10; ++i) ramp.push_back(i);
    Column sr = smooth(ramp, 5);
    for (int i = 0; i < 10; ++i) CHECK_NEAR(sr[i], i, 1e-12);
    Column sh = shift(ramp, 2);
    CHECK(std::isnan(sh[0]) && std::isnan(sh[1]));
    CHECK_NEAR(sh[2], 0, 0);

    // FFT: round trip for a power of two and for an odd length (Bluestein)
    for (size_t n : {16u, 15u, 100u, 7u}) {
        std::vector<double> re(n), im(n, 0.0), re0;
        for (size_t i = 0; i < n; ++i) re[i] = std::sin(0.7 * i) + 0.3 * i;
        re0 = re;
        fft(re, im, false);
        // compare with the direct sum at one frequency
        double sr1 = 0, si1 = 0;
        for (size_t i = 0; i < n; ++i) {
            sr1 += re0[i] * std::cos(2 * pi * 3 * i / n);
            si1 -= re0[i] * std::sin(2 * pi * 3 * i / n);
        }
        CHECK_NEAR(re[3 % n], sr1, 1e-8);
        CHECK_NEAR(im[3 % n], si1, 1e-8);
        fft(re, im, true);
        for (size_t i = 0; i < n; ++i) CHECK_NEAR(re[i], re0[i], 1e-9);
    }

    // spectrum: a sine of amplitude 2 at 50 Hz plus an offset of 1
    Column t, s;
    for (int i = 0; i < 1000; ++i) {
        t.push_back(i * 1e-3);
        s.push_back(1 + 2 * std::sin(2 * pi * 50 * t.back()) + 0.5 * std::cos(2 * pi * 120 * t.back()));
    }
    for (Window w : {Window::Rectangular, Window::Hann, Window::Hamming, Window::Blackman, Window::FlatTop}) {
        Spectrum sp = spectrum(t, s, w);
        auto pk = peaks(sp, 2);
        CHECK(pk.size() == 2);
        CHECK_NEAR(pk[0].first, 50, 0.2);
        CHECK_NEAR(pk[0].second, 2, 0.05);
        CHECK_NEAR(pk[1].first, 120, 0.2);
        CHECK_NEAR(pk[1].second, 0.5, 0.03);
        CHECK_NEAR(sp.amplitude[0], 1, 0.02);
    }
    // phase, cosine convention: 2 sin(wt) = 2 cos(wt - pi/2)
    Spectrum rect = spectrum(t, s, Window::Rectangular);
    CHECK_NEAR(rect.phase[50], -pi / 2, 1e-6);
    CHECK_NEAR(rect.phase[120], 0, 1e-6);
    CHECK_THROWS(spectrum(Column{0, 1}, Column{0, 1}));
    CHECK_NEAR(signalFrequency(s, t), 50, 0.5);

    // statistics
    Stats st = statistics(Column{2, 4, 4, 4, 5, 5, 7, 9});
    CHECK(st.n == 8);
    CHECK_NEAR(st.mean, 5, 1e-12);
    CHECK_NEAR(st.stddev, 2.138089935, 1e-8);
    CHECK_NEAR(st.stdUncertainty, 2.138089935 / std::sqrt(8.0), 1e-8);
    CHECK_NEAR(st.median, 4.5, 1e-12);
    CHECK_NEAR(st.ci95, 2.365 * 2.138089935 / std::sqrt(8.0), 1e-6);
    CHECK(statistics(Column{}).n == 0);
    Histogram h = histogram(Column{1, 1, 2, 3, 3, 3, 10}, 3);
    CHECK(h.counts.size() == 3 && h.edges.size() == 4);
    CHECK_NEAR(h.counts[0], 6, 0);
    CHECK_NEAR(h.counts[2], 1, 0);
    CHECK_NEAR(studentT975(1), 12.706, 1e-3);
    CHECK_NEAR(studentT975(60), 2.000, 2e-3);
    CHECK_NEAR(studentT975(1000), 1.962, 2e-3);

    // linear algebra
    Column pf = polyfit(Column{0, 1, 2, 3}, Column{1, 3, 5, 7}, 1);
    CHECK_NEAR(pf[0], 1, 1e-12);
    CHECK_NEAR(pf[1], 2, 1e-12);
    CHECK(polyfit(Column{1, 1, 1}, Column{1, 2, 3}, 1).empty());   // singular
    return report("analysis");
}
