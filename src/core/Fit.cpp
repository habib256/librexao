// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Fit.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>

namespace exao {

namespace {
const double kNaN = Value::nan();
const double kPi = 3.14159265358979323846;

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}
} // namespace

const std::vector<PredefinedModel>& predefinedModels() {
    static const std::vector<PredefinedModel> m = {
        {"Linéaire", "{y}({x}) = a*{x}", "droite passant par l'origine"},
        {"Affine", "{y}({x}) = a*{x} + b", "droite"},
        {"Parabole", "{y}({x}) = a*{x}^2 + b*{x} + c", "polynôme de degré 2"},
        {"Cubique", "{y}({x}) = a*{x}^3 + b*{x}^2 + c*{x} + d", "polynôme de degré 3"},
        {"Puissance", "{y}({x}) = a*{x}^n", "loi de puissance"},
        {"Inverse", "{y}({x}) = a/{x} + b", "hyperbole"},
        {"Exponentielle décroissante", "{y}({x}) = A*exp(-{x}/tau) + B",
         "décharge, refroidissement, décroissance radioactive"},
        {"Exponentielle croissante", "{y}({x}) = A*(1 - exp(-{x}/tau)) + B",
         "charge d'un condensateur, établissement d'un courant"},
        {"Logarithme", "{y}({x}) = a*ln({x}) + b", ""},
        {"Sinusoïde", "{y}({x}) = A*sin(2*pi*f*{x} + phi) + B", "phi en radians"},
        {"Sinusoïde amortie", "{y}({x}) = A*exp(-{x}/tau)*sin(2*pi*f*{x} + phi) + B",
         "oscillations pseudo-périodiques"},
        {"Gaussienne", "{y}({x}) = A*exp(-({x}-m)^2/(2*s^2)) + B", ""},
        {"Lorentzienne", "{y}({x}) = A/(1 + (({x}-xr)/w)^2) + B", "résonance"},
        {"Passe-bas d'ordre 1", "{y}({x}) = H0/sqrt(1 + ({x}/fc)^2)", "gain d'un filtre RC"},
        {"Passe-haut d'ordre 1", "{y}({x}) = H0*({x}/fc)/sqrt(1 + ({x}/fc)^2)", ""},
        {"Michaelis-Menten", "{y}({x}) = Vm*{x}/(Km + {x})", "cinétique enzymatique"},
        {"Équation différentielle d'ordre 1", "{y}' = (yinf - {y})/tau", "relaxation"},
        {"Équation différentielle d'ordre 2", "{y}'' = -w0^2*{y} - 2*lam*{y}'", "oscillateur amorti"},
    };
    return m;
}

std::string instantiate(const std::string& pattern, const std::string& x, const std::string& y) {
    std::string r;
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern.compare(i, 3, "{x}") == 0) { r += x; i += 2; }
        else if (pattern.compare(i, 3, "{y}") == 0) { r += y; i += 2; }
        else r += pattern[i];
    }
    return r;
}

// ----------------------------------------------------------------- Model ---
Model::Model(const std::string& text, const std::vector<std::string>& known)
    : text_(trim(text)), known_(known) {
    size_t eq = text_.find('=');
    if (eq == std::string::npos)
        throw ExprError("Modèle invalide : écrire par exemple « y(x) = a*x + b » ou « y' = -y/tau »");
    std::string lhs = trim(text_.substr(0, eq));
    if (!lhs.empty() && lhs.back() == ':') lhs = trim(lhs.substr(0, lhs.size() - 1));
    std::string rhs = text_.substr(eq + 1);
    size_t par = lhs.find('(');
    if (par != std::string::npos) {
        size_t close = lhs.find(')', par);
        if (close == std::string::npos) throw ExprError("Modèle invalide : parenthèse manquante");
        y_ = trim(lhs.substr(0, par));
        x_ = trim(lhs.substr(par + 1, close - par - 1));
    } else {
        size_t q = lhs.find('\'');
        if (q == std::string::npos)
            throw ExprError("Modèle invalide : écrire « y(x) = ... » ou « y' = ... »");
        y_ = trim(lhs.substr(0, q));
        order_ = (int)(lhs.size() - q);
        if (order_ > 2) throw ExprError("Équation différentielle : ordre 1 ou 2 seulement");
    }
    if (!isValidName(y_) || y_.find('\'') != std::string::npos)
        throw ExprError("Modèle invalide : nom de grandeur « " + y_ + " »");
    if (order_ == 0 && !isValidName(x_))
        throw ExprError("Modèle invalide : nom de variable « " + x_ + " »");
    expr_ = Expr(rhs);
    if (expr_.usesColumnFunction())
        throw ExprError("Les fonctions de colonne (diff, intg, moy...) ne sont pas "
                        "utilisables dans un modèle");
    findParams();
}

