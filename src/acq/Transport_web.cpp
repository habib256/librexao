// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Serial ports in the browser, through the Web Serial API (Chromium-based
// browsers). The port is chosen in the browser's own dialog; reading runs in
// JavaScript and the bytes are queued for the C++ side to poll.
#include "Transport.h"

#include <emscripten.h>

namespace exao {

EM_JS(int, exao_serial_supported, (), {
    return (typeof navigator !== 'undefined' && 'serial' in navigator) ? 1 : 0;
});

// state: 0 closed, 1 connecting, 2 open, 3 error
EM_JS(void, exao_serial_open, (int baud), {
    var S = Module.exaoSerial = { state: 1, queue: [], error: "", port: null, reader: null, writer: null };
    S.start = function() {
        S.writer = S.port.writable.getWriter();
        S.reader = S.port.readable.getReader();
        S.state = 2;
        var reader = S.reader;
        (function pump() {
            reader.read().then(function(r) {
                if (r.done || S.state !== 2 || S.reader !== reader) return;
                S.queue.push(r.value);
                pump();
            }).catch(function(e) { if (S.reader === reader && S.state === 2) { S.error = String(e); S.state = 3; } });
        })();
    };
    navigator.serial.requestPort().then(function(port) {
        S.port = port;
        return port.open({ baudRate: baud });
    }).then(function() {
        S.start();
    }).catch(function(e) {
        S.error = (e && e.name === 'NotFoundError') ? 'Aucun port choisi' : String(e);
        S.state = 3;
    });
});

EM_JS(int, exao_serial_state, (), {
    return Module.exaoSerial ? Module.exaoSerial.state : 0;
});

EM_JS(int, exao_serial_read, (char* buffer, int max), {
    var S = Module.exaoSerial;
    if (!S) return 0;
    var n = 0;
    while (S.queue.length && n < max) {
        var chunk = S.queue[0];
        var take = Math.min(chunk.length, max - n);
        HEAPU8.set(chunk.subarray(0, take), buffer + n);
        n += take;
        if (take === chunk.length) S.queue.shift();
        else S.queue[0] = chunk.subarray(take);
    }
    return n;
});

EM_JS(int, exao_serial_write, (const char* data, int len), {
    var S = Module.exaoSerial;
    if (!S || S.state !== 2 || !S.writer) return 0;
    S.writer.write(HEAPU8.slice(data, data + len)).catch(function(e) { S.error = String(e); S.state = 3; });
    return 1;
});

EM_JS(void, exao_serial_close, (), {
    var S = Module.exaoSerial;
    if (!S) return;
    S.state = 0;
    var port = S.port, reader = S.reader, writer = S.writer;
    Promise.resolve()
        .then(function() { return reader ? reader.cancel() : null; })
        .then(function() { if (reader) reader.releaseLock(); if (writer) writer.releaseLock(); })
        .then(function() { return port ? port.close() : null; })
        .catch(function() {});
});

// Web Serial cannot change the speed of an open port: it is closed (after the
// bytes already written have left) and opened again.
EM_JS(int, exao_serial_set_baud, (int baud), {
    var S = Module.exaoSerial;
    if (!S || S.state !== 2) return 0;
    var reader = S.reader, writer = S.writer;
    S.state = 1;
    S.reader = S.writer = null;
    writer.close()
        .then(function() { writer.releaseLock(); return reader.cancel(); })
        .then(function() { reader.releaseLock(); return S.port.close(); })
        .then(function() { return S.state === 1 ? S.port.open({ baudRate: baud }) : null; })
        .then(function() {
            if (S.state === 1) S.start();
            else S.port.close().catch(function() {});   // closed by the user meanwhile
        })
        .catch(function(e) { if (S.state === 1) { S.error = String(e); S.state = 3; } });
    return 1;
});

EM_JS(int, exao_serial_set_lines, (int dtr, int rts), {
    var S = Module.exaoSerial;
    if (!S || S.state !== 2 || !S.port.setSignals) return 0;
    S.port.setSignals({ dataTerminalReady: !!dtr, requestToSend: !!rts })
        .catch(function(e) { S.error = String(e); });
    return 1;
});

EM_JS(void, exao_serial_flush, (), {
    if (Module.exaoSerial) Module.exaoSerial.queue = [];
});

EM_JS(char*, exao_serial_error, (), {
    var S = Module.exaoSerial;
    return stringToNewUTF8(S ? S.error : "");
});

namespace {
class WebSerial : public Transport {
public:
    explicit WebSerial(int baud) : baud_(baud) { exao_serial_open(baud); }
    ~WebSerial() override { close(); }
    bool isOpen() const override { return !closed_ && exao_serial_state() == 2; }
    bool isConnecting() const override { return !closed_ && exao_serial_state() == 1; }
    size_t read(char* buffer, size_t max) override {
        if (closed_) return 0;
        return (size_t)exao_serial_read(buffer, (int)max);
    }
    bool write(const std::string& data) override {
        return !closed_ && exao_serial_write(data.data(), (int)data.size()) != 0;
    }
    void close() override {
        if (!closed_) exao_serial_close();
        closed_ = true;
    }
    std::string error() const override {
        if (exao_serial_state() != 3) return "";
        char* e = exao_serial_error();
        std::string r = e;
        free(e);
        return r;
    }
    std::string description() const override {
        return "Port série du navigateur @ " + std::to_string(baud_);
    }
    // Both take effect in the background, once the browser regains control.
    bool setBaud(int baud) override {
        if (closed_ || !exao_serial_set_baud(baud)) return false;
        baud_ = baud;
        return true;
    }
    bool setLines(bool dtr, bool rts) override { return !closed_ && exao_serial_set_lines(dtr, rts) != 0; }
    void flushInput() override { if (!closed_) exao_serial_flush(); }

private:
    int baud_;
    bool closed_ = false;
};
} // namespace

bool serialAvailable() { return exao_serial_supported() != 0; }
bool tcpAvailable() { return false; }

std::vector<PortInfo> listSerialPorts() {
    if (!serialAvailable()) return {};
    PortInfo p;
    p.id = "web";
    p.label = "Choisir le port dans le navigateur…";
    return {p};
}

std::unique_ptr<Transport> openSerial(const std::string&, int baud, std::string& error) {
    if (!serialAvailable()) {
        error = "Ce navigateur ne gère pas les ports série (utiliser Chrome, Edge ou Chromium).";
        return nullptr;
    }
    return std::make_unique<WebSerial>(baud);
}

std::unique_ptr<Transport> openTcp(const std::string&, int, std::string& error) {
    error = "La connexion réseau directe n'est pas possible dans un navigateur : "
            "utiliser le câble USB ou la version installée.";
    return nullptr;
}

} // namespace exao
