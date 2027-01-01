// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// "Préparer la carte": installs the measuring program on an Arduino or ESP32
// board, with the images embedded in LibrExAO and no other software.
#include <algorithm>

#include "App.h"
#include "Firmware.h"
#include "imgui.h"

namespace exao {

namespace {
const char* const kTitle = "Préparer la carte";
const ImVec4 kRed(0.8f, 0.1f, 0.1f, 1), kGreen(0.05f, 0.5f, 0.15f, 1);

// What the program measures on this board, and where.
std::string inputsOf(const BoardProfile& p) {
    if (p.id == "esp32") return "GPIO 34 et 35 (0 à 3,1 V environ)";
    if (p.id == "esp32s3") return "GPIO 1 et 2 (0 à 3,1 V environ)";
    if (p.id == "esp32c3") return "GPIO 0 et 1 (0 à 3,1 V environ)";
    return "A0 et A1 (0 à 5 V)";
}

void upload(App& app, const BoardProfile& profile) {
    app.acq.stop();   // the session holds the port exclusively
    app.boardLabel = profile.label;
    app.boardBaud = profile.sketchBaud;
    if (app.flash.start(app.portId, profile)) app.boardResult = true;
}

void drawSetup(App& app) {
    const PortInfo* port = nullptr;
    for (auto& p : app.ports) if (p.id == app.portId) port = &p;
    if (!port) {
        ImGui::TextWrapped("Aucune carte détectée. La brancher à l'ordinateur par son câble USB. Certains câbles "
                           "ne servent qu'à la recharge : si rien n'apparaît, en essayer un autre.");
        app.boardPort.clear();
    } else {
        ImGui::TextWrapped("Port : %s", port->label.c_str());
        const BoardProfile* guess = guessBoardProfile(*port);
        if (app.boardPort != port->id) {   // another board: what was chosen no longer holds
            app.boardPort = port->id;
            app.boardId = guess ? guess->id : "";
        }
        const BoardProfile* chosen = findBoardProfile(app.boardId);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18);
        if (ImGui::BeginCombo("Modèle de la carte", chosen ? chosen->label.c_str() : "choisir…")) {
            for (auto& p : boardProfiles())
                if (ImGui::Selectable(p.label.c_str(), p.id == app.boardId)) app.boardId = p.id;
            ImGui::EndCombo();
        }
        if (guess && guess->id == app.boardId)
            ImGui::TextDisabled("Modèle reconnu automatiquement.");
        else if (!guess)
            ImGui::TextWrapped("Le modèle ne peut pas être reconnu sur ce port : choisir celui qui est imprimé sur la "
                               "carte. La puce est vérifiée avant toute écriture.");
    }
    ImGui::Spacing();
    const BoardProfile* profile = port ? findBoardProfile(app.boardId) : nullptr;
    if (profile) {
        bool esp = profile->protocol == FlashProtocol::EspRom;
        ImGui::SeparatorText("Ce qui va se passer");
        ImGui::TextWrapped("LibrExAO installe son programme de mesure sur la carte, puis le relit pour le vérifier. "
                           "Aucun autre logiciel n'est nécessaire.");
        ImGui::TextWrapped("Le programme qui se trouve actuellement sur la carte sera effacé.");
        ImGui::TextWrapped("Durée : %s. Entrées mesurées ensuite : %s.",
                           esp ? "de l'ordre de la minute" : "quelques secondes", inputsOf(*profile).c_str());
        if (esp)
            ImGui::TextWrapped("Avec certaines cartes, il faut maintenir le bouton BOOT enfoncé pendant la connexion. "
                               "Une fois prête, la carte crée un réseau Wi-Fi LibrExAO-xxxx, ouvert et sans mot de passe.");
        ImGui::Spacing();
    }
    ImGui::BeginDisabled(!profile);
    if (ImGui::Button("Installer le programme") && profile) upload(app, *profile);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Fermer")) ImGui::CloseCurrentPopup();
}

void drawRunning(App& app) {
    ImGui::TextWrapped("%s — ne pas débrancher la carte.", app.boardLabel.c_str());
    ImGui::Spacing();
    ImGui::ProgressBar(std::clamp(app.flash.progress(), 0.0f, 1.0f), ImVec2(-1, 0));
    // room for two lines: the dialog does not jump when the stage is a long sentence
    float top = ImGui::GetCursorPosY();
    ImGui::TextWrapped("%s", app.flash.stage().c_str());
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), top + 2 * ImGui::GetTextLineHeightWithSpacing()));
    if (ImGui::Button("Annuler")) app.flash.cancel();
}

void drawResult(App& app) {
    const BoardProfile* profile = findBoardProfile(app.boardId);
    if (app.flash.state() == FlashJob::State::Done) {
        ImGui::TextColored(kGreen, "La carte est prête.");
        ImGui::TextWrapped("%s : le programme de mesure est installé et vérifié. Fermer cette fenêtre puis cliquer sur "
                           "Démarrer.", app.boardLabel.c_str());
        if (profile) ImGui::TextWrapped("Entrées mesurées : %s.", inputsOf(*profile).c_str());
        ImGui::Spacing();
        if (ImGui::Button("Fermer")) ImGui::CloseCurrentPopup();
        return;
    }
    ImGui::TextColored(kRed, "La carte n'a pas pu être préparée.");
    ImGui::TextWrapped("%s", app.flash.error().c_str());
    ImGui::Spacing();
    bool present = std::any_of(app.ports.begin(), app.ports.end(), [&](const PortInfo& p) { return p.id == app.portId; });
    ImGui::BeginDisabled(!profile || !present);
    if (ImGui::Button("Réessayer") && profile) upload(app, *profile);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Changer de modèle")) app.boardResult = false;
    ImGui::SameLine();
    if (ImGui::Button("Fermer")) ImGui::CloseCurrentPopup();
}
} // namespace

void drawBoardDialog(App& app) {
    FlashJob::State state = app.flash.state();
    if (app.boardRunning && state != FlashJob::State::Running) {   // just finished
        app.boardRunning = false;
        if (state == FlashJob::State::Done) {
            app.baud = app.boardBaud;
            app.setStatus(app.boardLabel + " : carte prête.");
        } else {
            app.setStatus("La carte n'a pas pu être préparée.", true);
        }
        app.rescan = true;   // a board with its own USB may have changed port
    } else if (state == FlashJob::State::Running) {
        app.boardRunning = true;
    }

    if (app.showBoardDialog) {
        app.showBoardDialog = false;
        if (state != FlashJob::State::Running) app.boardResult = false;
        app.boardPort.clear();
        ImGui::OpenPopup(kTitle);
    }
    float width = ImGui::GetFontSize() * 34;
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, 10000));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        return;
    if (state == FlashJob::State::Running) drawRunning(app);
    else if (app.boardResult) drawResult(app);
    else drawSetup(app);
    ImGui::EndPopup();
}

} // namespace exao
