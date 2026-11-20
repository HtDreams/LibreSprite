// LibreSprite
// Copyright (C) 2026  LibreSprite contributors
//
// This file is released under the terms of the MIT license.

#pragma once

#include <cctype>

namespace base {

  // tolower()/toupper()/isspace() are only defined for EOF and values that
  // fit in an unsigned char. Some C libraries (e.g. clib4 on AmigaOS 4)
  // index their ctype tables with the full int and crash with a machine
  // check when given a Unicode code point or garbage. Keep them in range:
  // anything outside ASCII is returned unchanged (as in the "C" locale).
  inline int safe_tolower(int c) {
    return (c >= 0 && c < 128) ? std::tolower(c) : c;
  }

  inline int safe_toupper(int c) {
    return (c >= 0 && c < 128) ? std::toupper(c) : c;
  }

  inline bool safe_isspace(int c) {
    return (c >= 0 && c < 128) && std::isspace(c);
  }

} // namespace base
