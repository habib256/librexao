// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "Hid.h"

#if defined(EXAO_HAVE_HIDAPI)
#include <hidapi.h>
#if defined(__linux__)
#include <cerrno>
#include <unistd.h>
#endif
#endif

namespace exao {

#if defined(EXAO_HAVE_HIDAPI)

namespace {

// hidapi gives wide strings: UTF-16 on Windows, UTF-32 elsewhere.
std::string toUtf8(const wchar_t* w) {
    std::string out;
    if (!w) return out;
    for (; *w; ++w) {
        uint32_t c = (uint32_t)*w;
        if (c >= 0xD800 && c < 0xDC00 && (uint32_t)w[1] >= 0xDC00 && (uint32_t)w[1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + ((uint32_t)*++w - 0xDC00);
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xC0 | c >> 6); out += (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) {
            out += (char)(0xE0 | c >> 12);
            out += (char)(0x80 | (c >> 6 & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        } else {
            out += (char)(0xF0 | (c >> 18 & 0x07));
            out += (char)(0x80 | (c >> 12 & 0x3F));
            out += (char)(0x80 | (c >> 6 & 0x3F));
            out += (char)(0x80 | (c & 0x3F));
        }
    }
    return out;
}

class HidapiDevice : public HidDevice {
public:
    explicit HidapiDevice(hid_device* d) : dev_(d) {}
    ~HidapiDevice() override { HidapiDevice::close(); }
    bool write(const uint8_t* data, size_t size) override {
        return dev_ && hid_write(dev_, data, size) >= 0;
    }
    int read(uint8_t* buffer, size_t max, int timeoutMs) override {
        return dev_ ? hid_read_timeout(dev_, buffer, max, timeoutMs) : -1;
    }
    void close() override {
        if (dev_) hid_close(dev_);
        dev_ = nullptr;
    }

private:
    hid_device* dev_;
};

} // namespace

bool hidAvailable() { return true; }

std::vector<HidDeviceInfo> hidEnumerate(uint16_t vid, uint16_t pid) {
    std::vector<HidDeviceInfo> out;
    hid_device_info* list = hid_enumerate(vid, pid);
    for (hid_device_info* d = list; d; d = d->next) {
        HidDeviceInfo info;
        info.path = d->path ? d->path : "";
        info.vid = d->vendor_id;
        info.pid = d->product_id;
        info.product = toUtf8(d->product_string);
        info.serial = toUtf8(d->serial_number);
        out.push_back(info);
    }
    hid_free_enumeration(list);
    return out;
}

std::unique_ptr<HidDevice> hidOpen(const std::string& path, std::string& error) {
    hid_device* d = hid_init() == 0 ? hid_open_path(path.c_str()) : nullptr;
    if (!d) {
        error = "Impossible d'ouvrir l'appareil USB : " + toUtf8(hid_error(nullptr));
#if defined(__linux__)
        if (access(path.c_str(), R_OK | W_OK) != 0 && errno == EACCES)
            error = "Accès refusé à l'appareil USB " + path + " : installez la règle udev fournie avec "
                    "LibrExAO, puis rebranchez l'appareil.";
#endif
        return nullptr;
    }
    return std::make_unique<HidapiDevice>(d);
}

#else

bool hidAvailable() { return false; }
std::vector<HidDeviceInfo> hidEnumerate(uint16_t, uint16_t) { return {}; }
std::unique_ptr<HidDevice> hidOpen(const std::string&, std::string& error) {
    error = "Les capteurs USB (HID) ne sont pas accessibles dans cette version de LibrExAO.";
    return nullptr;
}

#endif

} // namespace exao
