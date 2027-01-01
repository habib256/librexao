// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Application state shared by the panels. One panel per file; the panels
// hold no state of their own beyond what is declared here.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "Acquisition.h"
#include "Document.h"
#include "Fit.h"
#include "Flasher.h"
#include "GoDirect.h"

namespace exao {

struct GraphCurve {
    std::string y;
    bool rightAxis = false;
};

struct App {
    Document doc;
    int page = 0;
    std::string path;               // file of the document, empty when new
    std::string status;             // last message shown in the status bar
    bool statusIsError = false;
    bool wantQuit = false;          // the user asked to close the window
    bool quitNow = false;           // nothing left to save: the main loop ends

    // Expressions: the text being edited; applied to doc.memo on validation.
    std::string memoEdit;
    bool memoDirty = false;

    // Graph
    std::string graphX;
    std::vector<GraphCurve> curves;
    int graphStyle = 0;             // 0 points, 1 lines, 2 both
    bool logX = false, logY = false;
    bool allPages = false;
    bool errorBars = true;
    bool cursors = false;
    double cursorA = 0, cursorB = 1;
    bool cursorsPlaced = false;
    bool fitView = true;            // autoscale on the next frame

    // Modelling
    std::string modelText;
    std::string fitY;               // quantity being modelled (from the model text)
    std::vector<FitParam> fitParams;
    bool fitHasResult = false;
    FitResult fitResult;
    std::string fitError;
    bool fitUseUncertainty = true;
    bool fitShowResiduals = false;
    double fitFrom = 0, fitTo = 0;  // abscissa range; equal values = all points
    Column modelX, modelY;          // curve drawn on the graph
    std::string modelXName, modelYName;

    // Fourier
    std::string fourierY;
    int fourierWindow = 1;
    bool fourierRemoveMean = true;
    bool fourierLog = false;

    // Statistics
    std::string statsName;
    int statsClasses = 0;

    // Acquisition
    Acquisition acq;
    AcqConfig acqConfig;
    int acqSource = 0;              // 0 serial, 1 network, 2 simulator, 3 Vernier Go Direct
    std::vector<PortInfo> ports;
    std::string portId;
    int baud = 115200;
    std::string tcpHost = "192.168.4.1";
    int tcpPort = 3333;
    std::string manualName = "x";
    std::string manualValue;
    bool acqToNewPage = true;
    bool rescan = true;             // look for ports and sensors on the next frame

    // Vernier Go Direct sensors. The channels are read once, when a device is
    // chosen, over a connection closed as soon as they are known.
    std::vector<GoDirectDeviceInfo> sensors;
    std::string sensorPath, sensorSerial;
    std::string sensorId;                    // its model and number, as read with the channels
    std::unique_ptr<Transport> sensorProbe;
    std::vector<GoDirectSensor> channels;    // of the device chosen
    std::vector<int> channelsOn;             // numbers of those to measure
    std::string sensorError;

    // "Préparer la carte" dialog
    bool showBoardDialog = false;   // to set to open it
    FlashJob flash;
    bool boardRunning = false;      // an upload was running at the last frame
    bool boardResult = false;       // show how the last upload ended
    std::string boardId;            // profile chosen
    std::string boardPort;          // port for which it was chosen
    std::string boardLabel;         // board being programmed
    int boardBaud = 115200;         // speed of its program

    bool showAbout = false;
    bool showFunctions = false;
    bool resetLayout = true;

    Page& cur();
    void setStatus(const std::string& message, bool error = false);
    // To call after any change to the data: recomputes, repairs the
    // selections that no longer exist, redraws the model.
    void changed();
    void newDocument();
    void openPath(const std::string& path);
    void importPath(const std::string& path);
    void savePath(const std::string& path);
    void loadExample();
    // Rebuilds fitParams from modelText, keeping the values already set.
    bool parseModel();
    void runFit();
    void updateModelCurve();
    // Moves the acquired columns into the document.
    void transferAcquisition();
};

void drawMenuAndDock(App& app);
void drawDataPanel(App& app);
void drawExpressionsPanel(App& app);
void drawGraphPanel(App& app);
void drawFitPanel(App& app);
void drawFourierPanel(App& app);
void drawStatsPanel(App& app);
void drawAcquisitionPanel(App& app);
void drawBoardDialog(App& app);
// scale > 0 sets the display scale (HiDPI); 0 keeps the current one.
void applyStyle(float scale);

// File chooser (an in-app browser natively, the browser's own dialogs on the web).
namespace filedialog {
void open(const std::string& title, bool save, const std::vector<std::string>& extensions,
          const std::string& defaultName, std::function<void(const std::string&)> done);
void draw();
// Web only: offers a file written in the virtual file system for download.
void deliver(const std::string& path);
}

} // namespace exao
