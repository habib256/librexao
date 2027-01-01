// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// "Acquisition" panel: source, settings, live values and transfer to a page.
#include <algorithm>
#include <cmath>

#include "App.h"
#include "Firmware.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "implot.h"

namespace exao {

namespace {
const int kBauds[] = {9600, 19200, 38400, 57600, 115200, 230400, 250000, 500000, 921600, 1000000};
double g_lastScan = -100, g_lastSensorScan = -100;
bool g_showLog = false;
std::string g_command;

void refreshPorts(App& app) {
    static uint16_t lastVid = 0;   // of the port in use
    app.ports = listSerialPorts();
    bool found = false;
    for (auto& p : app.ports) if (p.id == app.portId) { found = true; lastVid = p.vid; }
    if (!found) {
        app.portId.clear();
        // the board in use may have changed name on restarting; else prefer a
        // board that is recognised, then what looks like a USB board
        if (lastVid)
            for (auto& p : app.ports) if (p.vid == lastVid) { app.portId = p.id; break; }
        if (app.portId.empty())
            for (auto& p : app.ports) if (guessBoardProfile(p)) { app.portId = p.id; break; }
        if (app.portId.empty()) for (auto& p : app.ports)
            if (p.id.find("usb") != std::string::npos || p.id.find("ACM") != std::string::npos ||
                p.id.find("USB") != std::string::npos || p.id.find("wch") != std::string::npos ||
                p.id.find("SLAB") != std::string::npos) { app.portId = p.id; break; }
        if (app.portId.empty() && !app.ports.empty()) app.portId = app.ports[0].id;
    }
}

// ── Vernier Go Direct ───────────────────────────────────────────────────────
void chooseSensor(App& app, const std::string& path) {
    app.sensorProbe.reset();
    app.sensorPath = path;
    app.sensorSerial.clear();
    for (auto& s : app.sensors) if (s.path == path) app.sensorSerial = s.serial;
    app.sensorId.clear();
    app.channels.clear();
    app.channelsOn.clear();
    app.sensorError.clear();
    if (!path.empty()) app.sensorProbe = openGoDirect(path, app.sensorError);
}

void refreshSensors(App& app) {
    app.sensors = listGoDirect();
    if (findGoDirect(app.sensors, app.sensorPath, app.sensorSerial)) return;
    chooseSensor(app, app.sensors.empty() ? "" : app.sensors[0].path);
}

// Collects the channels once the device has described itself.
void pollProbe(App& app) {
    if (!app.sensorProbe || app.sensorProbe->isConnecting()) return;
    auto* device = dynamic_cast<GoDirectTransport*>(app.sensorProbe.get());
    if (device && device->isOpen()) {
        app.channels = device->sensors();
        app.channelsOn = device->selectedSensors();
        app.sensorId = device->description();
    } else {
        app.sensorError = app.sensorProbe->error();
        if (app.sensorError.empty()) app.sensorError = "Le capteur ne répond pas.";
    }
    app.sensorProbe.reset();
}

bool channelOn(const App& app, int number) {
    return std::find(app.channelsOn.begin(), app.channelsOn.end(), number) != app.channelsOn.end();
}

void setChannel(App& app, const GoDirectSensor& s, bool on) {
    auto& sel = app.channelsOn;
    sel.erase(std::remove(sel.begin(), sel.end(), s.number), sel.end());
    if (!on) return;
    for (auto& other : app.channels)   // some channels exclude each other: the last one ticked wins
        if ((s.exclusionMask >> other.number & 1) || (other.exclusionMask >> s.number & 1))
            sel.erase(std::remove(sel.begin(), sel.end(), other.number), sel.end());
    sel.push_back(s.number);
    std::sort(sel.begin(), sel.end());
}

// Periods that all the ticked channels accept; hi = 0 when unknown.
void periodRange(const App& app, double& lo, double& hi) {
    lo = hi = 0;
    for (auto& s : app.channels) {
        if (!channelOn(app, s.number) || s.aperiodic) continue;
        lo = std::max(lo, s.minPeriodMs);
        if (s.maxPeriodMs > 0) hi = hi > 0 ? std::min(hi, s.maxPeriodMs) : s.maxPeriodMs;
    }
}

// Continues the line if `width` more pixels fit, else starts a new one.
void flow(float width) {
    float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right) ImGui::SameLine();
}
float checkWidth(const char* label) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
}

