// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// "Graphe" panel: curves of the current page (or of all pages), error bars,
// the model, and two measuring cursors.
#include <algorithm>
#include <cmath>

#include "App.h"
#include "imgui.h"
#include "implot.h"

namespace exao {

namespace {
std::string axisLabel(const Document& doc, const std::string& name) {
    const Quantity* q = doc.find(name);
    return q ? q->label() : name;
}

// Linear interpolation of y at x on the points sorted by abscissa.
double interpolate(const Column& xs, const Column& ys, double x) {
    double best = Value::nan(), bestGap = INFINITY;
    for (size_t i = 0; i + 1 < xs.size() && i + 1 < ys.size(); ++i) {
        double a = xs[i], b = xs[i + 1];
        if (!std::isfinite(a) || !std::isfinite(b) || a == b) continue;
        if ((x >= a && x <= b) || (x >= b && x <= a)) {
            double gap = std::fabs(b - a);
            if (gap < bestGap) { bestGap = gap; best = ys[i] + (x - a) / (b - a) * (ys[i + 1] - ys[i]); }
        }
    }
    return best;
}
} // namespace

void drawGraphPanel(App& app) {
    if (!ImGui::Begin("Graphe")) { ImGui::End(); return; }
    Page& p = app.cur();
    std::vector<std::string> cols = app.doc.columnNames(p);

    // ---- toolbar
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Abscisse");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    if (ImGui::BeginCombo("##x", app.graphX.c_str())) {
        for (auto& c : cols)
            if (ImGui::Selectable(c.c_str(), c == app.graphX)) {
                app.graphX = c;
                app.fitView = true;
                app.cursorsPlaced = false;
                app.parseModel();
            }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    std::string ys;
    for (auto& c : app.curves) ys += (ys.empty() ? "" : ", ") + c.y;
    if (ImGui::Button(("Ordonnées : " + (ys.empty() ? std::string("—") : ys)).c_str())) ImGui::OpenPopup("ordonnees");
    if (ImGui::BeginPopup("ordonnees")) {
        ImGui::TextDisabled("Grandeurs tracées (axe de droite en option)");
        for (auto& c : cols) {
            if (c == app.graphX) continue;
            auto it = std::find_if(app.curves.begin(), app.curves.end(),
                                   [&](const GraphCurve& g) { return g.y == c; });
            bool on = it != app.curves.end();
            ImGui::PushID(c.c_str());
            if (ImGui::Checkbox(c.c_str(), &on)) {
                if (on) app.curves.push_back({c, false});
                else app.curves.erase(it);
                app.fitView = true;
                it = std::find_if(app.curves.begin(), app.curves.end(),
                                  [&](const GraphCurve& g) { return g.y == c; });
            }
            if (it != app.curves.end()) {
                ImGui::SameLine(160);
                if (ImGui::Checkbox("à droite", &it->rightAxis)) app.fitView = true;
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(105);
    ImGui::Combo("##style", &app.graphStyle, "Points\0Lignes\0Points + lignes\0");
    ImGui::SameLine();
    if (ImGui::Button("Options")) ImGui::OpenPopup("gopts");
    if (ImGui::BeginPopup("gopts")) {
        if (ImGui::Checkbox("Abscisse logarithmique", &app.logX)) { app.fitView = true; app.updateModelCurve(); }
        if (ImGui::Checkbox("Ordonnée logarithmique", &app.logY)) app.fitView = true;
        ImGui::Checkbox("Barres d'incertitude", &app.errorBars);
        if (ImGui::Checkbox("Superposer toutes les pages", &app.allPages)) app.fitView = true;
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Curseurs", &app.cursors)) app.cursorsPlaced = false;
    ImGui::SameLine();
    if (ImGui::Button("Échelle auto")) app.fitView = true;

    if (app.graphX.empty() || app.curves.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("Choisir une abscisse et au moins une ordonnée.");
        ImGui::End();
        return;
    }

    bool anyRight = false;
    for (auto& c : app.curves) anyRight |= c.rightAxis;
    std::string yLabel, y2Label;
    for (auto& c : app.curves) {
        std::string& dst = c.rightAxis ? y2Label : yLabel;
        dst += (dst.empty() ? "" : ", ") + axisLabel(app.doc, c.y);
    }
    float cursorH = app.cursors ? ImGui::GetTextLineHeightWithSpacing() * 2 + 6 : 0;
    ImVec2 size(-1, std::max(120.0f, ImGui::GetContentRegionAvail().y - cursorH));
    if (app.fitView) ImPlot::SetNextAxesToFit();
    std::string cursorText;
    if (ImPlot::BeginPlot("##graphe", size, ImPlotFlags_NoTitle)) {
        app.fitView = false;
        ImPlot::SetupAxes(axisLabel(app.doc, app.graphX).c_str(), yLabel.c_str());
        if (anyRight) ImPlot::SetupAxis(ImAxis_Y2, y2Label.c_str(), ImPlotAxisFlags_AuxDefault);
        if (app.logX) ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
        if (app.logY) {
            ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
            if (anyRight) ImPlot::SetupAxisScale(ImAxis_Y2, ImPlotScale_Log10);
        }
        ImPlot::SetupLegend(ImPlotLocation_NorthEast);

        int color = 0;
        size_t firstPage = app.allPages ? 0 : (size_t)app.page;
        size_t lastPage = app.allPages ? app.doc.pages.size() : (size_t)app.page + 1;
        for (size_t pi = firstPage; pi < lastPage; ++pi) {
            const Page& pg = app.doc.pages[pi];
            Column x = pg.column(app.graphX);
            if (x.empty()) continue;
            Column ux = app.errorBars ? pg.uncertainty(app.graphX) : Column();
            for (auto& c : app.curves) {
                Column y = pg.column(c.y);
                if (y.size() != x.size()) continue;
                ImPlot::SetAxes(ImAxis_X1, c.rightAxis ? ImAxis_Y2 : ImAxis_Y1);
                std::string label = c.y + (app.allPages ? " — " + pg.name : "");
                ImVec4 col = ImPlot::GetColormapColor(color++);
                ImPlotSpec spec;
                spec.LineColor = col;
                spec.MarkerFillColor = col;
                spec.MarkerLineColor = col;
                if (app.graphStyle != 0) {
                    spec.LineWeight = 1.6f;
                    spec.Marker = app.graphStyle == 2 ? ImPlotMarker_Circle : ImPlotMarker_None;
                    spec.MarkerSize = 3;
                    ImPlot::PlotLine(label.c_str(), x.data(), y.data(), (int)x.size(), spec);
                } else {
                    spec.Marker = ImPlotMarker_Circle;
                    spec.MarkerSize = x.size() > 400 ? 2.0f : 3.5f;
                    ImPlot::PlotScatter(label.c_str(), x.data(), y.data(), (int)x.size(), spec);
                }
                if (app.errorBars) {
                    Column uy = pg.uncertainty(c.y);
                    ImPlotSpec es;
                    es.LineColor = col;
                    es.Size = 3;
                    if (uy.size() == x.size())
                        ImPlot::PlotErrorBars(label.c_str(), x.data(), y.data(), uy.data(), (int)x.size(), es);
                    if (ux.size() == x.size()) {
                        es.Flags = ImPlotErrorBarsFlags_Horizontal;
                        ImPlot::PlotErrorBars(label.c_str(), x.data(), y.data(), ux.data(), (int)x.size(), es);
                    }
                }
            }
        }
        // the model, on the axis of the quantity it describes
        if (!app.modelX.empty() && app.modelXName == app.graphX) {
            for (auto& c : app.curves)
                if (c.y == app.modelYName) {
                    ImPlot::SetAxes(ImAxis_X1, c.rightAxis ? ImAxis_Y2 : ImAxis_Y1);
                    ImPlotSpec ms;
                    ms.LineColor = ImVec4(0.85f, 0.15f, 0.15f, 1);
                    ms.LineWeight = 2.0f;
                    ImPlot::PlotLine("modèle", app.modelX.data(), app.modelY.data(), (int)app.modelX.size(), ms);
                }
        }
        ImPlot::SetAxes(ImAxis_X1, ImAxis_Y1);

        if (app.cursors) {
            ImPlotRect lim = ImPlot::GetPlotLimits(ImAxis_X1, ImAxis_Y1);
            if (!app.cursorsPlaced) {
                app.cursorA = lim.X.Min + 0.25 * (lim.X.Max - lim.X.Min);
                app.cursorB = lim.X.Min + 0.75 * (lim.X.Max - lim.X.Min);
                app.cursorsPlaced = true;
            }
            ImPlot::DragLineX(1, &app.cursorA, ImVec4(0.1f, 0.5f, 0.1f, 1), 1.5f);
            ImPlot::DragLineX(2, &app.cursorB, ImVec4(0.55f, 0.2f, 0.7f, 1), 1.5f);
            const std::string& yn = app.curves[0].y;
            Column x = p.column(app.graphX), y = p.column(yn);
            double ya = interpolate(x, y, app.cursorA), yb = interpolate(x, y, app.cursorB);
            char buf[320];
            double dx = app.cursorB - app.cursorA, dy = yb - ya;
            std::snprintf(buf, sizeof buf,
                          "Curseur 1 : %s = %.5g   %s = %.5g        Curseur 2 : %s = %.5g   %s = %.5g\n"
                          "Écarts : Δ%s = %.5g   Δ%s = %.5g   pente = %.5g   1/Δ%s = %.5g",
                          app.graphX.c_str(), app.cursorA, yn.c_str(), ya, app.graphX.c_str(), app.cursorB,
                          yn.c_str(), yb, app.graphX.c_str(), dx, yn.c_str(), dy, dx != 0 ? dy / dx : NAN,
                          app.graphX.c_str(), dx != 0 ? 1 / dx : NAN);
            cursorText = buf;
        }
        ImPlot::EndPlot();
    }
    if (app.cursors) ImGui::TextUnformatted(cursorText.c_str());
    ImGui::End();
}

} // namespace exao
