// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Analysis.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace exao {

namespace {
const double kNaN = std::numeric_limits<double>::quiet_NaN();
const double kPi = 3.14159265358979323846;

Column finite(const Column& v) {
    Column r;
    r.reserve(v.size());
    for (double x : v) if (std::isfinite(x)) r.push_back(x);
    return r;
}

double percentile(const Column& sorted, double p) {
    if (sorted.empty()) return kNaN;
    double pos = p * (sorted.size() - 1);
    size_t lo = (size_t)std::floor(pos);
    size_t hi = std::min(lo + 1, sorted.size() - 1);
    return sorted[lo] + (pos - lo) * (sorted[hi] - sorted[lo]);
}
} // namespace

bool solveLinear(std::vector<double>& A, std::vector<double>& b, int n) {
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r)
            if (std::fabs(A[r * n + c]) > std::fabs(A[piv * n + c])) piv = r;
        if (std::fabs(A[piv * n + c]) < 1e-300 || !std::isfinite(A[piv * n + c])) return false;
        if (piv != c) {
            for (int k = 0; k < n; ++k) std::swap(A[c * n + k], A[piv * n + k]);
            std::swap(b[c], b[piv]);
        }
        for (int r = c + 1; r < n; ++r) {
            double f = A[r * n + c] / A[c * n + c];
            if (f == 0) continue;
            for (int k = c; k < n; ++k) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int r = n - 1; r >= 0; --r) {
        double s = b[r];
        for (int k = r + 1; k < n; ++k) s -= A[r * n + k] * b[k];
        b[r] = s / A[r * n + r];
    }
    return true;
}

bool invertMatrix(std::vector<double>& A, int n) {
    std::vector<double> inv(n * n, 0.0);
    for (int c = 0; c < n; ++c) {
        std::vector<double> M = A, e(n, 0.0);
        e[c] = 1.0;
        if (!solveLinear(M, e, n)) return false;
        for (int r = 0; r < n; ++r) inv[r * n + c] = e[r];
    }
    A = inv;
    return true;
}

Column polyfit(const Column& x, const Column& y, int deg) {
    int m = deg + 1;
    std::vector<double> A(m * m, 0.0), b(m, 0.0);
    std::vector<double> pw(2 * deg + 1);
    size_t used = 0;
    for (size_t i = 0; i < x.size() && i < y.size(); ++i) {
        if (!std::isfinite(x[i]) || !std::isfinite(y[i])) continue;
        ++used;
        pw[0] = 1.0;
        for (int k = 1; k <= 2 * deg; ++k) pw[k] = pw[k - 1] * x[i];
        for (int r = 0; r < m; ++r) {
            b[r] += pw[r] * y[i];
            for (int c = 0; c < m; ++c) A[r * m + c] += pw[r + c];
        }
    }
    if ((int)used < m || !solveLinear(A, b, m)) return {};
    return b;
}

// Coefficient `which` (1 = slope, 2 = half curvature) of the local polynomial
// around each sample; abscissas are centred and scaled for conditioning.
static Column localPoly(const Column& y, const Column& x, int order, int points, int which) {
    size_t n = y.size();
    if (x.size() != n) throw std::invalid_argument("les deux grandeurs n'ont pas la même taille");
    Column d(n, kNaN);
    if (n < 2) return d;
    points = std::max(3, std::min(points, 9)) | 1;
    if ((size_t)points > n) points = (int)((n % 2) ? n : n - 1);
    if (points < 2) points = 2;
    order = std::max(which, std::min(order, 3));
    if (order >= points) order = points - 1;
    if (order < which) {
        if (which == 1 && n == 2) {
            double s = (y[1] - y[0]) / (x[1] - x[0]);
            d[0] = d[1] = s;
        }
        return d;
    }
    int half = points / 2;
    Column xs(points), ys(points);
    for (size_t i = 0; i < n; ++i) {
        long a = (long)i - half;
        a = std::max(0L, std::min(a, (long)n - points));
        double scale = 0;
        for (int k = 0; k < points; ++k) {
            xs[k] = x[a + k] - x[i];
            ys[k] = y[a + k];
            scale = std::max(scale, std::fabs(xs[k]));
        }
        if (!(scale > 0) || !std::isfinite(scale)) continue;
        for (int k = 0; k < points; ++k) xs[k] /= scale;
        Column c = polyfit(xs, ys, order);
        if (c.empty()) continue;
        d[i] = which == 1 ? c[1] / scale : 2.0 * c[2] / (scale * scale);
    }
    return d;
}

