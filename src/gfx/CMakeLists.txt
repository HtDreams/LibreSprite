# Aseprite
# Copyright (C) 2001-2016  David Capello

add_library(gfx-lib
  clip.cpp
  hsv.cpp
  packing_rects.cpp
  region.cpp
  rgb.cpp)

target_link_libraries(gfx-lib
  ${PIXMAN_LIBRARY})

# gfx::details::Region/Box mirror pixman's types in region.h; with LTO
# GCC sees two declarations of the same symbols (-Wlto-type-mismatch) and
# warns that region.cpp may be misoptimized under strict aliasing.
if(AMIGAOS4)
  set_source_files_properties(region.cpp PROPERTIES COMPILE_OPTIONS -fno-strict-aliasing)
endif()