void drawSensorSource(App& app, bool active) {
    if (!hidAvailable()) {
        ImGui::TextWrapped("Les capteurs Vernier ne sont pas accessibles depuis le navigateur : utiliser la version "
                           "installée de LibrExAO.");
        return;
    }
    if (!active) {
        pollProbe(app);
        if (!app.sensorProbe && (app.rescan || ImGui::GetTime() - g_lastSensorScan > 2.0)) {
            refreshSensors(app);
            app.rescan = false;
            g_lastSensorScan = ImGui::GetTime();
        }
    }
    std::string label = "aucun capteur branché";
    for (auto& s : app.sensors) if (s.path == app.sensorPath) label = s.label;
    ImGui::SetNextItemWidth(320);
    if (ImGui::BeginCombo("Capteur", label.c_str())) {
        std::string chosen = app.sensorPath;
        for (size_t i = 0; i < app.sensors.size(); ++i) {
            ImGui::PushID((int)i);
            if (ImGui::Selectable(app.sensors[i].label.c_str(), app.sensors[i].path == app.sensorPath))
                chosen = app.sensors[i].path;
            ImGui::PopID();
        }
        ImGui::EndCombo();
        if (chosen != app.sensorPath) chooseSensor(app, chosen);
    }
    if (app.sensorProbe) {
        ImGui::SameLine();
        ImGui::TextDisabled("lecture des voies…");
    } else if (!app.sensorError.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Réessayer")) chooseSensor(app, std::string(app.sensorPath));
        else {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.1f, 0.1f, 1));
            ImGui::TextWrapped("%s", app.sensorError.c_str());
            ImGui::PopStyleColor();
        }
    }
    bool first = true;
    for (auto& s : app.channels) {
        std::string text = s.name + (s.unit.empty() ? "" : " (" + s.unit + ")");
        if (!first) flow(checkWidth(text.c_str()));
        first = false;
        ImGui::PushID(s.number);
        bool on = channelOn(app, s.number);
        if (ImGui::Checkbox(text.c_str(), &on)) setChannel(app, s, on);
        if (s.maxValue > s.minValue)
            ImGui::SetItemTooltip("Voie %d, de %s à %s %s", s.number, formatNumber(s.minValue, 4).c_str(),
                                  formatNumber(s.maxValue, 4).c_str(), s.unit.c_str());
        ImGui::PopID();
    }
}

// Keeps the measurements of a session that has just ended, whatever ended it:
// the next one would erase them.
void collect(App& app) {
    if (!app.acq.takeResults()) return;
    app.transferAcquisition();
    if (!app.acq.error().empty()) app.setStatus(app.acq.status() + ". " + app.status, true);
}

