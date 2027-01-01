// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Acquisition.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

namespace exao {

namespace {
std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
// Names that a first column of time usually has.
bool namedLikeTime(const std::vector<std::string>& names) {
    static const char* timeNames[] = {"t", "time", "temps", "ms", "millis", "us", "micros", "s"};
    std::string first = names.empty() ? "" : lower(names[0]);
    for (auto* n : timeNames) if (first == n) return true;
    return false;
}
double seconds(std::chrono::steady_clock::duration d) {
    return std::chrono::duration<double>(d).count();
}
} // namespace

Acquisition::~Acquisition() {
    if (transport_) transport_->close();
}

void Acquisition::note(const std::string& message) {
    log_.push_back(message);
    if (log_.size() > 200) log_.erase(log_.begin(), log_.begin() + 50);
}

void Acquisition::clear() {
    names_.clear();
    units_.clear();
    columns_.clear();
    latest_.clear();
    layoutDone_ = false;
    timed_ = false;
    rate_ = 0;
}

void Acquisition::start(std::unique_ptr<Transport> transport, const AcqConfig& config) {
    stop();
    clear();
    log_.clear();
    parser_.reset();
    transport_ = std::move(transport);
    config_ = config;
    error_.clear();
    commandsSent_ = taken_ = false;
    opened_ = rateMark_ = Clock::now();
    rateCount_ = 0;
    state_ = transport_ ? State::Connecting : State::Error;
    if (!transport_) error_ = "Aucune liaison";
}

void Acquisition::stop() {
    if (transport_) {
        if (transport_->isOpen() && config_.sendCommands) transport_->write("S\n");
        transport_->close();
        transport_.reset();
    }
    if (state_ == State::Running || state_ == State::Connecting) state_ = State::Finished;
}

bool Acquisition::takeResults() {
    if (state_ != State::Finished || rows() == 0 || taken_) return false;
    taken_ = true;
    return true;
}

void Acquisition::sendLine(const std::string& text) {
    if (transport_ && transport_->isOpen()) transport_->write(text + "\n");
}

std::string Acquisition::status() const {
    char buf[160];
    switch (state_) {
        case State::Idle: return "Prêt";
        case State::Connecting: return "Connexion en cours…";
        case State::Running:
            if (!parser_.hasColumns()) return "Connecté, en attente de données…";
            std::snprintf(buf, sizeof buf, "Acquisition : %zu points (%.0f mesures/s)", rows(), rate_);
            return buf;
        case State::Finished:
            if (!error_.empty()) return "Interrompu : " + error_ + " (" + std::to_string(rows()) + " points)";
            std::snprintf(buf, sizeof buf, "Terminé : %zu points", rows());
            return buf;
        case State::Error: return "Erreur : " + error_;
    }
    return "";
}

// Decides the columns kept, once the device's columns are known.
void Acquisition::layout() {
    layoutDone_ = true;
    const auto& pn = parser_.names();
    const auto& pu = parser_.units();
    TimeSource ts = config_.timeSource;
    timeScale_ = 1.0;
    if (ts == TimeSource::Auto) {
        ts = (namedLikeTime(pn) && pn.size() > 1) ? TimeSource::Device : TimeSource::Host;
    }
    if (ts == TimeSource::Device && !pn.empty()) {
        std::string first = lower(pn[0]), unit = pu.empty() ? "" : lower(pu[0]);
        if (first == "ms" || first == "millis" || unit == "ms") timeScale_ = 1e-3;
        if (first == "us" || first == "micros" || unit == "us" || unit == "µs") timeScale_ = 1e-6;
    }
    hostTime_ = ts == TimeSource::Host;
    timed_ = ts == TimeSource::Host || ts == TimeSource::Device;
    names_.clear();
    units_.clear();
    if (timed_) { names_.push_back("t"); units_.push_back("s"); }
    for (size_t c = (ts == TimeSource::Device ? 1 : 0); c < pn.size(); ++c) {
        std::string n = pn[c];
        if (timed_ && n == "t") n = "t" + std::to_string(c + 1);
        names_.push_back(n);
        units_.push_back(c < pu.size() ? pu[c] : "");
    }
    columns_.assign(names_.size(), Column());
}

void Acquisition::addRow(const std::vector<double>& row) {
    if (!layoutDone_) layout();
    latest_ = row;
    if (config_.pointByPoint) return;
    std::vector<double> out;
    if (hostTime_) {
        if (columns_[0].empty()) t0_ = Clock::now();
        out.push_back(seconds(Clock::now() - t0_));
        out.insert(out.end(), row.begin(), row.end());
    } else if (timed_) {
        if (columns_[0].empty()) deviceT0_ = row[0];
        out = row;
        out[0] = (row[0] - deviceT0_) * timeScale_;
    } else {
        out = row;
    }
    if (out.size() != columns_.size()) return;
    for (size_t c = 0; c < out.size(); ++c) columns_[c].push_back(out[c]);
}

bool Acquisition::capturePoint(const std::vector<std::string>& manualNames,
                               const std::vector<double>& manual) {
    if (latest_.empty() || !layoutDone_) return false;
    // The typed values first, as they make the abscissa, then the device's
    // columns. Its time means nothing here: kept only for want of an abscissa.
    const auto& pn = parser_.names();
    const auto& pu = parser_.units();
    bool deviceTime = pn.size() > 1 && (config_.timeSource == TimeSource::Device || namedLikeTime(pn));
    size_t from = deviceTime && manualNames.size() + pn.size() > 2 ? 1 : 0;
    std::vector<std::string> names = manualNames;
    names.insert(names.end(), pn.begin() + (long)from, pn.end());
    if (rows() == 0 || names != names_) {
        names_ = names;
        units_.assign(manualNames.size(), "");
        for (size_t c = from; c < pn.size(); ++c) units_.push_back(c < pu.size() ? pu[c] : "");
        columns_.assign(names_.size(), Column());
        timed_ = hostTime_ = false;
    }
    size_t at = 0;
    for (size_t k = 0; k < manualNames.size(); ++k) columns_[at++].push_back(k < manual.size() ? manual[k] : NAN);
    for (size_t c = from; c < pn.size(); ++c) columns_[at++].push_back(c < latest_.size() ? latest_[c] : NAN);
    return true;
}

bool Acquisition::poll() {
    if (!transport_ || (state_ != State::Connecting && state_ != State::Running)) return false;
    if (state_ == State::Connecting) {
        if (transport_->isOpen()) {
            state_ = State::Running;
            opened_ = Clock::now();
            note("Connecté : " + transport_->description());
            if (!config_.device.empty() && transport_->description() != config_.device) {
                error_ = "l'appareil branché a changé (" + transport_->description() + " au lieu de " +
                         config_.device + ")";
                state_ = State::Error;
                transport_->close();
                transport_.reset();
                return true;
            }
        } else if (!transport_->isConnecting()) {
            error_ = transport_->error().empty() ? "connexion impossible" : transport_->error();
            state_ = State::Error;
            transport_.reset();
            return true;
        } else {
            return false;
        }
    }
    bool changed = false;
    char buf[4096];
    for (int guard = 0; guard < 64; ++guard) {
        size_t n = transport_->read(buf, sizeof buf);
        if (n == 0) break;
        parser_.feed(buf, n);
    }
    for (auto& m : parser_.takeMessages()) { note(m); changed = true; }
    // Opening a serial port resets most boards: the commands wait for the
    // sketch to be running (its first line, or two seconds).
    if (config_.sendCommands && !commandsSent_ && transport_->isOpen()) {
        double since = seconds(Clock::now() - opened_);
        if (since > 2.0 || (since > 0.2 && (log_.size() > 1 || parser_.hasColumns()))) {
            char cmd[64];
            std::snprintf(cmd, sizeof cmd, "P %ld\nG\n", std::lround(config_.periodMs));
            transport_->write(config_.setup + cmd);
            commandsSent_ = true;
        }
    }
    if (parser_.takeRestart()) {   // the board restarted its series (after "G")
        bool pbp = config_.pointByPoint;
        if (!pbp) clear();
        else latest_.clear();      // the columns may have changed
        changed = true;
    }
    auto rows = parser_.takeRows();
    for (auto& r : rows) {
        addRow(r);
        ++rateCount_;
        changed = true;
        if (!config_.pointByPoint) {
            if (config_.maxPoints > 0 && (int)this->rows() >= config_.maxPoints) { stop(); return true; }
            if (config_.duration > 0 && timed_ && !columns_[0].empty() &&
                columns_[0].back() >= config_.duration) { stop(); return true; }
        }
    }
    double dt = seconds(Clock::now() - rateMark_);
    if (dt >= 1.0) {
        rate_ = rateCount_ / dt;
        rateCount_ = 0;
        rateMark_ = Clock::now();
        changed = true;
    }
    if (transport_ && !transport_->isOpen()) {
        error_ = transport_->error().empty() ? "liaison interrompue" : transport_->error();
        note("Interrompu : " + error_);
        state_ = this->rows() ? State::Finished : State::Error;
        transport_.reset();
        changed = true;
    }
    return changed;
}

// ------------------------------------------------------------- simulator ---
namespace {
class Simulator : public Transport {
public:
    Simulator() : start_(std::chrono::steady_clock::now()) {
        out_ = "# LibrExAO simulateur\nt(s)\tUc(V)\ti(mA)\n";
    }
    bool isOpen() const override { return open_; }
    size_t read(char* buffer, size_t max) override {
        if (!open_) return 0;
        double now = seconds(std::chrono::steady_clock::now() - start_);
        while (running_ && next_ <= now) {
            double t = next_ - t0_;
            // E = 5 V, R = 10 kΩ, C = 47 µF: tau = 0.47 s
            double uc = 5.0 * (1 - std::exp(-t / 0.47)) + noise_(rng_) * 0.02;
            double i = 0.5 * std::exp(-t / 0.47) + noise_(rng_) * 0.003;
            char line[96];
            std::snprintf(line, sizeof line, "%.3f\t%.4f\t%.4f\n", t, uc, i);
            out_ += line;
            next_ += period_;
        }
        size_t n = std::min(max, out_.size());
        std::copy(out_.begin(), out_.begin() + (long)n, buffer);
        out_.erase(0, n);
        return n;
    }
    bool write(const std::string& data) override {
        // understands the firmware's commands: P <ms>, G (go), S (stop)
        for (size_t i = 0; i < data.size(); ++i) {
            char c = data[i];
            if (c == 'P') period_ = std::max(0.001, std::atof(data.c_str() + i + 1) / 1000.0);
            else if (c == 'G') {
                running_ = true;
                t0_ = next_ = seconds(std::chrono::steady_clock::now() - start_);
            } else if (c == 'S') running_ = false;
        }
        return true;
    }
    void close() override { open_ = false; }
    std::string description() const override { return "Simulateur (charge d'un condensateur)"; }

private:
    std::chrono::steady_clock::time_point start_;
    std::string out_;
    bool open_ = true, running_ = false;
    double period_ = 0.02, next_ = 0, t0_ = 0;
    std::mt19937 rng_{42};
    std::normal_distribution<double> noise_{0.0, 1.0};
};
} // namespace

std::unique_ptr<Transport> openSimulator() { return std::make_unique<Simulator>(); }

} // namespace exao
