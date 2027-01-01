// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// LibrExAO — entry point: window, OpenGL context, frame loop.
//
//   librexao [fichier]                 open a document (.exao, .rw3, .csv, .txt)
//   librexao --exemple                 start on the built-in example
//   librexao --simulateur              start on a simulated acquisition
//   librexao f.csv --modele "y(x)=a*x+b"   open a file and adjust this model
// For checking the interface without a user:
//   --capture image.bmp   save the window as an image after a few frames, then quit
//   --image N             frame at which the capture is taken (default 12)
//   --onglet Nom          bring a panel forward first (may be repeated)
//   --source S            acquisition source: serie, reseau, simulateur, vernier
//   --preparer            open the "Préparer la carte" dialog
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "App.h"
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "implot.h"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/html5.h>
#define GLFW_INCLUDE_ES3
#elif defined(EXAO_GL_ES)
#define GLFW_INCLUDE_ES3
#endif
#include <GLFW/glfw3.h>

extern const unsigned int DroidSans_compressed_size;
extern const unsigned char DroidSans_compressed_data[];

namespace {
exao::App* g_app = nullptr;
GLFWwindow* g_window = nullptr;
std::string g_capturePath;
int g_frame = 0;
bool g_prepare = false;            // open the "Préparer la carte" dialog
[[maybe_unused]] int g_captureFrame = 12;
std::vector<std::string> g_tabs;   // windows to bring forward before a capture
#if !defined(__EMSCRIPTEN__)
bool g_done = false;
#endif

std::string settingsPath() {
#if defined(__EMSCRIPTEN__)
    return "";
#else
    namespace fs = std::filesystem;
    fs::path dir;
#if defined(_WIN32)
    if (const char* a = std::getenv("APPDATA")) dir = fs::u8path(a) / "LibrExAO";
#elif defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) dir = fs::u8path(h) / "Library" / "Application Support" / "LibrExAO";
#else
    if (const char* x = std::getenv("XDG_CONFIG_HOME")) dir = fs::u8path(x) / "librexao";
    else if (const char* h = std::getenv("HOME")) dir = fs::u8path(h) / ".config" / "librexao";
#endif
    if (dir.empty()) return "";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return "";
    return (dir / "interface.ini").u8string();
#endif
}

#if !defined(__EMSCRIPTEN__)
// Saves the framebuffer as an uncompressed 24-bit BMP.
void capture(const std::string& path) {
    int w, h;
    glfwGetFramebufferSize(g_window, &w, &h);
    std::vector<unsigned char> rgba((size_t)w * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    int rowSize = (w * 3 + 3) & ~3;
    std::vector<unsigned char> out(54 + (size_t)rowSize * h, 0);
    auto put32 = [&](size_t at, unsigned v) { for (int i = 0; i < 4; ++i) out[at + i] = (unsigned char)(v >> (8 * i)); };
    out[0] = 'B'; out[1] = 'M';
    put32(2, (unsigned)out.size()); put32(10, 54); put32(14, 40);
    put32(18, (unsigned)w); put32(22, (unsigned)h);
    out[26] = 1; out[28] = 24;
    put32(34, (unsigned)(rowSize * h));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const unsigned char* px = &rgba[((size_t)y * w + x) * 4];
            unsigned char* dst = &out[54 + (size_t)y * rowSize + (size_t)x * 3];
            dst[0] = px[2]; dst[1] = px[1]; dst[2] = px[0];
        }
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(out.data(), 1, out.size(), f);
        std::fclose(f);
    }
}
#endif

void frame() {
    glfwPollEvents();
#if defined(__EMSCRIPTEN__)
    double cw, ch;
    emscripten_get_element_css_size("#canvas", &cw, &ch);
    int ww, wh;
    glfwGetWindowSize(g_window, &ww, &wh);
    if ((int)cw != ww || (int)ch != wh) glfwSetWindowSize(g_window, (int)cw, (int)ch);
#else
    if (glfwWindowShouldClose(g_window)) {
        glfwSetWindowShouldClose(g_window, GLFW_FALSE);
        g_app->wantQuit = true;
    }
#endif
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    exao::App& app = *g_app;
    exao::drawMenuAndDock(app);
    exao::drawDataPanel(app);
    exao::drawExpressionsPanel(app);
    exao::drawGraphPanel(app);
    exao::drawFourierPanel(app);
    exao::drawStatsPanel(app);
    exao::drawAcquisitionPanel(app);
    exao::drawFitPanel(app);      // drawn last: the tab in front of its group
    exao::drawBoardDialog(app);
    exao::filedialog::draw();
    if (g_frame >= 1 && g_frame <= 5) {   // tabs shown first: the graph and the model
        ImGui::SetWindowFocus("Modélisation");
        ImGui::SetWindowFocus("Graphe");
        for (auto& tab : g_tabs) ImGui::SetWindowFocus(tab.c_str());
    }
    if (g_frame == 6 && g_prepare) app.showBoardDialog = true;   // focusing a window would close it

    ImGui::Render();
    int w, h;
    glfwGetFramebufferSize(g_window, &w, &h);
    glViewport(0, 0, w, h);
    ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    glClearColor(bg.x, bg.y, bg.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    ++g_frame;
#if !defined(__EMSCRIPTEN__)
    if (!g_capturePath.empty() && g_frame == g_captureFrame) {
        capture(g_capturePath);
        g_done = true;
    }
    if (app.quitNow) g_done = true;
#endif
    glfwSwapBuffers(g_window);
}
} // namespace