void Model::findParams() {
    params_.clear();
    for (auto& n : expr_.names()) {
        if (n == y_ || n == x_ || n == y_ + "'" || n == y_ + "''") continue;
        if (n.find('\'') != std::string::npos)
            throw ExprError("Le modèle ne peut contenir que la dérivée de « " + y_ + " »");
        if (contains(known_, n) || isConstant(n)) continue;
        params_.push_back(n);
    }
    if (order_ >= 1) params_.push_back(y_ + "0");
    if (order_ == 2) params_.push_back(y_ + "p0");
}

void Model::setAbscissa(const std::string& x) {
    if (order_ == 0 || x == x_) return;
    x_ = x;
    findParams();
}

Column Model::compute(const Column& x, const std::map<std::string, double>& params,
                      const Context& base) const {
    Context ctx;
    ctx.degrees = base.degrees;
    for (auto& v : base.vars) if (v.second.scalar) ctx.vars.insert(v);
    for (auto& p : params) ctx.vars[p.first] = Value(p.second);
    size_t n = x.size();
    if (order_ == 0) {
        ctx.vars[x_] = Value(x);
        return expr_.eval(ctx).column(n);
    }
    // Differential equation: classical Runge-Kutta, with sub-steps between
    // consecutive abscissas.
    Column out(n, kNaN);
    if (n == 0) return out;
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return x[a] < x[b]; });
    auto get = [&](const std::string& k) {
        auto it = params.find(k);
        return it == params.end() ? kNaN : it->second;
    };
    double y = get(y_ + "0"), yp = order_ == 2 ? get(y_ + "p0") : 0.0;
    Value& vx = ctx.vars[x_];
    Value& vy = ctx.vars[y_];
    Value& vyp = ctx.vars[y_ + "'"];
    auto f = [&](double t, double yy, double yyp) {
        vx.s = t; vy.s = yy; vyp.s = yyp;
        return expr_.evalRow(ctx, 0);
    };
    const int sub = 8;
    out[order[0]] = y;
    for (size_t k = 1; k < n; ++k) {
        double t0 = x[order[k - 1]], t1 = x[order[k]];
        double h = (t1 - t0) / sub;
        if (!std::isfinite(h)) break;
        for (int s = 0; s < sub && h != 0; ++s) {
            double t = t0 + s * h;
            if (order_ == 1) {
                double k1 = f(t, y, 0), k2 = f(t + h / 2, y + h / 2 * k1, 0);
                double k3 = f(t + h / 2, y + h / 2 * k2, 0), k4 = f(t + h, y + h * k3, 0);
                y += h / 6 * (k1 + 2 * k2 + 2 * k3 + k4);
            } else {
                double a1 = f(t, y, yp);
                double y2 = y + h / 2 * yp, v2 = yp + h / 2 * a1, a2 = f(t + h / 2, y2, v2);
                double y3 = y + h / 2 * v2, v3 = yp + h / 2 * a2, a3 = f(t + h / 2, y3, v3);
                double y4 = y + h * v3, v4 = yp + h * a3, a4 = f(t + h, y4, v4);
                y += h / 6 * (yp + 2 * v2 + 2 * v3 + v4);
                yp += h / 6 * (a1 + 2 * a2 + 2 * a3 + a4);
            }
            if (!std::isfinite(y)) break;
        }
        if (!std::isfinite(y)) break;
        out[order[k]] = y;
    }
    return out;
}

static double dominantFrequency(const Column& x, const Column& y) {
    try {
        Spectrum s = spectrum(x, y, Window::Hann, true);
        auto p = peaks(s, 1);
        if (!p.empty() && p[0].first > 0) return p[0].first;
    } catch (...) {}
    double span = *std::max_element(x.begin(), x.end()) - *std::min_element(x.begin(), x.end());
    return span > 0 ? 1.0 / span : 1.0;
}

