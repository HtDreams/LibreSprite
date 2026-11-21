// Aseprite Base Library
// Copyright (c) 2001-2015 David Capello
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.
#pragma once

#include "base/string.h"

#ifdef _WIN32
  #ifdef __MINGW32__
    #define FSTREAM_PATH(path) (std::string(path).c_str())
  #else
    #define FSTREAM_PATH(path) (base::from_utf8(path).c_str())
  #endif
#elif defined(__MORPHOS__) || defined(__amigaos4__)
  #include "base/amiga_sys.h"
  #define FSTREAM_PATH(path) (base::amiga::to_system(path).c_str())
#else
  #define FSTREAM_PATH(path) (std::string(path).c_str())
#endif
