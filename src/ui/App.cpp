// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "App.h"

#include <algorithm>
#include <cmath>

#include "FileIO.h"
#include "imgui.h"
#include "imgui_internal.h"   // DockBuilder
#include "implot.h"

namespace exao {

namespace {
std::function<void()> g_pending;      // action waiting for the "unsaved changes" answer
bool g_askUnsaved = false;
bool g_dark = false;
float g_fontScale = 1.0f;
float g_dpi = 1.0f;

std::string baseName(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

// Runs `action` now, or after the user has decided what to do with unsaved work.
void guarded(App& app, std::function<void()> action) {
    if (app.doc.modified) {
        g_pending = std::move(action);
        g_askUnsaved = true;
    } else {
        action();
    }
}

const std::vector<std::string> kDocExt = {"exao", "rw3", "txt", "csv", "tsv", "dat"};

void askOpen(App& app) {
    filedialog::open("Ouvrir", false, kDocExt, "", [&app](const std::string& p) { app.openPath(p); });
}
void askSaveAs(App& app, std::function<void()> then = {}) {
    std::string name = app.path.empty() ? "mesures.exao" : baseName(app.path);
    size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && name.substr(dot) != ".exao" && name.substr(dot) != ".rw3")
        name = name.substr(0, dot) + ".exao";
    filedialog::open("Enregistrer sous", true, {"exao", "rw3"}, name, [&app, then](const std::string& p) {
        app.savePath(p);
        if (then && !app.doc.modified) then();
    });
}
void save(App& app, std::function<void()> then = {}) {
    bool native = app.path.size() > 5 && app.path.substr(app.path.size() - 5) == ".exao";
    if (app.path.empty() || !native) { askSaveAs(app, then); return; }
    app.savePath(app.path);
    if (then && !app.doc.modified) then();
}
} // namespace

Page& App::cur() {
    if (doc.pages.empty()) doc.pages.push_back(Page("Page 1"));
    page = std::max(0, std::min(page, (int)doc.pages.size() - 1));
    return doc.pages[(size_t)page];
}

void App::setStatus(const std::string& message, bool error) {
    status = message;
    statusIsError = error;
}

void App::changed() {
    doc.recompute();
    Page& p = cur();
    std::vector<std::string> cols = doc.columnNames(p);
    if (!contains(cols, graphX)) graphX = cols.empty() ? "" : cols[0];
    curves.erase(std::remove_if(curves.begin(), curves.end(),
                                [&](const GraphCurve& c) { return !contains(cols, c.y); }),
                 curves.end());
    if (curves.empty())
        for (auto& c : cols)
            if (c != graphX) { curves.push_back({c, false}); break; }
    if (!contains(cols, fourierY)) fourierY = curves.empty() ? "" : curves[0].y;
    if (!p.has(statsName)) statsName = curves.empty() ? graphX : curves[0].y;
    updateModelCurve();
}

void App::newDocument() {
    doc = Document();
    path.clear();
    page = 0;
    memoEdit.clear();
    memoDirty = false;
    modelText.clear();
    fitParams.clear();
    fitHasResult = false;
    fitError.clear();
    modelX.clear();
    modelY.clear();
    curves.clear();
    graphX.clear();
    fitView = true;
    Quantity t; t.name = "t"; t.unit = "s";
    Quantity y; y.name = "y"; y.unit = "";
    doc.addQuantity(t);
    doc.addQuantity(y);
    doc.modified = false;
    changed();
    setStatus("Nouveau document : saisir les mesures dans le tableau, ou lancer une acquisition.");
}

void App::openPath(const std::string& p) {
    try {
        Document d = loadDocument(p);
        doc = std::move(d);
        path = p;
        page = 0;
        memoEdit = doc.memo;
        memoDirty = false;
        modelText = doc.modelText;
        fitParams.clear();
        fitHasResult = false;
        fitError.clear();
        curves.clear();
        graphX.clear();
        fitView = true;
        changed();
        if (!modelText.empty()) parseModel();
        setStatus("Ouvert : " + baseName(p) + " (" + std::to_string(doc.pages.size()) + " page(s))");
    } catch (const std::exception& e) {
        setStatus(e.what(), true);
    }
}

void App::importPath(const std::string& p) {
    try {
        importInto(doc, p);
        page = (int)doc.pages.size() - 1;
        fitView = true;
        changed();
        setStatus("Importé : " + baseName(p));
    } catch (const std::exception& e) {
        setStatus(e.what(), true);
    }
}

void App::savePath(const std::string& p) {
    try {
        doc.memo = memoEdit;
        doc.modelText = modelText;
        saveDocument(doc, p);
        bool isRw3 = p.size() > 4 && p.substr(p.size() - 4) == ".rw3";
        bool isTable = !isRw3 && !(p.size() > 5 && p.substr(p.size() - 5) == ".exao");
        if (!isTable) path = p;
        filedialog::deliver(p);
        setStatus(isRw3 ? "Enregistré au format Regressi : " + baseName(p) +
                              " (grandeurs, expressions et mesures ; pas les incertitudes ni le modèle)"
                        : "Enregistré : " + baseName(p));
    } catch (const std::exception& e) {
        setStatus(e.what(), true);
    }
}

void App::loadExample() {
    doc = Document();
    path.clear();
    page = 0;
    // Damped pendulum: angle against time, with a little noise.
    Column t, th;
    unsigned seed = 7;
    for (int i = 0; i < 240; ++i) {
        seed = seed * 1664525u + 1013904223u;
        double noise = (((seed >> 8) & 0xFFFF) / 65535.0 - 0.5) * 0.4;
        double x = i * 0.025;
        t.push_back(x);
        th.push_back(12.0 * std::exp(-x / 3.1) * std::cos(2 * 3.14159265358979 * 0.82 * x) + noise);
    }
    doc.setColumns(doc.pages[0], {"t", "theta"}, {t, th}, {"s", "°"});
    doc.pages[0].name = "Pendule";
    doc.find("theta")->uncertainty = "0.2";
    doc.find("theta")->meaning = "angle";
    memoEdit = "' vitesse angulaire, par dérivation numérique\n"
               "omega=diff(theta,t)_°/s\n"
               "' énergie (unité arbitraire)\n"
               "E=theta^2+(omega/5.15)^2\n";
    doc.memo = memoEdit;
    memoDirty = false;
    modelText = "theta(t) = A*exp(-t/tau)*sin(2*pi*f*t + phi) + B";
    fitParams.clear();
    fitHasResult = false;
    curves.clear();
    graphX = "t";
    curves.push_back({"theta", false});
    fitView = true;
    doc.modified = false;
    changed();
    parseModel();
    setStatus("Exemple chargé : pendule amorti. Ouvrir « Modélisation » et cliquer sur Ajuster.");
}

bool App::parseModel() {
    fitError.clear();
    if (modelText.find_first_not_of(" \t\n") == std::string::npos) {
        fitParams.clear();
        fitHasResult = false;
        updateModelCurve();
        return false;
    }
    try {
        Model m(modelText, doc.allNames());
        if (m.order() > 0) m.setAbscissa(graphX);
        Page& p = cur();
        if (!p.has(m.yName()))
            throw ExprError("« " + m.yName() + " » n'est pas une grandeur du document");
        if (!p.has(m.xName()))
            throw ExprError("« " + m.xName() + " » n'est pas une grandeur du document");
        Column x = p.column(m.xName()), y = p.column(m.yName()), fx, fy;
        for (size_t i = 0; i < x.size() && i < y.size(); ++i)
            if (std::isfinite(x[i]) && std::isfinite(y[i])) { fx.push_back(x[i]); fy.push_back(y[i]); }
        std::map<std::string, double> g = m.guess(fx, fy);
        std::vector<FitParam> next;
        for (auto& name : m.paramNames()) {
            FitParam fp;
            fp.name = name;
            fp.value = g[name];
            for (auto& old : fitParams) if (old.name == name) fp = old;
            next.push_back(fp);
        }
        bool same = next.size() == fitParams.size();
        fitParams = next;
        if (!same) fitHasResult = false;
        fitY = m.yName();
        modelXName = m.xName();
        updateModelCurve();
        return true;
    } catch (const ExprError& e) {
        fitError = e.what();
        modelX.clear();
        modelY.clear();
        return false;
    }
}

void App::runFit() {
    if (!parseModel()) return;
    try {
        Model m(modelText, doc.allNames());
        if (m.order() > 0) m.setAbscissa(graphX);
        Page& p = cur();
        Column x = p.column(m.xName()), y = p.column(m.yName());
        Column ux = fitUseUncertainty ? p.uncertainty(m.xName()) : Column();
        Column uy = fitUseUncertainty ? p.uncertainty(m.yName()) : Column();
        if (fitFrom != fitTo) {
            double lo = std::min(fitFrom, fitTo), hi = std::max(fitFrom, fitTo);
            for (size_t i = 0; i < x.size(); ++i)
                if (!(x[i] >= lo && x[i] <= hi)) x[i] = Value::nan();
        }
        fitResult = m.fit(x, y, ux, uy, fitParams, doc.context(p));
        // A sinusoid is reported with a positive amplitude: A<0 is the same
        // curve as -A with the phase shifted by half a turn.
        FitParam *amp = nullptr, *phi = nullptr;
        for (auto& fp : fitResult.params) {
            if (fp.name == "A") amp = &fp;
            if (fp.name == "phi") phi = &fp;
        }
        if (amp && phi && amp->value < 0 && !amp->fixed && !phi->fixed &&
            modelText.find("A*") != std::string::npos && modelText.find("+ phi)") != std::string::npos) {
            const double pi = 3.14159265358979323846;
            amp->value = -amp->value;
            phi->value = std::remainder(phi->value + pi, 2 * pi);
        }
        fitParams = fitResult.params;
        fitHasResult = true;
        fitError.clear();
        doc.modelText = modelText;
        updateModelCurve();
        setStatus("Modélisation effectuée sur " + std::to_string(fitResult.n) + " points.");
    } catch (const ExprError& e) {
        fitError = e.what();
        fitHasResult = false;
    }
}

void App::updateModelCurve() {
    modelX.clear();
    modelY.clear();
    modelYName.clear();
    if (modelText.find_first_not_of(" \t\n") == std::string::npos) return;
    try {
        Model m(modelText, doc.allNames());
        if (m.order() > 0) m.setAbscissa(graphX);
        Page& p = cur();
        if (!p.has(m.xName()) || !p.has(m.yName())) return;
        Column x = p.column(m.xName());
        double lo = INFINITY, hi = -INFINITY;
        for (double v : x) if (std::isfinite(v)) { lo = std::min(lo, v); hi = std::max(hi, v); }
        if (!(hi > lo)) return;
        if (fitFrom != fitTo && m.order() > 0) {
            lo = std::max(lo, std::min(fitFrom, fitTo));
            hi = std::min(hi, std::max(fitFrom, fitTo));
        }
        const int n = 500;
        bool logGrid = logX && lo > 0;
        for (int i = 0; i < n; ++i) {
            double f = (double)i / (n - 1);
            modelX.push_back(logGrid ? lo * std::pow(hi / lo, f) : lo + (hi - lo) * f);
        }
        std::map<std::string, double> params;
        for (auto& fp : fitParams) params[fp.name] = fp.value;
        for (auto& name : m.paramNames())
            if (!params.count(name)) return;   // parameters not up to date
        modelY = m.compute(modelX, params, doc.context(p));
        modelYName = m.yName();
        modelXName = m.xName();
    } catch (const ExprError&) {
        modelX.clear();
        modelY.clear();
    }
}

void App::transferAcquisition() {
    if (acq.rows() == 0) { setStatus("Aucune mesure à transférer.", true); return; }
    try {
        std::vector<std::string> names;
        for (auto& n : acq.names()) {
            std::string s = isValidName(n) ? n : sanitizeName(n);
            while (contains(names, s)) s += "b";
            names.push_back(s);
        }
        bool empty = doc.pages.size() == 1 && doc.pages[0].rows() == 0;
        // a new document only holds the two starter quantities: replace them
        if (empty && !doc.modified && doc.memo.empty()) {
            for (auto& q : doc.allNames())
                if (!contains(names, q)) doc.removeQuantity(q);
        }
        Page* target = &cur();
        if (!empty && acqToNewPage) {
            target = &doc.addPage();
            page = (int)doc.pages.size() - 1;
        }
        doc.setColumns(*target, names, acq.columns(), acq.units());
        graphX = names[0];
        curves.clear();
        for (size_t i = 1; i < names.size() && i < 4; ++i) curves.push_back({names[i], false});
        fitView = true;
        changed();
        setStatus(std::to_string(acq.rows()) + " mesures transférées dans « " + target->name + " ».");
    } catch (const std::exception& e) {
        setStatus(e.what(), true);
    }
}

// --------------------------------------------------------------- style -----
void applyStyle(float scale) {
    if (scale > 0) g_dpi = scale;
    scale = g_dpi;
    ImGuiStyle style;
    if (g_dark) ImGui::StyleColorsDark(&style);
    else ImGui::StyleColorsLight(&style);
    style.WindowRounding = 4;
    style.FrameRounding = 3;
    style.GrabRounding = 3;
    style.TabRounding = 3;
    style.FramePadding = ImVec2(7, 4);
    style.ItemSpacing = ImVec2(8, 6);
    style.CellPadding = ImVec2(6, 3);
    style.WindowBorderSize = 1;
    style.FrameBorderSize = g_dark ? 0.0f : 1.0f;
    if (!g_dark) {
        style.Colors[ImGuiCol_WindowBg] = ImVec4(0.97f, 0.97f, 0.96f, 1);
        style.Colors[ImGuiCol_FrameBg] = ImVec4(1, 1, 1, 1);
        style.Colors[ImGuiCol_Border] = ImVec4(0.72f, 0.72f, 0.72f, 1);
    }
    style.ScaleAllSizes(scale);
    style.FontScaleMain = scale * g_fontScale;
    ImGui::GetStyle() = style;
    if (ImPlot::GetCurrentContext()) {
        if (g_dark) ImPlot::StyleColorsDark();
        else ImPlot::StyleColorsLight();
    }
}

// ----------------------------------------------------------- menu, dock ----
static void buildLayout(ImGuiID dock) {
    ImGui::DockBuilderRemoveNode(dock);
    ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dock, ImGui::GetMainViewport()->WorkSize);
    ImGuiID left, right, leftBottom, rightBottom;
    ImGui::DockBuilderSplitNode(dock, ImGuiDir_Left, 0.36f, &left, &right);
    ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.32f, &leftBottom, &left);
    ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.36f, &rightBottom, &right);
    ImGui::DockBuilderDockWindow("Grandeurs", left);
    ImGui::DockBuilderDockWindow("Expressions", leftBottom);
    ImGui::DockBuilderDockWindow("Graphe", right);
    ImGui::DockBuilderDockWindow("Fourier", right);
    ImGui::DockBuilderDockWindow("Statistique", right);
    ImGui::DockBuilderDockWindow("Modélisation", rightBottom);
    ImGui::DockBuilderDockWindow("Acquisition", rightBottom);
    ImGui::DockBuilderFinish(dock);
}

