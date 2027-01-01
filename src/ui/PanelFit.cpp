// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// "Modélisation" panel: model text, parameters, adjustment and its results.
#include <algorithm>
#include <cmath>

#include "App.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "implot.h"

namespace exao {

void drawFitPanel(App& app) {
    if (!ImGui::Begin("Modélisation")) { ImGui::End(); return; }
    std::string yDefault = app.curves.empty() ? "y" : app.curves[0].y;
    std::string xDefault = app.graphX.empty() ? "x" : app.graphX;

    ImGui::SetNextItemWidth(230);
    if (ImGui::BeginCombo("##predef", "Modèles prédéfinis")) {
        for (auto& m : predefinedModels()) {
            std::string text = instantiate(m.pattern, xDefault, yDefault);
            if (ImGui::Selectable(m.name)) {
                app.modelText = text;
                app.fitParams.clear();
                app.fitHasResult = false;
                app.parseModel();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", text.c_str(), m.help);
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("ou écrire :  %s(%s) = a*%s + b     %s' = -%s/tau", yDefault.c_str(), xDefault.c_str(),
                        xDefault.c_str(), yDefault.c_str(), yDefault.c_str());

    ImGui::SetNextItemWidth(-140);
    bool entered = ImGui::InputTextWithHint("##modele", "modèle, par exemple  y(x) = a*x + b", &app.modelText,
                                            ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemDeactivatedAfterEdit() || entered) {
        app.fitHasResult = false;
        app.parseModel();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(app.modelText.empty());
    if (ImGui::Button("Ajuster", ImVec2(120, 0)) || entered) app.runFit();
    ImGui::EndDisabled();

    if (!app.fitError.empty()) ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1), "%s", app.fitError.c_str());

    if (!app.fitParams.empty()) {
        bool edited = false;
        if (ImGui::BeginTable("fitparams", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                                  ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Paramètre", 0, 1.0f);
            ImGui::TableSetupColumn("Valeur", 0, 2.0f);
            ImGui::TableSetupColumn("Fixé", 0, 0.6f);
            ImGui::TableSetupColumn("Résultat (intervalle de confiance à 95 %)", 0, 4.0f);
            ImGui::TableHeadersRow();
            for (auto& fp : app.fitParams) {
                ImGui::TableNextRow();
                ImGui::PushID(fp.name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(fp.name.c_str());
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputDouble("##v", &fp.value, 0, 0, "%.6g")) edited = true;
                ImGui::TableNextColumn();
                ImGui::Checkbox("##f", &fp.fixed);
                ImGui::TableNextColumn();
                if (app.fitHasResult) {
                    if (fp.fixed) ImGui::TextDisabled("%s (imposé)", formatNumber(fp.value, 6).c_str());
                    else if (!std::isfinite(fp.ci95)) ImGui::TextDisabled("%s ± ?", formatNumber(fp.value, 6).c_str());
                    else {
                        ImGui::Text("%s", formatWithUncertainty(fp.value, fp.ci95).c_str());
                        // a parameter no larger than its interval is not significant
                        if (std::fabs(fp.value) < fp.ci95) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(0.8f, 0.45f, 0.0f, 1), "(non significatif)");
                        }
                        if (ImGui::IsItemHovered() || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip("incertitude-type u = %s", formatNumber(fp.u, 3).c_str());
                    }
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (edited) {   // the curve follows the values typed by hand
            app.fitHasResult = false;
            app.updateModelCurve();
        }
        if (ImGui::SmallButton("Valeurs initiales automatiques")) {
            app.fitParams.clear();
            app.fitHasResult = false;
            app.parseModel();
        }
        ImGui::SameLine();
        ImGui::Checkbox("Pondérer par les incertitudes", &app.fitUseUncertainty);
        ImGui::SetItemTooltip("Utilise les incertitudes-types saisies pour l'abscisse et l'ordonnée,\n"
                              "et affiche le χ² réduit.");
        ImGui::SameLine();
        ImGui::Checkbox("Résidus", &app.fitShowResiduals);
        ImGui::SameLine();
        bool limited = app.fitFrom != app.fitTo;
        if (ImGui::Checkbox("Entre les curseurs", &limited)) {
            if (limited && app.cursors && app.cursorsPlaced) { app.fitFrom = app.cursorA; app.fitTo = app.cursorB; }
            else if (limited) app.setStatus("Activer d'abord les curseurs du graphe pour borner la modélisation.", true);
            else app.fitFrom = app.fitTo = 0;
            app.fitHasResult = false;
        }
        if (limited) {
            ImGui::SameLine();
            ImGui::TextDisabled("[%.4g ; %.4g]", std::min(app.fitFrom, app.fitTo), std::max(app.fitFrom, app.fitTo));
        }
    }

    if (app.fitHasResult) {
        const FitResult& r = app.fitResult;
        ImGui::Separator();
        std::string line = "Écart relatif : " + formatNumber(r.relError, 3) + " %     écart-type résiduel : " +
                           formatNumber(r.sigma, 3) + "     R² = " + formatNumber(r.r2, 5) + "     " +
                           std::to_string(r.n) + " points";
        ImGui::TextUnformatted(line.c_str());
        if (std::isfinite(r.chi2Reduced)) {
            ImGui::Text("χ² réduit = %s", formatNumber(r.chi2Reduced, 3).c_str());
            ImGui::SameLine();
            if (r.chi2Reduced > 3) ImGui::TextColored(ImVec4(0.8f, 0.45f, 0, 1), "modèle inadapté ou incertitudes sous-estimées");
            else if (r.chi2Reduced < 0.2) ImGui::TextColored(ImVec4(0.8f, 0.45f, 0, 1), "incertitudes probablement surestimées");
            else ImGui::TextDisabled("compatible avec les incertitudes annoncées");
        }
        for (auto& w : r.warnings) ImGui::TextColored(ImVec4(0.8f, 0.45f, 0, 1), "%s", w.c_str());
        if (app.fitShowResiduals && !r.x.empty()) {
            if (ImPlot::BeginPlot("##residus", ImVec2(-1, std::max(110.0f, ImGui::GetContentRegionAvail().y)),
                                  ImPlotFlags_NoTitle | ImPlotFlags_NoLegend)) {
                ImPlot::SetupAxes(app.modelXName.c_str(), "résidus", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
                ImPlotSpec spec;
                spec.Marker = ImPlotMarker_Circle;
                spec.MarkerSize = 2.5f;
                ImPlot::PlotScatter("résidus", r.x.data(), r.residuals.data(), (int)r.x.size(), spec);
                double zero[1] = {0.0};
                ImPlotSpec zs;
                zs.Flags = ImPlotInfLinesFlags_Horizontal;
                zs.LineColor = ImVec4(0.5f, 0.5f, 0.5f, 1);
                ImPlot::PlotInfLines("zéro", zero, 1, zs);
                ImPlot::EndPlot();
            }
        }
    } else if (app.fitParams.empty() && app.fitError.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped(
            "Choisir un modèle prédéfini ou écrire le sien. Les noms qui ne sont pas des grandeurs du "
            "document deviennent les paramètres à ajuster. Une équation différentielle s'écrit "
            "y' = … ou y'' = … : la dérivée est prise par rapport à l'abscisse du graphe.");
    }
    ImGui::End();
}

} // namespace exao
