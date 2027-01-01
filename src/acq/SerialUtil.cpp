// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
#include "SerialUtil.h"

#include <chrono>
#include <string>
#include <thread>

namespace exao {

void sleepMs(int ms) {
    if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

size_t readSome(Transport& t, uint8_t* buf, size_t max, int timeoutMs) {
    if (max == 0) return 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        size_t n = t.read(reinterpret_cast<char*>(buf), max);
        if (n > 0) return n;
        if (!t.isOpen() || std::chrono::steady_clock::now() >= deadline) return 0;
        sleepMs(1);
    }
}

bool readExact(Transport& t, uint8_t* buf, size_t n, int timeoutMs, size_t* got) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    size_t done = 0;
    while (done < n) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        size_t k = readSome(t, buf + done, n - done, left > 0 ? (int)left : 0);
        if (k == 0) break;
        done += k;
    }
    if (got) *got = done;
    return done == n;
}

bool writeAll(Transport& t, const uint8_t* data, size_t n) {
    return t.write(std::string(reinterpret_cast<const char*>(data), n));
}

} // namespace exao
