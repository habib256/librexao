// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// "Fourier" panel: amplitude spectrum of a quantity against the graph's abscissa.
#include <algorithm>
#include <cmath>

#include "App.h"
#include "imgui.h"
#include "implot.h"

namespace exao {

void drawFourierPanel(App& app) {
    if (!ImGui::Begin("Fourier")) { ImGui::End(); return; }
    Page& p = app.cur();
    std::vector<std::string> cols = app.doc.columnNames(p);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Signal");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    if (ImGui::BeginCombo("##fy", app.fourierY.c_str())) {
        for (auto& c : cols)
            if (c != app.graphX && ImGui::Selectable(c.c_str(), c == app.fourierY)) app.fourierY = c;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::Text("en fonction de %s", app.graphX.empty() ? "—" : app.graphX.c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130);
    ImGui::Combo("Fenêtre", &app.fourierWindow, "Rectangulaire\0Hann\0Hamming\0Blackman\0Sommet plat\0");
    ImGui::SetItemTooltip("Rectangulaire : nombre entier de périodes.\nHann, Hamming : meilleure séparation des "
                          "fréquences.\nSommet plat : amplitudes les plus justes.");
    ImGui::SameLine();
    ImGui::Checkbox("Sans la valeur moyenne", &app.fourierRemoveMean);
    ImGui::SameLine();
    ImGui::Checkbox("Échelle log", &app.fourierLog);

    if (app.fourierY.empty() || app.graphX.empty() || !p.has(app.fourierY)) {
        ImGui::TextDisabled("Choisir un signal.");
        ImGui::End();
        return;
    }
    Spectrum s;
    try {
        s = spectrum(p.column(app.graphX), p.column(app.fourierY), (Window)app.fourierWindow, app.fourierRemoveMean);
    } catch (const std::exception& e) {
        ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1), "%s", e.what());
        ImGui::End();
        return;
    }
    const Quantity* qx = app.doc.find(app.graphX);
    const Quantity* qy = app.doc.find(app.fourierY);
    std::string fUnit = qx && !qx->unit.empty() ? (qx->unit == "s" ? "Hz" : "1/" + qx->unit) : "";
    std::string xl = "f" + (fUnit.empty() ? "" : " (" + fUnit + ")");
    std::string yl = "amplitude" + (qy && !qy->unit.empty() ? " (" + qy->unit + ")" : "");
    auto pk = peaks(s, 8);

    float tableW = ImGui::GetFontSize() * 15;
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (ImPlot::BeginPlot("##spectre", ImVec2(std::max(200.0f, avail.x - tableW - 8), std::max(120.0f, avail.y)),
                          ImPlotFlags_NoTitle | ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes(xl.c_str(), yl.c_str(), ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        if (app.fourierLog) ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        ImPlotSpec spec;
        spec.LineWeight = 1.5f;
        if (s.freq.size() <= 400 && !app.fourierLog) ImPlot::PlotStems("spectre", s.freq.data(), s.amplitude.data(), (int)s.freq.size(), 0.0, spec);
        else ImPlot::PlotLine("spectre", s.freq.data(), s.amplitude.data(), (int)s.freq.size(), spec);
        ImPlot::EndPlot();
    }
    ImGui::SameLine();
    if (ImGui::BeginTable("pics", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame,
                          ImVec2(tableW, 0))) {
        ImGui::TableSetupColumn(xl.c_str());
        ImGui::TableSetupColumn("amplitude");
        ImGui::TableHeadersRow();
        std::sort(pk.begin(), pk.end());
        for (auto& k : pk) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(formatNumber(k.first, 5).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(formatNumber(k.second, 4).c_str());
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

} // namespace exao