std::map<std::string, double> Model::guess(const Column& x, const Column& y) const {
    std::map<std::string, double> g;
    if (x.empty()) { for (auto& p : params_) g[p] = 1.0; return g; }
    auto xmm = std::minmax_element(x.begin(), x.end());
    auto ymm = std::minmax_element(y.begin(), y.end());
    double xspan = *xmm.second - *xmm.first, yspan = *ymm.second - *ymm.first;
    if (!(xspan > 0)) xspan = 1;
    if (!(yspan > 0)) yspan = 1;
    size_t iFirst = xmm.first - x.begin(), iLast = xmm.second - x.begin();
    size_t iTop = ymm.second - y.begin();
    double ymean = std::accumulate(y.begin(), y.end(), 0.0) / y.size();
    bool osc = text_.find("sin") != std::string::npos || text_.find("cos") != std::string::npos;
    for (auto& p : params_) {
        std::string l = lower(p);
        double v = 1.0;
        if (p == y_ + "0") v = y[iFirst];
        else if (p == y_ + "p0") {
            Column d = derivative(y, x);
            v = d.empty() || !std::isfinite(d[iFirst]) ? 0.0 : d[iFirst];
        } else if (l.compare(0, 3, "tau") == 0) v = xspan / 3;
        else if (l == "f" || l == "freq" || l == "f0") v = dominantFrequency(x, y);
        else if (l == "w0" || l == "omega" || l == "omega0") v = 2 * kPi * dominantFrequency(x, y);
        else if (l == "fc") v = std::sqrt(std::max(*xmm.first, 1e-12) * std::max(*xmm.second, 1e-12));
        else if (l == "xr" || l == "m" || l == "x0") v = x[iTop];
        else if (p == "A") v = osc ? yspan / 2 : (y[iFirst] - y[iLast] != 0 && text_.find("1 -") == std::string::npos
                                                   ? y[iFirst] - y[iLast] : yspan);
        else if (p == "B") v = osc ? ymean : (text_.find("1 -") != std::string::npos ? y[iFirst] : y[iLast]);
        else if (p == "H0" || p == "Vm") v = *ymm.second;
        else if (l == "km") v = (*xmm.first + *xmm.second) / 2;
        else if (l.size() >= 3 && l.compare(l.size() - 3, 3, "inf") == 0) v = y[iLast];
        else if (l == "s" || l == "w") v = xspan / 6;
        else if (l == "lam" || l == "lambda") v = 1.0 / xspan;
        else if (l == "phi") v = 0.0;
        if (!std::isfinite(v) || (v == 0 && l != "phi" && p != y_ + "0" && p != y_ + "p0" && p != "B")) v = 1.0;
        g[p] = v;
    }
    return g;
}