void drawMenuAndDock(App& app) {
    ImGuiIO& io = ImGui::GetIO();
    bool mod = io.KeyCtrl || io.KeySuper;
    if (!io.WantTextInput || mod) {
        if (mod && ImGui::IsKeyPressed(ImGuiKey_O, false)) guarded(app, [&app] { askOpen(app); });
        if (mod && ImGui::IsKeyPressed(ImGuiKey_S, false)) save(app);
        if (mod && ImGui::IsKeyPressed(ImGuiKey_N, false)) guarded(app, [&app] { app.newDocument(); });
    }
    if (app.wantQuit) {
        app.wantQuit = false;
        if (app.flash.state() == FlashJob::State::Running)   // a board half written does not work
            app.setStatus("Une carte est en cours de programmation : attendre la fin ou annuler avant de quitter.", true);
        else if (!g_pending) guarded(app, [&app] { app.quitNow = true; });
    }

    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("Fichier")) {
            if (ImGui::MenuItem("Nouveau", "Ctrl+N")) guarded(app, [&app] { app.newDocument(); });
            if (ImGui::MenuItem("Ouvrir…", "Ctrl+O")) guarded(app, [&app] { askOpen(app); });
            if (ImGui::MenuItem("Importer des mesures…"))
                filedialog::open("Importer des mesures (nouvelle page)", false, kDocExt, "",
                                 [&app](const std::string& p) { app.importPath(p); });
            ImGui::Separator();
            if (ImGui::MenuItem("Enregistrer", "Ctrl+S")) save(app);
            if (ImGui::MenuItem("Enregistrer sous…")) askSaveAs(app);
            if (ImGui::MenuItem("Exporter la page en CSV…"))
                filedialog::open("Exporter la page (CSV, séparateur ;)", true, {"csv"}, "mesures.csv",
                                 [&app](const std::string& p) {
                                     try {
                                         writeFile(p, writeTable(app.doc, app.cur(), ';', true));
                                         filedialog::deliver(p);
                                         app.setStatus("Page exportée : " + baseName(p));
                                     } catch (const std::exception& e) { app.setStatus(e.what(), true); }
                                 });
            if (ImGui::MenuItem("Exporter la page en texte tabulé…"))
                filedialog::open("Exporter la page (texte, tabulations)", true, {"txt"}, "mesures.txt",
                                 [&app](const std::string& p) {
                                     try {
                                         writeFile(p, writeTable(app.doc, app.cur(), '\t', false));
                                         filedialog::deliver(p);
                                         app.setStatus("Page exportée : " + baseName(p));
                                     } catch (const std::exception& e) { app.setStatus(e.what(), true); }
                                 });
            ImGui::Separator();
            if (ImGui::MenuItem("Exemple : pendule amorti")) guarded(app, [&app] { app.loadExample(); });
#ifndef __EMSCRIPTEN__
            ImGui::Separator();
            if (ImGui::MenuItem("Quitter")) app.wantQuit = true;
#endif
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Affichage")) {
            if (ImGui::MenuItem("Angles en degrés", nullptr, app.doc.degrees)) {
                app.doc.degrees = !app.doc.degrees;
                app.doc.modified = true;
                app.changed();
            }
            if (ImGui::MenuItem("Thème sombre", nullptr, g_dark)) { g_dark = !g_dark; applyStyle(0); }
            if (ImGui::BeginMenu("Taille du texte")) {
                for (float s : {0.85f, 1.0f, 1.15f, 1.3f, 1.6f, 2.0f}) {
                    char label[32];
                    std::snprintf(label, sizeof label, "%d %%", (int)std::lround(s * 100));
                    if (ImGui::MenuItem(label, nullptr, std::fabs(g_fontScale - s) < 0.01f)) {
                        g_fontScale = s;
                        applyStyle(0);
                    }
                }
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Réinitialiser la disposition")) app.resetLayout = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Aide")) {
            if (ImGui::MenuItem("Fonctions et syntaxe")) app.showFunctions = true;
            if (ImGui::MenuItem("À propos")) app.showAbout = true;
            ImGui::EndMenu();
        }
        std::string title = (app.path.empty() ? std::string("sans titre") : baseName(app.path)) +
                            (app.doc.modified ? " •" : "");
        float w = ImGui::CalcTextSize(title.c_str()).x;
        ImGui::SameLine(ImGui::GetWindowWidth() - w - 16);
        ImGui::TextDisabled("%s", title.c_str());
        ImGui::EndMainMenuBar();
    }

    // status bar
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    float barH = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y + vp->WorkSize.y - barH));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, barH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 3));
    ImGui::Begin("##status", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus);
    if (app.statusIsError) ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1), "%s", app.status.c_str());
    else ImGui::TextUnformatted(app.status.c_str());
    ImGui::End();
    ImGui::PopStyleVar();

    // dock space above the status bar
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, vp->WorkSize.y - barH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##dockhost", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoBackground);
    ImGuiID dock = ImGui::GetID("dock");
    if (app.resetLayout || !ImGui::DockBuilderGetNode(dock)) {
        buildLayout(dock);
        app.resetLayout = false;
    }
    ImGui::DockSpace(dock, ImVec2(0, 0), ImGuiDockNodeFlags_None);
    ImGui::End();
    ImGui::PopStyleVar();

    // unsaved changes
    if (g_askUnsaved) { ImGui::OpenPopup("Modifications non enregistrées"); g_askUnsaved = false; }
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Modifications non enregistrées", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Le document a été modifié. Enregistrer avant de continuer ?");
        ImGui::Spacing();
        if (ImGui::Button("Enregistrer")) {
            auto then = g_pending;
            g_pending = nullptr;
            ImGui::CloseCurrentPopup();
            save(app, then);
        }
        ImGui::SameLine();
        if (ImGui::Button("Ne pas enregistrer")) {
            auto then = g_pending;
            g_pending = nullptr;
            ImGui::CloseCurrentPopup();
            app.doc.modified = false;
            if (then) then();
        }
        ImGui::SameLine();
        if (ImGui::Button("Annuler") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            g_pending = nullptr;
            app.wantQuit = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (app.showAbout) {
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::Begin("À propos", &app.showAbout, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking);
        ImGui::Text("LibrExAO %s", EXAO_VERSION);
        ImGui::TextUnformatted("Acquisition (ExAO) et traitement de données expérimentales.");
        ImGui::Spacing();
        ImGui::TextUnformatted("Logiciel libre, distribué sous licence GNU GPL version 3 ou ultérieure,");
        ImGui::TextUnformatted("sans aucune garantie. Vous pouvez le redistribuer et le modifier");
        ImGui::TextUnformatted("selon les termes de cette licence (fichier LICENSE).");
        ImGui::Spacing();
        ImGui::TextUnformatted("Bibliothèques : Dear ImGui et ImPlot (MIT), GLFW (zlib),");
        ImGui::TextUnformatted("hidapi (GPL version 3), police Droid Sans (Apache 2.0).");
        ImGui::End();
    }
    if (app.showFunctions) {
        ImGui::SetNextWindowSize(ImVec2(640, 520), ImGuiCond_FirstUseEver);
        ImGui::Begin("Fonctions et syntaxe", &app.showFunctions, ImGuiWindowFlags_NoDocking);
        ImGui::TextWrapped(
            "Une ligne par grandeur : nom=expression_unité. Une ligne commençant par une apostrophe "
            "est un commentaire. Les noms sont faits de lettres et de chiffres ; majuscules et "
            "minuscules sont distinguées. Les noms de fonctions s'écrivent indifféremment en "
            "majuscules ou minuscules.");
        ImGui::Spacing();
        if (ImGui::BeginTable("fn", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            for (auto& f : functionHelp()) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(f.signature);
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", f.help);
            }
            ImGui::EndTable();
        }
        ImGui::SeparatorText("Méthode d'Euler");
        ImGui::TextUnformatted("dt=t[1]-t[0]\nv[0]=0\ny[0]=0\nv[i]=v[i-1]-9.81*dt\ny[i]=y[i-1]+v[i-1]*dt");
        ImGui::SeparatorText("Constantes");
        std::string all;
        for (auto& c : constants()) all += c.first + "  ";
        ImGui::TextWrapped("%s", all.c_str());
        ImGui::End();
    }
}

} // namespace exao
