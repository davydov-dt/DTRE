// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// miniaudio with the parts openRTS does not use switched off. Included by the
// audio sources; miniaudio.cpp holds the implementation.
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#include <miniaudio.h>