// Levenberg-Marquardt on a residual function. Returns the final cost and
// leaves the Jacobian of the last accepted point in J (rows*cols, row-major).
static double levenbergMarquardt(const std::function<bool(const Column&, Column&)>& residuals,
                                 Column& theta, std::vector<double>& J, size_t rows, bool& converged) {
    size_t k = theta.size();
    Column r(rows), rTry(rows), rh(rows), rl(rows);
    auto cost = [](const Column& v) {
        double s = 0;
        for (double x : v) s += x * x;
        return s;
    };
    converged = false;
    if (!residuals(theta, r)) return kNaN;
    double c = cost(r), lambda = 1e-3;
    auto jacobian = [&]() {
        J.assign(rows * k, 0.0);
        for (size_t j = 0; j < k; ++j) {
            double h = std::max(std::fabs(theta[j]) * 1e-6, 1e-9);
            Column t = theta;
            t[j] = theta[j] + h;
            bool okH = residuals(t, rh);
            t[j] = theta[j] - h;
            bool okL = residuals(t, rl);
            for (size_t i = 0; i < rows; ++i) {
                double d = okH && okL ? (rh[i] - rl[i]) / (2 * h)
                           : okH ? (rh[i] - r[i]) / h : okL ? (r[i] - rl[i]) / h : 0.0;
                J[i * k + j] = std::isfinite(d) ? d : 0.0;
            }
        }
    };
    if (k == 0) { converged = true; return c; }
    for (int iter = 0; iter < 200; ++iter) {
        jacobian();
        std::vector<double> A(k * k, 0.0), g(k, 0.0);
        for (size_t i = 0; i < rows; ++i)
            for (size_t a = 0; a < k; ++a) {
                g[a] += J[i * k + a] * r[i];
                for (size_t b = 0; b < k; ++b) A[a * k + b] += J[i * k + a] * J[i * k + b];
            }
        bool improved = false;
        for (int tries = 0; tries < 30; ++tries) {
            std::vector<double> M = A, d(k);
            for (size_t a = 0; a < k; ++a) {
                M[a * k + a] += lambda * (A[a * k + a] > 0 ? A[a * k + a] : 1.0);
                d[a] = -g[a];
            }
            Column t = theta;
            if (solveLinear(M, d, (int)k)) {
                for (size_t a = 0; a < k; ++a) t[a] += d[a];
                if (residuals(t, rTry)) {
                    double cTry = cost(rTry);
                    if (std::isfinite(cTry) && cTry <= c) {
                        double gain = c - cTry;
                        double step = 0, norm = 0;
                        for (size_t a = 0; a < k; ++a) { step += d[a] * d[a]; norm += t[a] * t[a]; }
                        theta = t; r = rTry;
                        bool done = gain <= 1e-14 * (c + 1e-300) || step <= 1e-20 * (norm + 1e-300);
                        c = cTry;
                        lambda = std::max(lambda / 5, 1e-12);
                        improved = true;
                        if (done) { converged = true; jacobian(); return c; }
                        break;
                    }
                }
            }
            lambda *= 4;
            if (lambda > 1e12) break;
        }
        if (!improved) { converged = true; jacobian(); return c; }  // no better point nearby
    }
    jacobian();
    return c;
}