void start(App& app) {
    std::string error, note;
    std::unique_ptr<Transport> t;
    AcqConfig config = app.acqConfig;
    if (app.flash.state() == FlashJob::State::Running) return;
    if (app.acqSource == 0) {
        if (app.portId.empty()) { app.setStatus("Aucun port série sélectionné : brancher la carte.", true); return; }
        t = openSerial(app.portId, app.baud, error);
    } else if (app.acqSource == 1) {
        t = openTcp(app.tcpHost, app.tcpPort, error);
    } else if (app.acqSource == 3) {
        if (app.sensorPath.empty()) { app.setStatus("Aucun capteur Go Direct détecté : le brancher par son câble USB.", true); return; }
        if (app.sensorProbe) { app.setStatus("Lecture des voies du capteur en cours : réessayer dans un instant.", true); return; }
        if (app.channels.empty()) { app.setStatus(app.sensorError, true); return; }
        if (app.channelsOn.empty()) { app.setStatus("Cocher au moins une voie à mesurer.", true); return; }
        config.setup = "V ";
        for (size_t i = 0; i < app.channelsOn.size(); ++i)
            config.setup += (i ? "," : "") + std::to_string(app.channelsOn[i]);
        config.setup += "\n";
        config.device = app.sensorId;   // the channels are those of this sensor
        config.sendCommands = true;   // the sensor measures nothing before "G"
        double lo, hi, asked = config.periodMs;
        periodRange(app, lo, hi);
        if (hi > 0) config.periodMs = std::min(config.periodMs, hi);
        config.periodMs = std::max(config.periodMs, lo);
        if (config.periodMs != asked) {
            app.acqConfig.periodMs = config.periodMs;
            note = " Période ramenée à " + formatNumber(config.periodMs, 4) + " ms, limite du capteur.";
        }
        t = openGoDirect(app.sensorPath, error);
    } else {
        t = openSimulator();
    }
    if (!t) { app.setStatus(error, true); return; }
    app.acq.start(std::move(t), config);
    app.setStatus("Acquisition lancée." + note);
}
// How to get a first measurement from the source chosen.
void drawHelp(const App& app) {
    if (app.acqSource == 0) {
        if (flashAvailable() && !boardProfiles().empty())
            ImGui::TextWrapped(
                "Carte neuve : la brancher, cliquer sur « Préparer la carte… », puis sur Démarrer. LibrExAO "
                "installe lui-même son programme de mesure sur les Arduino Uno, Nano, Mega 2560, Leonardo et "
                "Micro et sur les ESP32, ESP32-S3 et ESP32-C3, sans autre logiciel.");
        else
            ImGui::TextWrapped(
                "Le navigateur lit les mesures d'une carte déjà programmée. Pour installer le programme de "
                "mesure sur une carte neuve, utiliser la version installée de LibrExAO.");
        ImGui::Spacing();
        ImGui::TextWrapped(
            "Une carte qui a déjà son propre programme convient aussi, si elle écrit une ligne par mesure, les "
            "valeurs séparées par une tabulation, un point-virgule, une virgule ou un espace. Une première "
            "ligne de titres, par exemple « t(s);U(V) », donne les noms et les unités.");
    } else if (app.acqSource == 1) {
        ImGui::TextWrapped(
            "Une carte ESP32 préparée par LibrExAO (source « Port série ») crée un réseau Wi-Fi nommé "
            "LibrExAO-xxxx, sans mot de passe : y connecter l'ordinateur, puis cliquer sur Démarrer. Un seul "
            "ordinateur à la fois.");
    } else if (app.acqSource == 3 && hidAvailable()) {
        ImGui::TextWrapped(
            "Brancher le capteur Go Direct par son câble USB, cocher les grandeurs à mesurer, puis cliquer sur "
            "Démarrer. Aucun logiciel Vernier n'est nécessaire. La liaison Bluetooth et les interfaces LabQuest "
            "ne sont pas prises en charge.");
    }
}
} // namespace

