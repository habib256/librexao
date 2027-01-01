// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Serial ports and TCP sockets on Windows.
#include "Transport.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <setupapi.h>

#include <cstdlib>

namespace exao {

namespace {

class ComTransport : public Transport {
public:
    ComTransport(HANDLE h, std::string desc) : h_(h), desc_(std::move(desc)) {}
    ~ComTransport() override { close(); }
    bool isOpen() const override { return h_ != INVALID_HANDLE_VALUE; }
    size_t read(char* buffer, size_t max) override {
        if (h_ == INVALID_HANDLE_VALUE) return 0;
        DWORD n = 0;
        if (!ReadFile(h_, buffer, (DWORD)max, &n, nullptr)) {
            error_ = "Liaison série perdue";
            close();
            return 0;
        }
        return n;
    }
    bool write(const std::string& data) override {
        if (h_ == INVALID_HANDLE_VALUE) return false;
        DWORD n = 0;
        return WriteFile(h_, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size();
    }
    void close() override {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
    }
    std::string error() const override { return error_; }
    std::string description() const override { return desc_; }
    bool setBaud(int baud) override {
        if (h_ == INVALID_HANDLE_VALUE) return false;
        DCB dcb{};
        dcb.DCBlength = sizeof dcb;
        if (!GetCommState(h_, &dcb)) return false;
        dcb.BaudRate = (DWORD)baud;
        // SetCommState also drives the control lines: keep them as they are,
        // or changing speed would reset the board
        dcb.fDtrControl = dtr_ ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
        dcb.fRtsControl = rts_ ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
        return SetCommState(h_, &dcb) != 0;
    }
    bool setLines(bool dtr, bool rts) override {
        if (h_ == INVALID_HANDLE_VALUE) return false;
        // RTS first: the CDC driver of Windows (usbser.sys) only transmits a
        // change of RTS to the board together with the next setting of DTR
        if (!EscapeCommFunction(h_, rts ? SETRTS : CLRRTS)) return false;
        rts_ = rts;
        if (!EscapeCommFunction(h_, dtr ? SETDTR : CLRDTR)) return false;
        dtr_ = dtr;
        return true;
    }
    void flushInput() override {
        if (h_ != INVALID_HANDLE_VALUE) PurgeComm(h_, PURGE_RXCLEAR);
    }

private:
    HANDLE h_;
    std::string desc_, error_;
    bool dtr_ = true, rts_ = true;   // asserted by openSerial()
};

class SocketTransport : public Transport {
public:
    SocketTransport(SOCKET s, std::string desc, bool connecting)
        : s_(s), desc_(std::move(desc)), connecting_(connecting) {}
    ~SocketTransport() override { close(); }
    bool isOpen() const override { return s_ != INVALID_SOCKET && !connecting_; }
    bool isConnecting() const override {
        const_cast<SocketTransport*>(this)->check();
        return s_ != INVALID_SOCKET && connecting_;
    }
    size_t read(char* buffer, size_t max) override {
        check();
        if (s_ == INVALID_SOCKET || connecting_) return 0;
        int n = recv(s_, buffer, (int)max, 0);
        if (n > 0) return (size_t)n;
        if (n == 0 || WSAGetLastError() != WSAEWOULDBLOCK) {
            error_ = "Connexion fermée";
            close();
        }
        return 0;
    }
    bool write(const std::string& data) override {
        check();
        if (s_ == INVALID_SOCKET || connecting_) return false;
        return send(s_, data.data(), (int)data.size(), 0) == (int)data.size();
    }
    void close() override {
        if (s_ != INVALID_SOCKET) closesocket(s_);
        s_ = INVALID_SOCKET;
    }
    std::string error() const override { return error_; }
    std::string description() const override { return desc_; }

private:
    SOCKET s_;
    std::string desc_, error_;
    bool connecting_;
    void check() {
        if (s_ == INVALID_SOCKET || !connecting_) return;
        fd_set w, e;
        FD_ZERO(&w); FD_ZERO(&e);
        FD_SET(s_, &w); FD_SET(s_, &e);
        timeval tv{0, 0};
        if (select(0, nullptr, &w, &e, &tv) <= 0) return;
        if (FD_ISSET(s_, &e)) { error_ = "Connexion impossible"; close(); }
        else connecting_ = false;
    }
};

bool wsaStart() {
    static bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    return ok;
}

// Setup class "Ports (COM & LPT)", defined here to avoid depending on INITGUID.
const GUID kPortsClass = {0x4d36e978, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};

std::string toUtf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    s.resize((size_t)n - 1);
    return s;
}

// Hexadecimal number following `key` in a hardware id such as
// "USB\VID_2341&PID_0043&REV_0001" or "FTDIBUS\COMPORT&VID_0403&PID_6001".
uint16_t hexAfter(const std::string& text, const char* key) {
    size_t at = text.find(key);
    if (at == std::string::npos) return 0;
    return (uint16_t)std::strtoul(text.substr(at + std::char_traits<char>::length(key), 4).c_str(), nullptr, 16);
}

// Adds the USB identifiers and the names shown by the Device Manager.
void identify(std::vector<PortInfo>& ports) {
    HDEVINFO set = SetupDiGetClassDevsW(&kPortsClass, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA dev{};
    dev.cbSize = sizeof dev;
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i) {
        HKEY key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        // the buffers keep a final zero whatever the registry holds
        wchar_t name[64] = {};
        DWORD size = sizeof name - sizeof(wchar_t), type = 0;
        LONG rc = RegQueryValueExW(key, L"PortName", nullptr, &type, (LPBYTE)name, &size);
        RegCloseKey(key);
        if (rc != ERROR_SUCCESS || type != REG_SZ) continue;
        std::string id = toUtf8(name);
        for (auto& p : ports) {
            if (p.id != id) continue;
            wchar_t text[512] = {};
            if (SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_HARDWAREID, nullptr, (PBYTE)text,
                                                  sizeof text - sizeof(wchar_t), nullptr)) {
                std::string hw = toUtf8(text);
                p.vid = hexAfter(hw, "VID_");
                p.pid = hexAfter(hw, "PID_");
            }
            wchar_t friendly[256] = {};
            if (SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_FRIENDLYNAME, nullptr, (PBYTE)friendly,
                                                  sizeof friendly - sizeof(wchar_t), nullptr)) {
                std::string label = toUtf8(friendly);   // "Arduino Uno (COM3)"
                if (!label.empty()) p.label = label;
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
}
} // namespace

bool serialAvailable() { return true; }
bool tcpAvailable() { return true; }

std::vector<PortInfo> listSerialPorts() {
    std::vector<PortInfo> ports;
    char target[512];
    for (int i = 1; i <= 256; ++i) {
        std::string name = "COM" + std::to_string(i);
        if (QueryDosDeviceA(name.c_str(), target, sizeof target) != 0) {
            PortInfo p;
            p.id = p.label = name;
            ports.push_back(p);
        }
    }
    identify(ports);
    return ports;
}

std::unique_ptr<Transport> openSerial(const std::string& id, int baud, std::string& error) {
    std::string path = "\\\\.\\" + id;
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = "Impossible d'ouvrir " + id +
                (GetLastError() == ERROR_ACCESS_DENIED ? " (port déjà utilisé par un autre programme)" : "");
        return nullptr;
    }
    DCB dcb{};
    dcb.DCBlength = sizeof dcb;
    GetCommState(h, &dcb);
    dcb.BaudRate = (DWORD)baud;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fOutX = dcb.fInX = FALSE;
    if (!SetCommState(h, &dcb)) {
        error = "Débit " + std::to_string(baud) + " bauds refusé par " + id;
        CloseHandle(h);
        return nullptr;
    }
    // ReadFile returns at once with whatever is in the driver's buffer
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = MAXDWORD;
    to.WriteTotalTimeoutConstant = 1000;
    to.WriteTotalTimeoutMultiplier = 2;   // ms per byte: firmware blocks at low speed
    SetCommTimeouts(h, &to);
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return std::make_unique<ComTransport>(h, id + " @ " + std::to_string(baud));
}

std::unique_ptr<Transport> openTcp(const std::string& host, int port, std::string& error) {
    if (!wsaStart()) { error = "Winsock indisponible"; return nullptr; }
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
        error = "Adresse introuvable : " + host;
        return nullptr;
    }
    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) { freeaddrinfo(res); error = "Socket indisponible"; return nullptr; }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    int rc = connect(s, res->ai_addr, (int)res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0 && WSAGetLastError() != WSAEWOULDBLOCK) {
        error = "Connexion à " + host + " impossible";
        closesocket(s);
        return nullptr;
    }
    return std::make_unique<SocketTransport>(s, host + ":" + std::to_string(port), rc != 0);
}

} // namespace exao