FitResult Model::fit(const Column& xIn, const Column& yIn, const Column& ux, const Column& uy,
                     const std::vector<FitParam>& start, const Context& base) const {
    FitResult res;
    Column x, y, sx, sy;
    bool useU = uy.size() == yIn.size() && !uy.empty();
    for (size_t i = 0; i < xIn.size() && i < yIn.size(); ++i) {
        if (!std::isfinite(xIn[i]) || !std::isfinite(yIn[i])) continue;
        x.push_back(xIn[i]); y.push_back(yIn[i]);
        sy.push_back(useU ? uy[i] : kNaN);
        sx.push_back(ux.size() == xIn.size() ? ux[i] : 0.0);
    }
    if (useU)
        for (double s : sy)
            if (!(s > 0) || !std::isfinite(s)) {
                useU = false;
                res.warnings.push_back("Incertitudes incomplètes ou nulles : ajustement non pondéré.");
                break;
            }
    size_t n = x.size();
    std::map<std::string, double> g = guess(x, y);
    std::map<std::string, double> fixedVals;
    std::vector<std::string> freeNames;
    Column theta;
    for (auto& name : params_) {
        const FitParam* sp = nullptr;
        for (auto& s : start) if (s.name == name) sp = &s;
        double v = sp && std::isfinite(sp->value) ? sp->value : g[name];
        if (sp && sp->fixed) fixedVals[name] = v;
        else { freeNames.push_back(name); theta.push_back(v); }
    }
    size_t k = freeNames.size();
    if (n <= k)
        throw ExprError("Pas assez de points (" + std::to_string(n) + ") pour ajuster " +
                        std::to_string(k) + " paramètre(s)");

    Column weight(n, 1.0);
    auto paramsOf = [&](const Column& t) {
        std::map<std::string, double> p = fixedVals;
        for (size_t j = 0; j < k; ++j) p[freeNames[j]] = t[j];
        return p;
    };
    auto residuals = [&](const Column& t, Column& r) {
        Column ym;
        try { ym = compute(x, paramsOf(t), base); } catch (const ExprError&) { return false; }
        for (size_t i = 0; i < n; ++i) {
            r[i] = (ym[i] - y[i]) * weight[i];
            if (!std::isfinite(r[i])) return false;
        }
        return true;
    };

    std::vector<double> J;
    bool conv = false;
    auto run = [&](Column t0, Column& best, double& bestCost) {
        std::vector<double> Jt;
        bool c = false;
        double cost = levenbergMarquardt(residuals, t0, Jt, n, c);
        if (std::isfinite(cost) && (!(bestCost == bestCost) || cost < bestCost)) {
            bestCost = cost; best = t0; J = Jt; conv = c;
        }
    };
    // With uncertainties on x, the weights depend on the slope of the model:
    // the fit is repeated with updated effective variances.
    bool xErr = useU && std::any_of(sx.begin(), sx.end(), [](double s) { return s > 0; });
    for (int pass = 0; pass < (xErr ? 3 : 1); ++pass) {
        if (useU) {
            Column slope(n, 0.0);
            if (xErr && pass > 0) {
                Column ym = compute(x, paramsOf(theta), base);
                slope = derivative(ym, x);
            }
            for (size_t i = 0; i < n; ++i) {
                double d = std::isfinite(slope[i]) ? slope[i] * sx[i] : 0.0;
                weight[i] = 1.0 / std::sqrt(sy[i] * sy[i] + d * d);
            }
        }
        Column best = theta;
        double bestCost = kNaN;
        run(theta, best, bestCost);
        auto phi = std::find(freeNames.begin(), freeNames.end(), "phi");
        if (pass == 0 && phi != freeNames.end()) {   // sinusoids: several starting phases
            for (double dphi : {kPi / 2, kPi, -kPi / 2}) {
                Column t = theta;
                t[phi - freeNames.begin()] += dphi;
                run(t, best, bestCost);
            }
        }
        if (!(bestCost == bestCost))
            throw ExprError("Le modèle n'est pas calculable avec ces valeurs de paramètres : "
                            "modifier les valeurs initiales");
        theta = best;
    }

    std::map<std::string, double> finalParams = paramsOf(theta);
    Column ym = compute(x, finalParams, base);
    res.x = x; res.y = y; res.yModel = ym; res.n = (int)n;
    res.residuals.resize(n);
    double sse = 0, ssy = 0, chi2 = 0, mean = std::accumulate(y.begin(), y.end(), 0.0) / n, sst = 0;
    for (size_t i = 0; i < n; ++i) {
        double r = y[i] - ym[i];
        res.residuals[i] = r;
        sse += r * r; ssy += y[i] * y[i];
        sst += (y[i] - mean) * (y[i] - mean);
        chi2 += r * weight[i] * r * weight[i];
    }
    int dof = std::max<int>((int)n - (int)k, 1);
    res.sigma = std::sqrt(sse / dof);
    res.r2 = sst > 0 ? 1 - sse / sst : kNaN;
    res.relError = ssy > 0 ? 100 * std::sqrt(sse / ssy) : kNaN;
    res.chi2Reduced = useU ? chi2 / dof : kNaN;
    res.converged = conv;
    if (!conv) res.warnings.push_back("La convergence n'est pas assurée : vérifier les valeurs initiales.");

    // Covariance of the adjusted parameters: inverse of J'J, scaled by the
    // residual variance when no uncertainty was supplied.
    std::vector<double> cov(k * k, 0.0);
    bool covOk = k > 0;
    for (size_t i = 0; i < n && k; ++i)
        for (size_t a = 0; a < k; ++a)
            for (size_t b = 0; b < k; ++b) cov[a * k + b] += J[i * k + a] * J[i * k + b];
    if (k && !invertMatrix(cov, (int)k)) {
        covOk = false;
        res.warnings.push_back("Paramètres trop liés entre eux : incertitudes indéterminées.");
    }
    double t95 = studentT975(dof);
    for (auto& name : params_) {
        FitParam p;
        p.name = name;
        p.value = finalParams[name];
        auto it = std::find(freeNames.begin(), freeNames.end(), name);
        if (it == freeNames.end()) p.fixed = true;
        else if (covOk) {
            size_t j = it - freeNames.begin();
            double var = cov[j * k + j] * (useU ? 1.0 : res.sigma * res.sigma);
            p.u = var >= 0 ? std::sqrt(var) : kNaN;
            p.ci95 = p.u * t95;
        } else {
            p.u = p.ci95 = kNaN;
        }
        res.params.push_back(p);
    }
    return res;
}

} // namespace exao
