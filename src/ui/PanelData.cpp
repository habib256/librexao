// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// "Grandeurs" (table of values, pages, parameters) and "Expressions" panels.
#include <algorithm>
#include <cmath>
#include <set>

#include "App.h"
#include "imgui.h"
#include "imgui_stdlib.h"

namespace exao {

namespace {
struct QuantityEditor {
    bool open = false;
    bool isNew = false;
    std::string original;
    Quantity q;
    std::string error;
} g_edit;

std::set<size_t> g_selectedRows;
bool g_showUncertainty = false;
bool g_needRecompute = false;

void openEditor(const Quantity* q, Kind kind = Kind::Experimental) {
    g_edit = QuantityEditor();
    g_edit.open = true;
    g_edit.isNew = q == nullptr;
    if (q) { g_edit.q = *q; g_edit.original = q->name; }
    else g_edit.q.kind = kind;
}

void drawEditor(App& app) {
    if (g_edit.open) { ImGui::OpenPopup("Grandeur"); g_edit.open = false; }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Grandeur", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    Quantity& q = g_edit.q;
    bool calc = q.kind == Kind::Calculated;
    ImGui::PushItemWidth(260);
    if (calc) {
        ImGui::Text("Grandeur calculée : %s", q.name.c_str());
        ImGui::TextDisabled("Son nom et son unité se modifient dans les expressions.");
    } else {
        if (g_edit.isNew && ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputText("Nom", &q.name);
        ImGui::InputText("Unité", &q.unit);
        if (g_edit.isNew) {
            int k = q.kind == Kind::Parameter ? 1 : 0;
            ImGui::RadioButton("Variable (une valeur par ligne)", &k, 0);
            ImGui::RadioButton("Paramètre (une valeur par page)", &k, 1);
            q.kind = k ? Kind::Parameter : Kind::Experimental;
        }
        ImGui::InputText("Incertitude-type", &q.uncertainty);
        ImGui::TextDisabled("Exemples : 0.02   ou   0.01*%s   ou   0.5+0.02*%s",
                            q.name.empty() ? "x" : q.name.c_str(), q.name.empty() ? "x" : q.name.c_str());
    }
    ImGui::InputText("Signification", &q.meaning);
    ImGui::SliderInt("Chiffres significatifs", &q.digits, 1, 10);
    ImGui::PopItemWidth();
    if (!g_edit.error.empty()) ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1), "%s", g_edit.error.c_str());
    ImGui::Spacing();
    bool ok = ImGui::Button("Valider") || (ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::IsAnyItemActive());
    if (ok) {
        try {
            if (!q.uncertainty.empty() && q.uncertainty.find_first_not_of(" \t") != std::string::npos)
                Expr check(q.uncertainty);
            if (g_edit.isNew) {
                app.doc.addQuantity(q);
            } else {
                if (!calc) app.doc.renameQuantity(g_edit.original, q.name);
                Quantity* dst = app.doc.find(q.name);
                if (dst) {
                    if (!calc) { dst->unit = q.unit; dst->uncertainty = q.uncertainty; }
                    dst->meaning = q.meaning;
                    dst->digits = q.digits;
                }
                app.doc.modified = true;
            }
            app.changed();
            ImGui::CloseCurrentPopup();
        } catch (const ExprError& e) {
            g_edit.error = e.what();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Annuler") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    if (!g_edit.isNew && !calc) {
        ImGui::SameLine(0, 40);
        if (ImGui::Button("Supprimer la grandeur")) {
            app.doc.removeQuantity(g_edit.original);
            app.changed();
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

void drawPageBar(App& app) {
    Page& p = app.cur();
    ImGui::SetNextItemWidth(170);
    if (ImGui::BeginCombo("##page", p.name.c_str())) {
        for (int i = 0; i < (int)app.doc.pages.size(); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(app.doc.pages[(size_t)i].name.c_str(), i == app.page)) {
                app.page = i;
                g_selectedRows.clear();
                app.fitView = true;
                app.changed();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("+ Page")) {
        app.doc.addPage();
        app.page = (int)app.doc.pages.size() - 1;
        g_selectedRows.clear();
        app.changed();
    }
    ImGui::SetItemTooltip("Nouvelle série de mesures, avec les mêmes grandeurs");
    ImGui::SameLine();
    if (ImGui::Button("Page…")) ImGui::OpenPopup("pageprops");
    if (ImGui::BeginPopup("pageprops")) {
        Page& cp = app.cur();
        ImGui::SetNextItemWidth(240);
        if (ImGui::InputText("Nom", &cp.name)) app.doc.modified = true;
        if (ImGui::InputTextMultiline("Commentaire", &cp.comment, ImVec2(240, 60))) app.doc.modified = true;
        ImGui::BeginDisabled(app.doc.pages.size() < 2);
        if (ImGui::Button("Supprimer cette page")) {
            app.doc.removePage((size_t)app.page);
            app.page = std::max(0, app.page - 1);
            g_selectedRows.clear();
            app.changed();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    // second row: what acts on the table itself
    if (ImGui::Button("+ Grandeur")) openEditor(nullptr);
    ImGui::SameLine();
    ImGui::BeginDisabled(g_selectedRows.empty());
    if (ImGui::Button("Suppr. lignes")) {
        app.doc.deleteRows(app.cur(), std::vector<size_t>(g_selectedRows.begin(), g_selectedRows.end()));
        g_selectedRows.clear();
        app.changed();
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Cliquer sur les numéros de ligne pour les sélectionner");
    ImGui::SameLine();
    if (ImGui::Button("Trier")) ImGui::OpenPopup("tri");
    if (ImGui::BeginPopup("tri")) {
        ImGui::TextDisabled("Trier les lignes selon :");
        for (auto& n : app.doc.names(Kind::Experimental))
            if (ImGui::Selectable(n.c_str())) {
                app.doc.sortBy(app.cur(), n);
                g_selectedRows.clear();
                app.changed();
            }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::Checkbox("u(x)", &g_showUncertainty);
    ImGui::SetItemTooltip("Afficher les colonnes d'incertitude-type");
}

void drawTable(App& app) {
    Page& p = app.cur();
    std::vector<std::string> cols = app.doc.columnNames(p);
    // calculated quantities in error are shown too, so the message is visible
    for (auto& q : app.doc.quantities)
        if (q.kind == Kind::Calculated && p.errors.count(q.name) && !p.calc.count(q.name)) cols.push_back(q.name);
    if (cols.empty()) {
        ImGui::TextDisabled("Aucune grandeur : utiliser « + Grandeur » ou lancer une acquisition.");
        return;
    }
    struct Col { const Quantity* q; Column data, u; bool editable; bool isU; };
    std::vector<Col> view;
    for (auto& n : cols) {
        const Quantity* q = app.doc.find(n);
        if (!q) continue;
        Col c{q, p.column(n), {}, q->kind == Kind::Experimental, false};
        view.push_back(c);
        if (g_showUncertainty) {
            Column u = p.uncertainty(n);
            if (!u.empty()) view.push_back(Col{q, u, {}, false, true});
        }
    }
    size_t rows = p.rows();
    ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                            ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuter |
                            ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit;
    float avail = ImGui::GetContentRegionAvail().y;
    bool hasParams = !app.doc.names(Kind::Parameter).empty();
    for (auto& k : p.calc) if (k.second.scalar) hasParams = true;
    float tableH = hasParams ? std::max(120.0f, avail * 0.68f) : avail;
    if (!ImGui::BeginTable("valeurs", (int)view.size() + 1, flags, ImVec2(0, tableH))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    float numW = ImGui::CalcTextSize("00000").x + 8;
    ImGui::TableSetupColumn("n°", ImGuiTableColumnFlags_NoResize | ImGuiTableColumnFlags_WidthFixed, numW);
    float cellW = ImGui::GetFontSize() * 5.6f;
    for (auto& c : view) {
        std::string head = c.isU ? "u(" + c.q->name + ")" : c.q->name;
        if (!c.q->unit.empty()) head += " (" + c.q->unit + ")";
        ImGui::TableSetupColumn(head.c_str(), ImGuiTableColumnFlags_WidthFixed, cellW);
    }
    // header: a click opens the quantity editor
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    ImGui::TableSetColumnIndex(0);
    ImGui::TableHeader("n°");
    for (size_t c = 0; c < view.size(); ++c) {
        ImGui::TableSetColumnIndex((int)c + 1);
        ImGui::PushID((int)c);
        const char* name = ImGui::TableGetColumnName((int)c + 1);
        bool err = p.errors.count(view[c].q->name) != 0;
        if (err) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.1f, 0.1f, 1));
        else if (!view[c].editable) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.1f, 0.35f, 0.7f, 1));
        ImGui::TableHeader(name);
        if (err || !view[c].editable) ImGui::PopStyleColor();
        if (ImGui::IsItemClicked() && !view[c].isU) openEditor(view[c].q);
        if (ImGui::IsItemHovered()) {
            if (err) ImGui::SetTooltip("%s", p.errors.at(view[c].q->name).c_str());
            else if (view[c].isU) ImGui::SetTooltip("Incertitude-type de %s", view[c].q->name.c_str());
            else ImGui::SetTooltip("%s\nCliquer pour modifier le nom, l'unité, l'incertitude…",
                                   view[c].q->kind == Kind::Calculated ? "Grandeur calculée" : "Grandeur expérimentale");
        }
        ImGui::PopID();
    }
    ImGuiListClipper clipper;
    clipper.Begin((int)rows + 1);   // one empty line at the end, for typing new values
    char buf[64];
    while (clipper.Step()) {
        for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            ImGui::TableNextRow();
            ImGui::PushID(r);
            ImGui::TableSetColumnIndex(0);
            if ((size_t)r < rows) {
                std::snprintf(buf, sizeof buf, "%d", r);
                bool sel = g_selectedRows.count((size_t)r) != 0;
                if (ImGui::Selectable(buf, sel)) {
                    if (sel) g_selectedRows.erase((size_t)r);
                    else g_selectedRows.insert((size_t)r);
                }
            } else {
                ImGui::TextDisabled("+");
            }
            for (size_t c = 0; c < view.size(); ++c) {
                ImGui::TableSetColumnIndex((int)c + 1);
                double v = (size_t)r < view[c].data.size() ? view[c].data[(size_t)r] : Value::nan();
                std::string text = formatNumber(v, view[c].q->digits);
                if (!view[c].editable) {
                    if ((size_t)r < rows) ImGui::TextDisabled("%s", text.c_str());
                    continue;
                }
                ImGui::PushID((int)c);
                std::snprintf(buf, sizeof buf, "%s", text.c_str());
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3, 1));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
                if (ImGui::InputText("##v", buf, sizeof buf, ImGuiInputTextFlags_AutoSelectAll)) {
                    std::string typed = buf;
                    double nv = parseNumber(typed);
                    bool blank = typed.find_first_not_of(" \t") == std::string::npos;
                    if (std::isfinite(nv) || (blank && (size_t)r < rows)) {
                        app.doc.setCell(p, view[c].q->name, (size_t)r, blank ? Value::nan() : nv);
                        g_needRecompute = true;
                    }
                }
                ImGui::PopStyleColor();
                ImGui::PopStyleVar(2);
                ImGui::PopID();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

void drawParameters(App& app) {
    Page& p = app.cur();
    std::vector<const Quantity*> list;
    for (auto& q : app.doc.quantities) {
        if (q.kind == Kind::Parameter) list.push_back(&q);
        else if (q.kind == Kind::Calculated) {
            auto it = p.calc.find(q.name);
            if (it != p.calc.end() && it->second.scalar) list.push_back(&q);
        }
    }
    if (list.empty()) return;
    ImGui::SeparatorText("Paramètres et constantes de la page");
    if (!ImGui::BeginTable("params", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                            ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY))
        return;
    ImGui::TableSetupColumn("Nom");
    ImGui::TableSetupColumn("Valeur");
    ImGui::TableSetupColumn("Incertitude");
    ImGui::TableSetupColumn("Unité");
    ImGui::TableHeadersRow();
    char buf[64];
    for (auto* q : list) {
        ImGui::TableNextRow();
        ImGui::PushID(q->name.c_str());
        ImGui::TableNextColumn();
        if (ImGui::Selectable(q->name.c_str())) openEditor(q);
        ImGui::TableNextColumn();
        if (q->kind == Kind::Parameter) {
            std::snprintf(buf, sizeof buf, "%s", formatNumber(p.params[q->name], 10).c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##pv", buf, sizeof buf, ImGuiInputTextFlags_AutoSelectAll)) {
                double nv = parseNumber(buf);
                if (std::isfinite(nv)) { p.params[q->name] = nv; app.doc.modified = true; g_needRecompute = true; }
            }
        } else {
            ImGui::TextDisabled("%s", formatNumber(p.calc[q->name].s, q->digits + 2).c_str());
        }
        ImGui::TableNextColumn();
        auto u = p.u.find(q->name);
        if (u != p.u.end()) ImGui::TextDisabled("%s", formatNumber(u->second.at(0), 2).c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(q->unit.c_str());
        ImGui::PopID();
    }
    ImGui::EndTable();
}
} // namespace

void drawDataPanel(App& app) {
    if (!ImGui::Begin("Grandeurs")) { ImGui::End(); return; }
    drawPageBar(app);
    drawTable(app);
    drawParameters(app);
    drawEditor(app);
    // heavy recomputation waits for the end of the keystrokes
    if (g_needRecompute && !ImGui::IsAnyItemActive()) {
        g_needRecompute = false;
        app.changed();
    }
    ImGui::End();
}

void drawExpressionsPanel(App& app) {
    if (!ImGui::Begin("Expressions")) { ImGui::End(); return; }
    bool apply = ImGui::Button(app.memoDirty ? "Mettre à jour (F2) *" : "Mettre à jour (F2)");
    if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) apply = true;
    ImGui::SameLine();
    if (ImGui::SmallButton("?")) app.showFunctions = true;
    ImGui::SetItemTooltip("Fonctions et syntaxe");
    ImGui::SameLine();
    ImGui::TextDisabled("ex. :  v=diff(x,t)_m/s");
    float errH = app.doc.memoErrors.empty()
                     ? 0.0f
                     : std::min(3.0f, (float)app.doc.memoErrors.size()) * ImGui::GetTextLineHeightWithSpacing() + 4;
    ImVec2 size(-FLT_MIN, std::max(60.0f, ImGui::GetContentRegionAvail().y - errH));
    if (ImGui::InputTextMultiline("##memo", &app.memoEdit, size, ImGuiInputTextFlags_AllowTabInput))
        app.memoDirty = true;
    if (apply) {
        app.doc.memo = app.memoEdit;
        app.doc.modified = true;
        app.memoDirty = false;
        app.changed();
        if (app.doc.memoErrors.empty()) app.setStatus("Expressions mises à jour.");
        else app.setStatus(std::to_string(app.doc.memoErrors.size()) + " erreur(s) dans les expressions.", true);
    }
    for (size_t i = 0; i < app.doc.memoErrors.size() && i < 3; ++i)
        ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1), "%s", app.doc.memoErrors[i].c_str());
    ImGui::End();
}

} // namespace exao
