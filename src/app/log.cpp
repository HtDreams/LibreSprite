// Aseprite    | Copyright (C) 2001-2016  David Capello
// LibreSprite | Copyright (C) 2018-2021  LibreSprite contributors
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License version 2 as
// published by the Free Software Foundation.

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "app/log.h"

#include "app/app.h"
#include "app/resource_finder.h"
#include "base/log.h"
#include "base/fs.h"
#include "base/path.h"

namespace app {

LoggerModule::LoggerModule(bool createLogInDesktop)
{
  app::ResourceFinder rf(false);

  if (createLogInDesktop)
    rf.includeDesktopDir(PACKAGE_AND_VERSION "-DebugOutput.txt");
  else
    rf.includeUserDir("libresprite.log");

  auto filename = rf.defaultFilename();
#ifdef __MORPHOS__
  // MorphOS: the log goes to PROGDIR:prefs/, which does not exist yet the first time
  // the program runs from a freshly unpacked archive (the rest of the preferences
  // create it later, but the log is opened first)
  {
    std::string dir = base::get_file_path(filename);
    if (!dir.empty() && !base::is_directory(dir)) {
      try { base::make_all_directories(dir); } catch (...) { }
    }
  }
#endif
  base::set_log_filename(filename.c_str());
}

LoggerModule::~LoggerModule()
{
  LOG("Logger module: shutting down (this is the last line)\n");

  // Close log file
  base::set_log_filename("");
}

} // namespace app