Column derivative(const Column& y, const Column& x, int order, int points) {
    return localPoly(y, x, order, points, 1);
}

Column secondDerivative(const Column& y, const Column& x, int points) {
    return localPoly(y, x, 2, std::max(points, 3), 2);
}

Column integral(const Column& y, const Column& x) {
    if (x.size() != y.size()) throw std::invalid_argument("les deux grandeurs n'ont pas la même taille");
    Column r(y.size(), 0.0);
    double acc = 0;
    for (size_t i = 1; i < y.size(); ++i) {
        double step = 0.5 * (y[i] + y[i - 1]) * (x[i] - x[i - 1]);
        if (std::isfinite(step)) acc += step;
        r[i] = acc;
    }
    return r;
}

Column smooth(const Column& y, int width) {
    size_t n = y.size();
    if (width < 2 || n < 3) return y;
    width |= 1;
    int half = width / 2;
    Column r(n);
    for (size_t i = 0; i < n; ++i) {
        // shrink the window near the ends so that it stays centred
        int h = (int)std::min<size_t>({(size_t)half, i, n - 1 - i});
        double s = 0;
        int cnt = 0;
        for (int k = -h; k <= h; ++k) {
            double v = y[i + k];
            if (std::isfinite(v)) { s += v; ++cnt; }
        }
        r[i] = cnt ? s / cnt : kNaN;
    }
    return r;
}

Column shift(const Column& y, int n) {
    Column r(y.size(), kNaN);
    for (size_t i = 0; i < y.size(); ++i) {
        long j = (long)i - n;
        if (j >= 0 && j < (long)y.size()) r[i] = y[j];
    }
    return r;
}

const char* windowName(Window w) {
    switch (w) {
        case Window::Rectangular: return "Rectangulaire";
        case Window::Hann: return "Hann";
        case Window::Hamming: return "Hamming";
        case Window::Blackman: return "Blackman";
        case Window::FlatTop: return "Sommet plat";
    }
    return "";
}

static double windowValue(Window w, size_t i, size_t n) {
    if (n < 2) return 1.0;
    double a = 2 * kPi * i / (n - 1);
    switch (w) {
        case Window::Rectangular: return 1.0;
        case Window::Hann: return 0.5 - 0.5 * std::cos(a);
        case Window::Hamming: return 0.54 - 0.46 * std::cos(a);
        case Window::Blackman: return 0.42 - 0.5 * std::cos(a) + 0.08 * std::cos(2 * a);
        case Window::FlatTop:
            return 0.21557895 - 0.41663158 * std::cos(a) + 0.277263158 * std::cos(2 * a)
                   - 0.083578947 * std::cos(3 * a) + 0.006947368 * std::cos(4 * a);
    }
    return 1.0;
}

