// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud — Licence GPL3
// The boards LibrExAO can program, with the images embedded in the program.
#pragma once

#include <string>
#include <vector>

#include "Flasher.h"

namespace exao {

// Every supported board, in the order to show them. The list and the images it
// points to live as long as the program.
const std::vector<BoardProfile>& boardProfiles();

// nullptr when the id is unknown.
const BoardProfile* findBoardProfile(const std::string& id);

// The board plugged on a port, from its USB identifiers. nullptr when they say
// nothing certain: many boards share the same USB-serial chip (CH340, CP2102,
// FT232), and the user must then choose.
const BoardProfile* guessBoardProfile(const PortInfo& port);

} // namespace exao