int main(int argc, char** argv) {
    std::string fileArg;
    bool example = false;
    bool simulate = false;
    std::string modelArg, sourceArg;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--exemple" || a == "--example") example = true;
        else if (a == "--capture" && i + 1 < argc) g_capturePath = argv[++i];
        else if (a == "--onglet" && i + 1 < argc) g_tabs.push_back(argv[++i]);
        else if (a == "--image" && i + 1 < argc) g_captureFrame = std::atoi(argv[++i]);
        else if (a == "--simulateur") simulate = true;
        else if (a == "--preparer") g_prepare = exao::flashAvailable();
        else if (a == "--source" && i + 1 < argc) sourceArg = argv[++i];
        else if (a == "--modele" && i + 1 < argc) modelArg = argv[++i];
        else if (a == "--version") { std::printf("LibrExAO %s\n", EXAO_VERSION); return 0; }
        else if (a == "--help" || a == "-h") {
            std::printf("Usage : librexao [fichier.exao|.rw3|.csv|.txt] [--exemple]\n");
            return 0;
        } else if (!a.empty() && a[0] != '-') fileArg = a;
    }

    glfwSetErrorCallback([](int code, const char* msg) { std::fprintf(stderr, "GLFW %d : %s\n", code, msg); });
    if (!glfwInit()) {
        std::fprintf(stderr, "Impossible d'initialiser l'affichage (GLFW).\n");
        return 1;
    }
#if defined(__EMSCRIPTEN__) || defined(EXAO_GL_ES)
    const char* glsl = "#version 300 es";
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#else
    const char* glsl = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
#endif
    g_window = glfwCreateWindow(1360, 840, "LibrExAO", nullptr, nullptr);
    if (!g_window) {
        std::fprintf(stderr, "Impossible de créer la fenêtre : OpenGL 3.2 (ou ES 3.0) est requis.\n");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(g_window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.ConfigDockingWithShift = false;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    static std::string ini = settingsPath();
    io.IniFilename = ini.empty() || !g_capturePath.empty() ? nullptr : ini.c_str();

    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryCompressedTTF(DroidSans_compressed_data, (int)DroidSans_compressed_size, 16.0f, &fc);
    ImGui::GetStyle().FontSizeBase = 16.0f;

    float scale = 1.0f;
#if !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
    float sx = 1, sy = 1;
    glfwGetWindowContentScale(g_window, &sx, &sy);
    if (sx > 1.0f) scale = sx;
#endif
    exao::applyStyle(scale);

    ImGui_ImplGlfw_InitForOpenGL(g_window, true);
#if defined(__EMSCRIPTEN__)
    ImGui_ImplGlfw_InstallEmscriptenCallbacks(g_window, "#canvas");
#endif
    ImGui_ImplOpenGL3_Init(glsl);

    static exao::App app;
    g_app = &app;
    if (!fileArg.empty()) app.openPath(fileArg);
    else if (example) app.loadExample();
    else app.newDocument();
    if (!g_capturePath.empty() && example) app.runFit();
    if (!modelArg.empty()) {   // open on a model already adjusted
        app.modelText = modelArg;
        app.fitShowResiduals = true;
        app.runFit();
    }
    if (sourceArg == "reseau") app.acqSource = 1;
    else if (sourceArg == "simulateur") app.acqSource = 2;
    else if (sourceArg == "vernier") app.acqSource = 3;
    if (simulate) {   // starts on a running simulated acquisition
        app.acqSource = 2;
        app.acqConfig.periodMs = 20;
        app.acqConfig.duration = 2.5;
        app.acq.start(exao::openSimulator(), app.acqConfig);
    }

#if defined(__EMSCRIPTEN__)
    emscripten_set_main_loop(frame, 0, true);
#else
    while (!g_done) frame();
    app.acq.stop();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(g_window);
    glfwTerminate();
#endif
    return 0;
}