static void fftRadix2(std::vector<double>& re, std::vector<double>& im, bool inverse) {
    size_t n = re.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = 2 * kPi / len * (inverse ? 1 : -1);
        double wr = std::cos(ang), wi = std::sin(ang);
        for (size_t i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (size_t k = 0; k < len / 2; ++k) {
                size_t a = i + k, b = i + k + len / 2;
                double tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr; im[b] = im[a] - ti;
                re[a] += tr; im[a] += ti;
                double nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
    if (inverse)
        for (size_t i = 0; i < n; ++i) { re[i] /= n; im[i] /= n; }
}

void fft(std::vector<double>& re, std::vector<double>& im, bool inverse) {
    size_t n = re.size();
    im.resize(n, 0.0);
    if (n < 2) return;
    if ((n & (n - 1)) == 0) { fftRadix2(re, im, inverse); return; }
    // Bluestein: a DFT of any length as a convolution of power-of-two length.
    size_t m = 1;
    while (m < 2 * n - 1) m <<= 1;
    std::vector<double> wr(n), wi(n);
    for (size_t k = 0; k < n; ++k) {
        // k*k mod 2n keeps the angle accurate for large k
        unsigned long long kk = (unsigned long long)k * k % (2ULL * n);
        double ang = kPi * kk / n * (inverse ? 1 : -1);
        wr[k] = std::cos(ang); wi[k] = std::sin(ang);
    }
    std::vector<double> ar(m, 0.0), ai(m, 0.0), br(m, 0.0), bi(m, 0.0);
    for (size_t k = 0; k < n; ++k) {
        ar[k] = re[k] * wr[k] - im[k] * wi[k];      // x[k] * w[k]
        ai[k] = re[k] * wi[k] + im[k] * wr[k];
    }
    br[0] = wr[0]; bi[0] = -wi[0];                  // conj(w), wrapped around
    for (size_t k = 1; k < n; ++k) {
        br[k] = br[m - k] = wr[k];
        bi[k] = bi[m - k] = -wi[k];
    }
    fftRadix2(ar, ai, false);
    fftRadix2(br, bi, false);
    for (size_t k = 0; k < m; ++k) {
        double r = ar[k] * br[k] - ai[k] * bi[k];
        ai[k] = ar[k] * bi[k] + ai[k] * br[k];
        ar[k] = r;
    }
    fftRadix2(ar, ai, true);
    for (size_t k = 0; k < n; ++k) {
        re[k] = ar[k] * wr[k] - ai[k] * wi[k];      // convolution * w[k]
        im[k] = ar[k] * wi[k] + ai[k] * wr[k];
        if (inverse) { re[k] /= n; im[k] /= n; }
    }
}

Spectrum spectrum(const Column& tIn, const Column& yIn, Window w, bool removeMean) {
    std::vector<std::pair<double, double>> pts;
    for (size_t i = 0; i < tIn.size() && i < yIn.size(); ++i)
        if (std::isfinite(tIn[i]) && std::isfinite(yIn[i])) pts.emplace_back(tIn[i], yIn[i]);
    if (pts.size() < 4) throw std::invalid_argument("Il faut au moins 4 points pour un spectre");
    std::sort(pts.begin(), pts.end());
    size_t n = pts.size();
    double step = (pts.back().first - pts.front().first) / (n - 1);
    if (!(step > 0)) throw std::invalid_argument("L'abscisse doit être croissante");
    Column y(n);
    bool uniform = true;
    for (size_t i = 1; i < n; ++i)
        if (std::fabs((pts[i].first - pts[i - 1].first) - step) > 1e-3 * step) uniform = false;
    if (uniform) {
        for (size_t i = 0; i < n; ++i) y[i] = pts[i].second;
    } else {  // linear interpolation on a regular grid
        size_t j = 0;
        for (size_t i = 0; i < n; ++i) {
            double t = pts.front().first + step * i;
            while (j + 2 < n && pts[j + 1].first < t) ++j;
            double t0 = pts[j].first, t1 = pts[j + 1].first;
            double f = t1 > t0 ? (t - t0) / (t1 - t0) : 0.0;
            f = std::max(0.0, std::min(1.0, f));
            y[i] = pts[j].second + f * (pts[j + 1].second - pts[j].second);
        }
    }
    if (removeMean) {
        double m = std::accumulate(y.begin(), y.end(), 0.0) / n;
        for (double& v : y) v -= m;
    }
    double wsum = 0;
    std::vector<double> re(n), im(n, 0.0);
    for (size_t i = 0; i < n; ++i) {
        double wv = windowValue(w, i, n);
        wsum += wv;
        re[i] = y[i] * wv;
    }
    fft(re, im, false);
    size_t half = n / 2 + 1;
    Spectrum s;
    s.freq.resize(half); s.amplitude.resize(half); s.phase.resize(half);
    double t0 = pts.front().first;
    for (size_t k = 0; k < half; ++k) {
        s.freq[k] = k / (n * step);
        double a = std::hypot(re[k], im[k]) / wsum;
        if (k > 0 && !(n % 2 == 0 && k == n / 2)) a *= 2;
        s.amplitude[k] = a;
        // phase referred to t = 0 rather than to the first sample
        double ph = std::atan2(im[k], re[k]) - 2 * kPi * s.freq[k] * t0;
        s.phase[k] = std::remainder(ph, 2 * kPi);
    }
    return s;
}

std::vector<std::pair<double, double>> peaks(const Spectrum& s, int count, double relThreshold) {
    std::vector<std::pair<double, double>> res;
    const Column& a = s.amplitude;
    if (a.size() < 3) return res;
    double amax = *std::max_element(a.begin() + 1, a.end());
    double df = s.freq[1] - s.freq[0];
    for (size_t i = 1; i + 1 < a.size(); ++i) {
        // the DC bin is not doubled like the others: compare like with like,
        // or the skirt of a windowed offset passes for a peak
        double prev = i == 1 ? 2 * a[0] : a[i - 1];
        if (a[i] > prev && a[i] >= a[i + 1] && a[i] >= relThreshold * amax) {
            double den = a[i - 1] - 2 * a[i] + a[i + 1];
            double off = den != 0 ? 0.5 * (a[i - 1] - a[i + 1]) / den : 0.0;
            res.emplace_back(s.freq[i] + off * df, a[i] - 0.25 * (a[i - 1] - a[i + 1]) * off);
        }
    }
    std::sort(res.begin(), res.end(), [](auto& p, auto& q) { return p.second > q.second; });
    if ((int)res.size() > count) res.resize(count);
    return res;
}

double signalFrequency(const Column& y, const Column& t) {
    Column f = finite(y);
    if (f.size() < 4 || t.size() != y.size()) return kNaN;
    double lo = *std::min_element(f.begin(), f.end()), hi = *std::max_element(f.begin(), f.end());
    double ref = 0.5 * (lo + hi), hyst = 0.1 * (hi - lo);
    if (!(hyst > 0)) return kNaN;
    std::vector<double> cross;
    bool armed = false;
    for (size_t i = 1; i < y.size(); ++i) {
        if (!std::isfinite(y[i]) || !std::isfinite(y[i - 1])) continue;
        if (y[i] < ref - hyst) armed = true;
        if (armed && y[i - 1] < ref && y[i] >= ref) {
            double f2 = (ref - y[i - 1]) / (y[i] - y[i - 1]);
            cross.push_back(t[i - 1] + f2 * (t[i] - t[i - 1]));
            armed = false;
        }
    }
    if (cross.size() < 2) return kNaN;
    return (cross.size() - 1) / (cross.back() - cross.front());
}

double studentT975(int dof) {
    static const double table[] = {12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306,
                                   2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131, 2.120,
                                   2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064,
                                   2.060, 2.056, 2.052, 2.048, 2.045, 2.042};
    if (dof < 1) return kNaN;
    if (dof <= 30) return table[dof - 1];
    // Cornish-Fisher expansion around the normal quantile
    double z = 1.959964, d = dof;
    return z + (z * z * z + z) / (4 * d) + (5 * std::pow(z, 5) + 16 * z * z * z + 3 * z) / (96 * d * d);
}

double erfApprox(double x) { return std::erf(x); }

Stats statistics(const Column& vIn) {
    Column v = finite(vIn);
    Stats s;
    s.n = (int)v.size();
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    s.mean = std::accumulate(v.begin(), v.end(), 0.0) / v.size();
    double ss = 0;
    for (double x : v) ss += (x - s.mean) * (x - s.mean);
    s.stddev = v.size() > 1 ? std::sqrt(ss / (v.size() - 1)) : kNaN;
    s.stdUncertainty = v.size() > 1 ? s.stddev / std::sqrt((double)v.size()) : kNaN;
    s.ci95 = v.size() > 1 ? studentT975((int)v.size() - 1) * s.stdUncertainty : kNaN;
    s.min = v.front(); s.max = v.back();
    s.median = percentile(v, 0.5); s.q1 = percentile(v, 0.25); s.q3 = percentile(v, 0.75);
    return s;
}

Histogram histogram(const Column& vIn, int classes) {
    Column v = finite(vIn);
    Histogram h;
    if (v.empty()) return h;
    auto mm = std::minmax_element(v.begin(), v.end());
    double lo = *mm.first, hi = *mm.second;
    if (classes <= 0) {
        Stats s = statistics(v);
        double width = s.stddev / 2;
        classes = (width > 0 && std::isfinite(width)) ? (int)std::ceil((hi - lo) / width) : 1;
        classes = std::max(1, std::min(classes, 200));
    }
    if (hi == lo) { lo -= 0.5; hi += 0.5; }
    h.edges.resize(classes + 1);
    h.counts.assign(classes, 0.0);
    for (int i = 0; i <= classes; ++i) h.edges[i] = lo + (hi - lo) * i / classes;
    for (double x : v) {
        int k = (int)((x - lo) / (hi - lo) * classes);
        h.counts[std::max(0, std::min(k, classes - 1))] += 1;
    }
    return h;
}

} // namespace exao
