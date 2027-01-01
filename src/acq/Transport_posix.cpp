// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Serial ports and TCP sockets on macOS and Linux.
#include "Transport.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>
#include <IOKit/serial/ioss.h>
#else
#include <climits>
#include <cstdlib>
#include <fstream>
#endif

namespace exao {

namespace {

bool applyBaud(int fd, termios& tio, int baud);

class FdTransport : public Transport {
public:
    FdTransport(int fd, std::string desc, bool connecting = false)
        : fd_(fd), desc_(std::move(desc)), connecting_(connecting) {}
    ~FdTransport() override { close(); }

    bool isOpen() const override { return fd_ >= 0 && !connecting_; }
    bool isConnecting() const override {
        const_cast<FdTransport*>(this)->checkConnect();
        return fd_ >= 0 && connecting_;
    }
    size_t read(char* buffer, size_t max) override {
        checkConnect();
        if (fd_ < 0 || connecting_) return 0;
        ssize_t n = ::read(fd_, buffer, max);
        if (n > 0) return (size_t)n;
        if (n == 0 && isSocket_) fail("Connexion fermée par l'appareil");
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            fail(std::string("Liaison perdue : ") + std::strerror(errno));
        else if (n == 0 && hungUp()) fail("Liaison perdue : appareil débranché");
        return 0;
    }
    bool write(const std::string& data) override {
        checkConnect();
        if (fd_ < 0 || connecting_) return false;
        size_t done = 0;
        // gives up after a while without progress, not after a total time: a
        // firmware block takes long to leave at a low speed
        const int maxStalled = isSocket_ ? 200 : 1000;
        for (int stalled = 0; done < data.size() && stalled < maxStalled;) {
            ssize_t n = ::write(fd_, data.data() + done, data.size() - done);
            if (n > 0) { done += (size_t)n; stalled = 0; }
            else if (n < 0 && (errno == EAGAIN || errno == EINTR)) { usleep(1000); ++stalled; }
            else { fail(std::string("Écriture impossible : ") + std::strerror(errno)); return false; }
        }
        return done == data.size();
    }
    void close() override {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    std::string error() const override { return error_; }
    std::string description() const override { return desc_; }
    bool setBaud(int baud) override {
        if (!isOpen() || isSocket_) return false;
        termios tio{};
        return tcgetattr(fd_, &tio) == 0 && applyBaud(fd_, tio, baud);
    }
    bool setLines(bool dtr, bool rts) override {
        if (!isOpen() || isSocket_) return false;
        // one call for both lines: the reset circuit of ESP32 boards reacts to
        // their combination, and must not see them change one after the other
        int bits = 0;
        if (ioctl(fd_, TIOCMGET, &bits) != 0) return false;
        bits = dtr ? (bits | TIOCM_DTR) : (bits & ~TIOCM_DTR);
        bits = rts ? (bits | TIOCM_RTS) : (bits & ~TIOCM_RTS);
        return ioctl(fd_, TIOCMSET, &bits) == 0;
    }
    void flushInput() override {
        if (isOpen() && !isSocket_) tcflush(fd_, TCIFLUSH);
    }
    void setSocket() { isSocket_ = true; }

private:
    int fd_;
    std::string desc_, error_;
    bool connecting_;
    bool isSocket_ = false;
    std::chrono::steady_clock::time_point hangUpCheck_{};

    void fail(const std::string& why) {
        error_ = why;
        close();
    }
    // Linux reads 0 byte from a port whose device was unplugged, as it does when
    // nothing came; only poll() tells them apart. Not asked at every read, which
    // may come each millisecond. POLLERR alone is no proof: some drivers do not
    // support poll().
    bool hungUp() {
        auto now = std::chrono::steady_clock::now();
        if (now - hangUpCheck_ < std::chrono::milliseconds(100)) return false;
        hangUpCheck_ = now;
        pollfd p{fd_, POLLIN, 0};
        return ::poll(&p, 1, 0) > 0 && (p.revents & POLLHUP) != 0;
    }
    // Completes a non-blocking connect().
    void checkConnect() {
        if (fd_ < 0 || !connecting_) return;
        fd_set w;
        FD_ZERO(&w);
        FD_SET(fd_, &w);
        timeval tv{0, 0};
        if (select(fd_ + 1, nullptr, &w, nullptr, &tv) <= 0) return;
        int err = 0;
        socklen_t len = sizeof err;
        getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &len);
        if (err) fail(std::string("Connexion impossible : ") + std::strerror(err));
        else connecting_ = false;
    }
};

bool applyBaud(int fd, termios& tio, int baud) {
    speed_t sp = 0;
    switch (baud) {
        case 1200: sp = B1200; break;     case 2400: sp = B2400; break;
        case 4800: sp = B4800; break;     case 9600: sp = B9600; break;
        case 19200: sp = B19200; break;   case 38400: sp = B38400; break;
        case 57600: sp = B57600; break;   case 115200: sp = B115200; break;
        case 230400: sp = B230400; break;
#ifdef B460800
        case 460800: sp = B460800; break;
#endif
#ifdef B500000
        case 500000: sp = B500000; break;
#endif
#ifdef B921600
        case 921600: sp = B921600; break;
#endif
#ifdef B1000000
        case 1000000: sp = B1000000; break;
#endif
        default: break;
    }
    if (sp) {
        cfsetispeed(&tio, sp);
        cfsetospeed(&tio, sp);
        return tcsetattr(fd, TCSANOW, &tio) == 0;
    }
#if defined(__APPLE__)
    // non-standard rates (250000, 500000, 1000000...) go through IOKit
    cfsetispeed(&tio, B9600);
    cfsetospeed(&tio, B9600);
    if (tcsetattr(fd, TCSANOW, &tio) != 0) return false;
    speed_t custom = (speed_t)baud;
    return ioctl(fd, IOSSIOSPEED, &custom) == 0;
#else
    return false;
#endif
}

void scanDir(const char* dir, const char* prefix, std::vector<PortInfo>& out) {
    DIR* d = opendir(dir);
    if (!d) return;
    size_t plen = std::strlen(prefix);
    while (dirent* e = readdir(d)) {
        if (std::strncmp(e->d_name, prefix, plen) != 0) continue;
        std::string name = e->d_name;
        if (name.find("Bluetooth-Incoming") != std::string::npos || name.find("debug-console") != std::string::npos)
            continue;
        PortInfo p;
        p.id = std::string(dir) + "/" + name;
        p.label = name;
        out.push_back(p);
    }
    closedir(d);
}

void describe(PortInfo& p, const std::string& product) {
    if (!product.empty()) p.label += " (" + product + ")";
}

#if defined(__APPLE__)
std::string toUtf8(CFTypeRef value) {
    if (!value || CFGetTypeID(value) != CFStringGetTypeID()) return "";
    char buf[512];
    return CFStringGetCString((CFStringRef)value, buf, sizeof buf, kCFStringEncodingUTF8) ? buf : "";
}
// Property of the serial service or of the USB device above it.
CFTypeRef usbProperty(io_object_t service, CFStringRef key) {
    return IORegistryEntrySearchCFProperty(service, kIOServicePlane, key, kCFAllocatorDefault,
                                           kIORegistryIterateRecursively | kIORegistryIterateParents);
}
uint16_t usbNumber(io_object_t service, CFStringRef key) {
    CFTypeRef v = usbProperty(service, key);
    int n = 0;
    if (v && CFGetTypeID(v) == CFNumberGetTypeID()) CFNumberGetValue((CFNumberRef)v, kCFNumberIntType, &n);
    if (v) CFRelease(v);
    return (uint16_t)n;
}
// Adds the USB identifiers, from the I/O registry.
void identify(std::vector<PortInfo>& ports) {
    io_iterator_t it = 0;
    // IOServiceGetMatchingServices releases the dictionary
    if (IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching(kIOSerialBSDServiceValue), &it) != KERN_SUCCESS)
        return;
    while (io_object_t service = IOIteratorNext(it)) {
        CFTypeRef path = IORegistryEntryCreateCFProperty(service, CFSTR(kIOCalloutDeviceKey), kCFAllocatorDefault, 0);
        std::string id = toUtf8(path);
        if (path) CFRelease(path);
        for (auto& p : ports) {
            if (p.id != id) continue;
            p.vid = usbNumber(service, CFSTR("idVendor"));
            p.pid = usbNumber(service, CFSTR("idProduct"));
            if (p.vid) {
                CFTypeRef product = usbProperty(service, CFSTR("USB Product Name"));
                describe(p, toUtf8(product));
                if (product) CFRelease(product);
            }
        }
        IOObjectRelease(service);
    }
    IOObjectRelease(it);
}
#else
std::string firstLine(const std::string& file) {
    std::ifstream in(file);
    std::string s;
    std::getline(in, s);
    return s;
}
// Adds the USB identifiers: /sys/class/tty/<name>/device leads to the USB
// interface; the identifiers are those of the device, a few levels above.
void identify(std::vector<PortInfo>& ports) {
    for (auto& p : ports) {
        std::string link = "/sys/class/tty/" + p.id.substr(p.id.rfind('/') + 1) + "/device";
        char resolved[PATH_MAX];
        if (!realpath(link.c_str(), resolved)) continue;
        std::string dir = resolved;
        for (int level = 0; level < 5 && dir.size() > 1; ++level) {
            std::string vid = firstLine(dir + "/idVendor");
            if (!vid.empty()) {
                p.vid = (uint16_t)std::strtoul(vid.c_str(), nullptr, 16);
                p.pid = (uint16_t)std::strtoul(firstLine(dir + "/idProduct").c_str(), nullptr, 16);
                describe(p, firstLine(dir + "/product"));
                break;
            }
            dir.erase(dir.rfind('/'));
        }
    }
}
#endif
} // namespace

