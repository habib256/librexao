// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// "Statistique" panel: histogram and descriptive statistics of a quantity,
// over the current page (a column) or across pages (a parameter).
#include <algorithm>
#include <cmath>

#include "App.h"
#include "imgui.h"
#include "implot.h"

namespace exao {

void drawStatsPanel(App& app) {
    if (!ImGui::Begin("Statistique")) { ImGui::End(); return; }
    Page& p = app.cur();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Grandeur");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130);
    if (ImGui::BeginCombo("##sn", app.statsName.c_str())) {
        for (auto& q : app.doc.quantities)
            if (p.has(q.name) && ImGui::Selectable(q.name.c_str(), q.name == app.statsName)) app.statsName = q.name;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120);
    ImGui::InputInt("classes", &app.statsClasses);
    app.statsClasses = std::max(0, std::min(app.statsClasses, 200));
    ImGui::SetItemTooltip("0 : automatique (largeur d'une classe = demi écart-type)");

    if (app.statsName.empty() || !p.has(app.statsName)) {
        ImGui::TextDisabled("Choisir une grandeur.");
        ImGui::End();
        return;
    }
    // a parameter has one value per page: the series is taken across pages
    Column data;
    bool acrossPages = false;
    try {
        Value v = p.value(app.statsName);
        if (v.scalar) {
            acrossPages = true;
            for (auto& pg : app.doc.pages)
                if (pg.has(app.statsName)) data.push_back(pg.value(app.statsName).at(0));
        } else {
            data = v.v;
        }
    } catch (const ExprError&) {}
    Stats s = statistics(data);
    const Quantity* q = app.doc.find(app.statsName);
    std::string unit = q && !q->unit.empty() ? " " + q->unit : "";
    if (acrossPages) { ImGui::SameLine(); ImGui::TextDisabled("(une valeur par page)"); }
    if (s.n == 0) {
        ImGui::TextDisabled("Aucune valeur.");
        ImGui::End();
        return;
    }

    float tableW = ImGui::GetFontSize() * 19;
    ImVec2 avail = ImGui::GetContentRegionAvail();
    Histogram h = histogram(data, app.statsClasses);
    if (ImPlot::BeginPlot("##histo", ImVec2(std::max(200.0f, avail.x - tableW - 8), std::max(120.0f, avail.y)),
                          ImPlotFlags_NoTitle | ImPlotFlags_NoLegend)) {
        ImPlot::SetupAxes(q ? q->label().c_str() : app.statsName.c_str(), "effectif", ImPlotAxisFlags_AutoFit,
                          ImPlotAxisFlags_AutoFit);
        Column centers(h.counts.size());
        for (size_t i = 0; i < centers.size(); ++i) centers[i] = 0.5 * (h.edges[i] + h.edges[i + 1]);
        double width = h.edges.size() > 1 ? h.edges[1] - h.edges[0] : 1.0;
        ImPlotSpec bs;
        bs.FillAlpha = 0.6f;
        ImPlot::PlotBars("effectif", centers.data(), h.counts.data(), (int)centers.size(), width * 0.95, bs);
        // normal curve with the same mean, standard deviation and area
        if (s.n > 2 && s.stddev > 0) {
            Column gx, gy;
            for (int i = 0; i <= 120; ++i) {
                double x = s.mean - 4 * s.stddev + 8 * s.stddev * i / 120.0;
                gx.push_back(x);
                gy.push_back(s.n * width / (s.stddev * std::sqrt(2 * 3.14159265358979)) *
                             std::exp(-0.5 * (x - s.mean) * (x - s.mean) / (s.stddev * s.stddev)));
            }
            ImPlotSpec gs;
            gs.LineColor = ImVec4(0.85f, 0.15f, 0.15f, 1);
            gs.LineWeight = 1.8f;
            ImPlot::PlotLine("gaussienne", gx.data(), gy.data(), (int)gx.size(), gs);
        }
        double m[1] = {s.mean};
        ImPlotSpec ms;
        ms.LineColor = ImVec4(0.1f, 0.5f, 0.1f, 1);
        ImPlot::PlotInfLines("moyenne", m, 1, ms);
        ImPlot::EndPlot();
    }
    ImGui::SameLine();
    if (ImGui::BeginTable("stats", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp, ImVec2(tableW, 0))) {
        auto row = [&](const char* name, const std::string& value) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        row("Nombre de valeurs", std::to_string(s.n));
        row("Moyenne", formatNumber(s.mean, 6) + unit);
        row("Écart-type expérimental", formatNumber(s.stddev, 4) + unit);
        row("Incertitude-type (type A)", formatNumber(s.stdUncertainty, 3) + unit);
        if (std::isfinite(s.ci95)) row("Résultat (95 %)", formatWithUncertainty(s.mean, s.ci95) + unit);
        // meaningless for a quantity that averages to zero
        if (std::isfinite(s.stddev) && std::fabs(s.mean) > 3 * s.stdUncertainty)
            row("Coefficient de variation", formatNumber(100 * s.stddev / std::fabs(s.mean), 3) + " %");
        row("Médiane", formatNumber(s.median, 6) + unit);
        row("Minimum", formatNumber(s.min, 6) + unit);
        row("Maximum", formatNumber(s.max, 6) + unit);
        row("Quartiles", formatNumber(s.q1, 5) + " ; " + formatNumber(s.q3, 5));
        ImGui::EndTable();
    }
    ImGui::End();
}

} // namespace exao
