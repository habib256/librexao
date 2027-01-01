// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// Blocking helpers on top of Transport, for request/reply protocols such as
// the bootloaders. They wait: call them from a worker thread or a test, never
// from the interface thread (nor in the browser, where nothing would arrive).
#pragma once

#include <cstddef>
#include <cstdint>

#include "Transport.h"

namespace exao {

void sleepMs(int ms);

// Reads exactly `n` bytes. False on timeout (for the whole read) or when the
// link is lost; the bytes received until then are in `buf`, their number in
// `*got` when given.
bool readExact(Transport& t, uint8_t* buf, size_t n, int timeoutMs, size_t* got = nullptr);

// Waits for at least one byte, then returns what is available, up to `max`.
// 0 on timeout or when the link is lost.
size_t readSome(Transport& t, uint8_t* buf, size_t max, int timeoutMs);

bool writeAll(Transport& t, const uint8_t* data, size_t n);

} // namespace exao
