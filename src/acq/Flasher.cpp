// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Flasher.h"

#include <exception>
#include <utility>

namespace exao {

void FlashProgress::setStage(const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex_);
    stage_ = text;
}

std::string FlashProgress::stage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stage_;
}

#if defined(__EMSCRIPTEN__)
// The uploads wait for replies, which a page cannot do on its only thread.
bool flashAvailable() { return false; }
static const char* const kNotInBrowser =
    "La programmation des cartes n'est pas possible dans le navigateur : "
    "utiliser la version installée de LibrExAO.";
#else
bool flashAvailable() { return true; }
#endif

bool flashBoard(const std::string& portId, const BoardProfile& profile, FlashProgress& progress, std::string& error) {
    error.clear();
#if defined(__EMSCRIPTEN__)
    (void)portId; (void)profile; (void)progress;
    error = kNotInBrowser;
    return false;
#else
    size_t total = 0;
    for (const auto& s : profile.segments) total += s.size;
    if (total == 0) {
        error = "Aucun programme n'est fourni pour cette carte (" + profile.label + ").";
        return false;
    }
    progress.setStage("Ouverture du port…");
    bool ok = false;
    if (profile.protocol == FlashProtocol::Avr109) {
        ok = flashAvr109(portId, profile, progress, error);
    } else {
        int baud = profile.protocol == FlashProtocol::EspRom ? kEspRomBaud : profile.baud;
        std::unique_ptr<Transport> t = openSerial(portId, baud, error);
        if (!t) return false;
        switch (profile.protocol) {
            case FlashProtocol::Stk500v1: ok = flashAvrStk500v1(*t, profile, progress, error); break;
            case FlashProtocol::Stk500v2: ok = flashAvrStk500v2(*t, profile, progress, error); break;
            case FlashProtocol::EspRom:   ok = flashEsp32(*t, profile, progress, error); break;
            case FlashProtocol::Avr109:   break;   // above
        }
        t->close();
    }
    return ok;
#endif
}

FlashJob::~FlashJob() {
    cancel();
    if (thread_.joinable()) thread_.join();
}

bool FlashJob::start(const std::string& portId, const BoardProfile& profile) {
    return startTask([portId, profile](FlashProgress& progress, std::string& error) {
        return flashBoard(portId, profile, progress, error);
    });
}

bool FlashJob::startTask(Task task) {
    if (state_ == State::Running) return false;
    if (thread_.joinable()) thread_.join();   // the previous job, finished
    progress_ = std::make_unique<FlashProgress>();
    error_.clear();
#if defined(__EMSCRIPTEN__)
    (void)task;
    error_ = kNotInBrowser;
    state_ = State::Failed;
#else
    state_ = State::Running;
    FlashProgress* progress = progress_.get();
    auto run = [this, progress, task = std::move(task)] {
        std::string error;
        bool ok = false;
        try {
            ok = task(*progress, error);
        } catch (const std::exception& e) {
            error = std::string("Erreur interne : ") + e.what();
        }
        if (ok) {
            progress->fraction = 1.0f;
            progress->setStage("Terminé");
        } else {
            if (progress->cancel) error = "Programmation annulée : la carte est à reprogrammer.";
            else if (error.empty()) error = "La programmation de la carte a échoué.";
            error_ = error;
        }
        state_ = ok ? State::Done : State::Failed;
    };
    try {
        thread_ = std::thread(std::move(run));
    } catch (const std::exception& e) {
        error_ = std::string("Impossible de lancer la programmation : ") + e.what();
        state_ = State::Failed;
    }
#endif
    return true;
}

void FlashJob::cancel() {
    if (progress_) progress_->cancel = true;
}

std::string FlashJob::error() const {
    return state_ == State::Failed ? error_ : "";
}

} // namespace exao