void drawAcquisitionPanel(App& app) {
    // the session is polled even when the panel is hidden
    Acquisition::State before = app.acq.state();
    app.acq.poll();
    collect(app);
    if (app.acq.state() == Acquisition::State::Error && before != Acquisition::State::Error) {
        app.setStatus(app.acq.status(), true);
        // it may be another sensor: its channels are read again
        if (app.acqSource == 3) chooseSensor(app, std::string(app.sensorPath));
    }

    if (!ImGui::Begin("Acquisition")) { ImGui::End(); return; }
    bool active = app.acq.state() == Acquisition::State::Running || app.acq.state() == Acquisition::State::Connecting;

    ImGui::BeginDisabled(active);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Source");
    ImGui::SameLine();
    int source = app.acqSource;
    auto choice = [&](const char* label, int value) {
        flow(checkWidth(label));
        if (ImGui::RadioButton(label, &app.acqSource, value)) app.rescan = true;
    };
    choice("Port série (Arduino, ESP32, micro:bit…)", 0);
    if (tcpAvailable()) choice("Réseau (ESP32 Wi-Fi)", 1);
    choice("Vernier Go Direct (USB)", 3);
    choice("Simulateur", 2);
    if (source == 3 && app.acqSource != 3) chooseSensor(app, "");   // lets go of the sensor

    if (app.acqSource == 0) {
        if (!serialAvailable()) {
            ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1),
                               "Ce navigateur ne donne pas accès aux ports série : utiliser Chrome, Edge ou Chromium.");
        } else {
            // not during an upload: some boards leave the list for a moment
            if (app.flash.state() != FlashJob::State::Running &&
                (app.rescan || ImGui::GetTime() - g_lastScan > 2.0)) {
                refreshPorts(app);
                app.rescan = false;
                g_lastScan = ImGui::GetTime();
            }
            std::string label = "aucun port détecté";
            for (auto& p : app.ports) if (p.id == app.portId) label = p.label;
            ImGui::SetNextItemWidth(260);
            if (ImGui::BeginCombo("Port", label.c_str())) {
                for (auto& p : app.ports)
                    if (ImGui::Selectable(p.label.c_str(), p.id == app.portId)) app.portId = p.id;
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110);
            if (ImGui::BeginCombo("bauds", std::to_string(app.baud).c_str())) {
                for (int b : kBauds)
                    if (ImGui::Selectable(std::to_string(b).c_str(), b == app.baud)) app.baud = b;
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Même valeur que dans Serial.begin(...) du programme de la carte ;\n"
                                  "115200 pour le programme installé par LibrExAO.");
            if (flashAvailable() && !boardProfiles().empty()) {
                ImGui::SameLine();
                if (ImGui::Button("Préparer la carte…")) app.showBoardDialog = true;
                ImGui::SetItemTooltip("Installe le programme de mesure de LibrExAO sur une carte Arduino ou ESP32");
            }
        }
    } else if (app.acqSource == 1) {
        ImGui::SetNextItemWidth(200);
        ImGui::InputText("Adresse", &app.tcpHost);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100);
        ImGui::InputInt("Port", &app.tcpPort, 0);
        ImGui::SetItemTooltip("Une carte ESP32 préparée par LibrExAO écoute sur le port 3333 ;\n"
                              "192.168.4.1 est son adresse sur le réseau Wi-Fi qu'elle crée.");
    } else if (app.acqSource == 3) {
        drawSensorSource(app, active);
    } else {
        ImGui::TextDisabled("Charge d'un condensateur simulée : pour découvrir le logiciel sans matériel.");
    }

    int mode = app.acqConfig.pointByPoint ? 1 : 0;
    ImGui::RadioButton("Temporelle", &mode, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Point par point", &mode, 1);
    app.acqConfig.pointByPoint = mode == 1;
    if (mode == 0) {
        ImGui::SameLine(0, 24);
        float duration = (float)app.acqConfig.duration;
        ImGui::SetNextItemWidth(90);
        if (ImGui::InputFloat("durée (s)", &duration, 0, 0, "%.3g")) app.acqConfig.duration = std::max(0.0f, duration);
        ImGui::SetItemTooltip("0 : jusqu'à l'appui sur Arrêter");
        ImGui::SameLine();
        float period = (float)app.acqConfig.periodMs;
        ImGui::SetNextItemWidth(90);
        if (ImGui::InputFloat("période (ms)", &period, 0, 0, "%.4g")) app.acqConfig.periodMs = std::max(1.0f, period);
        double lo = 0, hi = 0;
        if (app.acqSource == 3) periodRange(app, lo, hi);
        if (lo > 0)
            ImGui::SetItemTooltip("Au moins %s ms avec les voies cochées", formatNumber(lo, 4).c_str());
        else
            ImGui::SetItemTooltip("Appliquée par le programme LibrExAO de la carte et par les capteurs Go Direct.\n"
                                  "Un autre programme garde sa propre cadence.");
        ImGui::SameLine();
        int ts = (int)app.acqConfig.timeSource;
        ImGui::SetNextItemWidth(170);
        if (ImGui::Combo("temps", &ts, "automatique\0envoyé par la carte\0horloge de l'ordinateur\0pas de temps\0"))
            app.acqConfig.timeSource = (TimeSource)ts;
        ImGui::SetItemTooltip("Automatique : la première colonne si elle s'appelle t, temps, ms, millis…\n"
                              "sinon l'ordinateur date chaque mesure à sa réception.");
    } else {
        ImGui::SameLine(0, 24);
        ImGui::SetNextItemWidth(90);
        ImGui::InputText("grandeur saisie au clavier", &app.manualName);
        ImGui::SetItemTooltip("Par exemple la distance ou le volume versé ; laisser vide s'il n'y en a pas.");
    }
    ImGui::EndDisabled();

    if (!active) {
        if (ImGui::Button("Démarrer", ImVec2(130, 0))) start(app);
    } else {
        if (ImGui::Button("Arrêter", ImVec2(130, 0))) {
            app.acq.stop();
            collect(app);
        }
    }
    ImGui::SameLine();
    ImGui::Checkbox("Nouvelle page à chaque acquisition", &app.acqToNewPage);
    ImGui::SameLine();
    ImGui::Checkbox("Journal", &g_showLog);
    ImGui::SameLine();
    ImGui::TextUnformatted(app.acq.status().c_str());

    // point by point: live values, value typed, capture
    if (active && app.acqConfig.pointByPoint) {
        ImGui::Separator();
        const auto& names = app.acq.latestNames();
        const auto& latest = app.acq.latest();
        std::string live;
        for (size_t i = 0; i < names.size() && i < latest.size(); ++i)
            live += names[i] + " = " + formatNumber(latest[i], 5) + "     ";
        ImGui::TextUnformatted(live.empty() ? "en attente de valeurs…" : live.c_str());
        bool hasManual = isValidName(app.manualName);
        if (hasManual) {
            ImGui::SetNextItemWidth(120);
            ImGui::InputText(app.manualName.c_str(), &app.manualValue);
            ImGui::SameLine();
        }
        bool capture = ImGui::Button("Mesurer (espace)", ImVec2(160, 0));
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space, false)) capture = true;
        if (capture) {
            double v = parseNumber(app.manualValue);
            if (hasManual && !std::isfinite(v)) app.setStatus("Saisir d'abord la valeur de " + app.manualName + ".", true);
            else if (!app.acq.capturePoint(hasManual ? std::vector<std::string>{app.manualName} : std::vector<std::string>{},
                                           hasManual ? std::vector<double>{v} : std::vector<double>{}))
                app.setStatus("Aucune valeur reçue pour l'instant.", true);
            else app.setStatus("Point n° " + std::to_string(app.acq.rows()) + " enregistré.");
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(app.acq.rows() == 0);
        if (ImGui::Button("Terminer et transférer")) {
            app.acq.stop();
            collect(app);
        }
        ImGui::EndDisabled();
    }

    // live plot
    if (app.acq.rows() > 1 && app.acq.columns().size() > 1 && !g_showLog) {
        const auto& cols = app.acq.columns();
        const auto& names = app.acq.names();
        if (ImPlot::BeginPlot("##live", ImVec2(-1, std::max(100.0f, ImGui::GetContentRegionAvail().y)),
                              ImPlotFlags_NoTitle)) {
            ImPlot::SetupLegend(ImPlotLocation_NorthWest, ImPlotLegendFlags_Horizontal);   // the plot is often low
            ImPlot::SetupAxes(names[0].c_str(), "", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
            for (size_t c = 1; c < cols.size(); ++c) {
                ImPlotSpec spec;
                if (app.acqConfig.pointByPoint) {
                    spec.Marker = ImPlotMarker_Circle;
                    ImPlot::PlotScatter(names[c].c_str(), cols[0].data(), cols[c].data(), (int)cols[0].size(), spec);
                } else {
                    ImPlot::PlotLine(names[c].c_str(), cols[0].data(), cols[c].data(), (int)cols[0].size(), spec);
                }
            }
            ImPlot::EndPlot();
        }
    } else if (g_showLog) {
        ImGui::SetNextItemWidth(220);
        bool send = ImGui::InputTextWithHint("##cmd", "envoyer une ligne à la carte", &g_command,
                                             ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if ((ImGui::Button("Envoyer") || send) && !g_command.empty()) {
            app.acq.sendLine(g_command);
            g_command.clear();
        }
        ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders);
        for (auto& l : app.acq.log()) ImGui::TextUnformatted(l.c_str());
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
    } else if (!active) {
        ImGui::Spacing();
        drawHelp(app);
    }
    ImGui::End();
}

} // namespace exao
