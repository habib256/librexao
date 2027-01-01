// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// File chooser. Natively: a small browser drawn with Dear ImGui (no
// dependency on a desktop toolkit). On the web: the browser's own file
// picker for opening, and a download for saving.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include "App.h"
#include "imgui.h"
#include "imgui_stdlib.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace exao {
namespace filedialog {

namespace {
namespace fs = std::filesystem;

struct State {
    bool request = false;
    bool save = false;
    std::string title;
    std::vector<std::string> extensions;
    std::string name;
    std::string dir;
    std::string error;
    std::function<void(const std::string&)> done;
    std::string confirmOverwrite;
} g;

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string u8(const fs::path& p) {
#if defined(__cpp_lib_char8_t)
    auto s = p.u8string();
    return std::string(s.begin(), s.end());
#else
    return p.u8string();
#endif
}
bool matches(const fs::path& p) {
    if (g.extensions.empty()) return true;
    std::string e = lower(u8(p.extension()));
    if (!e.empty()) e.erase(0, 1);
    return std::find(g.extensions.begin(), g.extensions.end(), e) != g.extensions.end();
}
[[maybe_unused]] std::string startDir() {
    if (!g.dir.empty()) return g.dir;
    std::error_code ec;
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
#else
    const char* home = std::getenv("HOME");
#endif
    if (home) {
        fs::path docs = fs::u8path(home) / "Documents";
        if (fs::is_directory(docs, ec)) return u8(docs);
        return home;
    }
    return u8(fs::current_path(ec));
}
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::string g_picked;
}
extern "C" EMSCRIPTEN_KEEPALIVE void exao_file_picked(const char* path) { g_picked = path; }

EM_JS(void, exao_pick_file, (const char* accept), {
    var input = document.createElement('input');
    input.type = 'file';
    input.accept = UTF8ToString(accept);
    input.onchange = function() {
        var f = input.files[0];
        if (!f) return;
        f.arrayBuffer().then(function(buf) {
            try { FS.mkdir('/work'); } catch (e) {}
            var path = '/work/' + f.name;
            FS.writeFile(path, new Uint8Array(buf));
            Module.ccall('exao_file_picked', null, ['string'], [path]);
        });
    };
    input.click();
});

EM_JS(void, exao_download, (const char* path), {
    var p = UTF8ToString(path);
    var data = FS.readFile(p);
    var a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([data], { type: 'application/octet-stream' }));
    a.download = p.split('/').pop();
    document.body.appendChild(a);
    a.click();
    setTimeout(function() { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
});

void deliver(const std::string& path) { exao_download(path.c_str()); }
#else
void deliver(const std::string&) {}
#endif

void open(const std::string& title, bool save, const std::vector<std::string>& extensions,
          const std::string& defaultName, std::function<void(const std::string&)> done) {
    g.title = title;
    g.save = save;
    g.extensions = extensions;
    g.name = defaultName;
    g.done = std::move(done);
    g.error.clear();
    g.confirmOverwrite.clear();
#ifdef __EMSCRIPTEN__
    if (!save) {
        std::string accept;
        for (auto& e : extensions) accept += (accept.empty() ? "." : ",.") + e;
        exao_pick_file(accept.c_str());
        return;
    }
    std::error_code ec;
    fs::create_directories("/work", ec);
    g.dir = "/work";
#else
    g.dir = startDir();
#endif
    g.request = true;
}

void draw() {
#ifdef __EMSCRIPTEN__
    if (!g_picked.empty()) {
        std::string p = g_picked;
        g_picked.clear();
        if (g.done) g.done(p);
    }
#endif
    std::string id = g.title + "###filedialog";
    if (g.request) { ImGui::OpenPopup(id.c_str()); g.request = false; }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
#ifdef __EMSCRIPTEN__
    // saving on the web: only a name is needed, the browser handles the rest
    if (!ImGui::BeginPopupModal(id.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::SetNextItemWidth(320);
    bool enter = ImGui::InputText("Nom du fichier", &g.name, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::TextDisabled("Le fichier sera proposé en téléchargement.");
    if ((ImGui::Button("Enregistrer") || enter) && !g.name.empty()) {
        std::string name = g.name;
        if (!g.extensions.empty() && !matches(fs::u8path(name))) name += "." + g.extensions[0];
        ImGui::CloseCurrentPopup();
        if (g.done) g.done("/work/" + name);
    }
    ImGui::SameLine();
    if (ImGui::Button("Annuler")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
#else
    ImGui::SetNextWindowSize(ImVec2(680, 460), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(id.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    std::error_code ec;
    fs::path dir = fs::u8path(g.dir);
    if (ImGui::Button("Dossier parent") && dir.has_parent_path() && dir.parent_path() != dir)
        g.dir = u8(dir.parent_path());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputText("##dir", &g.dir);

    std::vector<fs::directory_entry> dirs, files;
    for (fs::directory_iterator it(fs::u8path(g.dir), fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::string name = u8(it->path().filename());
        if (name.empty() || name[0] == '.') continue;
        std::error_code e2;
        if (it->is_directory(e2)) dirs.push_back(*it);
        else if (matches(it->path())) files.push_back(*it);
    }
    auto byName = [](const fs::directory_entry& a, const fs::directory_entry& b) {
        return lower(u8(a.path().filename())) < lower(u8(b.path().filename()));
    };
    std::sort(dirs.begin(), dirs.end(), byName);
    std::sort(files.begin(), files.end(), byName);

    std::string chosen;
    float footer = ImGui::GetFrameHeightWithSpacing() * 2 + 8;
    ImGui::BeginChild("list", ImVec2(0, -footer), ImGuiChildFlags_Borders);
    if (ec) ImGui::TextDisabled("Dossier illisible.");
    for (auto& d : dirs) {
        std::string label = "[ " + u8(d.path().filename()) + " ]";
        if (ImGui::Selectable(label.c_str())) g.dir = u8(d.path());
    }
    for (auto& f : files) {
        std::string name = u8(f.path().filename());
        if (ImGui::Selectable(name.c_str(), name == g.name, ImGuiSelectableFlags_AllowDoubleClick)) {
            g.name = name;
            if (ImGui::IsMouseDoubleClicked(0)) chosen = name;
        }
    }
    ImGui::EndChild();

    ImGui::SetNextItemWidth(-200);
    bool enter = ImGui::InputTextWithHint("##name", "nom du fichier", &g.name, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button(g.save ? "Enregistrer" : "Ouvrir", ImVec2(95, 0)) || enter) chosen = g.name;
    ImGui::SameLine();
    if (ImGui::Button("Annuler", ImVec2(85, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    std::string exts;
    for (auto& e : g.extensions) exts += (exts.empty() ? "*." : "  *.") + e;
    ImGui::TextDisabled("%s", g.error.empty() ? exts.c_str() : g.error.c_str());

    if (!chosen.empty()) {
        fs::path target = fs::u8path(g.dir) / fs::u8path(chosen);
        if (g.save && !g.extensions.empty() && !matches(target)) target += "." + g.extensions[0];
        std::string full = u8(target);
        if (g.save && fs::exists(target, ec) && g.confirmOverwrite != full) {
            g.confirmOverwrite = full;
            g.error = "Ce fichier existe déjà : valider de nouveau pour le remplacer.";
        } else if (!g.save && !fs::is_regular_file(target, ec)) {
            g.error = "Fichier introuvable.";
        } else {
            ImGui::CloseCurrentPopup();
            auto done = g.done;
            if (done) done(full);
        }
    }
    ImGui::EndPopup();
#endif
}

} // namespace filedialog
} // namespace exao