bool serialAvailable() { return true; }
bool tcpAvailable() { return true; }

std::vector<PortInfo> listSerialPorts() {
    std::vector<PortInfo> ports;
#if defined(__APPLE__)
    scanDir("/dev", "cu.", ports);
#else
    scanDir("/dev", "ttyACM", ports);
    scanDir("/dev", "ttyUSB", ports);
    scanDir("/dev", "rfcomm", ports);
    scanDir("/dev", "ttyAMA", ports);
#endif
    identify(ports);
    std::sort(ports.begin(), ports.end(), [](const PortInfo& a, const PortInfo& b) { return a.id < b.id; });
    return ports;
}

std::unique_ptr<Transport> openSerial(const std::string& id, int baud, std::string& error) {
    int fd = ::open(id.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        error = "Impossible d'ouvrir " + id + " : " + std::strerror(errno);
        if (errno == EBUSY) error += " (port déjà utilisé : fermer le moniteur série de l'IDE Arduino)";
        if (errno == EACCES) error += " (droits insuffisants : sous Linux, ajouter l'utilisateur au groupe dialout)";
        return nullptr;
    }
    if (ioctl(fd, TIOCEXCL) != 0) { /* exclusive access is best effort */ }
    termios tio{};
    if (tcgetattr(fd, &tio) != 0) {
        error = id + " n'est pas un port série";
        ::close(fd);
        return nullptr;
    }
    cfmakeraw(&tio);
    tio.c_cflag |= CLOCAL | CREAD;
    tio.c_cflag &= ~(tcflag_t)(CSTOPB | PARENB | CRTSCTS);
    tio.c_cflag = (tio.c_cflag & ~(tcflag_t)CSIZE) | CS8;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (!applyBaud(fd, tio, baud)) {
        error = "Débit " + std::to_string(baud) + " bauds non pris en charge sur ce port";
        ::close(fd);
        return nullptr;
    }
    tcflush(fd, TCIOFLUSH);
    return std::make_unique<FdTransport>(fd, id + " @ " + std::to_string(baud));
}

std::unique_ptr<Transport> openTcp(const std::string& host, int port, std::string& error) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
    if (rc != 0 || !res) {
        error = "Adresse introuvable : " + host;
        return nullptr;
    }
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        error = std::string("Socket : ") + std::strerror(errno);
        freeaddrinfo(res);
        return nullptr;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
#ifdef SO_NOSIGPIPE
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    rc = connect(fd, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0 && errno != EINPROGRESS) {
        error = "Connexion à " + host + " impossible : " + std::strerror(errno);
        ::close(fd);
        return nullptr;
    }
    auto t = std::make_unique<FdTransport>(fd, host + ":" + std::to_string(port), rc != 0);
    t->setSocket();
    return t;
}

} // namespace exao
