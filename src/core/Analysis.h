// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Numerical processing: derivative, integral, smoothing, Fourier, statistics.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace exao {

using Column = std::vector<double>;

// dy/dx by local polynomial smoothing: a polynomial of degree `order` (1..3)
// is fitted on `points` samples (3..9, made odd) around each sample and its
// derivative is taken there. order 2 on 3 points is the usual centred
// difference, and stays exact at both ends for a parabola.
Column derivative(const Column& y, const Column& x, int order = 2, int points = 3);
Column secondDerivative(const Column& y, const Column& x, int points = 5);
// Running integral of y dx (trapezoids), zero at the first point.
Column integral(const Column& y, const Column& x);
// Centred moving average over `width` points (made odd).
Column smooth(const Column& y, int width = 5);
// y[i-n]; missing cells are NaN.
Column shift(const Column& y, int n);

enum class Window { Rectangular, Hann, Hamming, Blackman, FlatTop };
const char* windowName(Window w);

struct Spectrum {
    Column freq;       // inverse of the abscissa unit (Hz for seconds)
    Column amplitude;  // a sine of amplitude A gives a peak of height A
    Column phase;      // radians, cosine convention: a*cos(2*pi*f*t + phase)
};
// Amplitude spectrum of y(t). Resampled to a constant step when needed.
// Throws std::invalid_argument when there are fewer than 4 points.
Spectrum spectrum(const Column& t, const Column& y, Window w = Window::Hann,
                  bool removeMean = false);
// The `count` highest peaks (DC excluded), refined by parabolic interpolation.
std::vector<std::pair<double, double>> peaks(const Spectrum& s, int count = 5,
                                             double relThreshold = 0.02);
// Frequency of a periodic signal from rising crossings of its mid level
// (as a digital oscilloscope does). NaN when fewer than two crossings.
double signalFrequency(const Column& y, const Column& t);

struct Stats {
    int n = 0;
    double mean = 0, stddev = 0, stdUncertainty = 0;  // type A: s/sqrt(n)
    double median = 0, min = 0, max = 0, q1 = 0, q3 = 0;
    double ci95 = 0;  // half-width of the 95 % confidence interval of the mean
};
Stats statistics(const Column& v);

struct Histogram {
    Column edges;   // classes+1 values
    Column counts;  // classes values
};
// classes <= 0: class width is half the standard deviation.
Histogram histogram(const Column& v, int classes = 0);

// Least-squares polynomial fit of degree `deg`; coefficients low order first.
// Returns an empty vector when the system is singular.
Column polyfit(const Column& x, const Column& y, int deg);
// Solves A x = b in place (Gaussian elimination, partial pivoting).
// A is n*n row-major. Returns false when singular.
bool solveLinear(std::vector<double>& A, std::vector<double>& b, int n);
// Inverts a symmetric positive matrix (n*n row-major). False when singular.
bool invertMatrix(std::vector<double>& A, int n);

// Complex FFT of any length (radix-2, Bluestein otherwise). In place.
void fft(std::vector<double>& re, std::vector<double>& im, bool inverse = false);

// Student t quantile at 97.5 % (two-sided 95 %) for `dof` degrees of freedom.
double studentT975(int dof);
double erfApprox(double x);

} // namespace exao
