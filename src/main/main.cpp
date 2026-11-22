// Aseprite
// Copyright (C) 2001-2016  David Capello
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License version 2 as
// published by the Free Software Foundation.

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "app/app.h"
#include "app/app_options.h"
#include "app/console.h"
#include "app/resource_finder.h"
#include "app/send_crash.h"
#include "base/exception.h"
#include "base/memory.h"
#include "base/memory_dump.h"
#include "base/system_console.h"
#include "she/error.h"
#include "she/scoped_handle.h"
#include "she/system.h"

#include <clocale>
#include <cstdlib>
#include <ctime>
#include <iostream>

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef __MORPHOS__
// Pila del proceso: equivale a "Stack 4000000" en el Shell. El arranque de libnix
// reserva una pila nueva si la del Shell/Workbench es menor (por defecto suele ser
// de unos pocos KB). LibreSprite anida mucho en la interfaz y QuickJS usa hasta 1 MB.
extern "C" { unsigned long __stack = 4 * 1024 * 1024; }

// "Version LibreSprite" in the Shell and the Information window read this string.
// AmigaDOS format: "$VER: name version.revision (dd.mm.yyyy)" (only numbers in the
// version, so Version/Installer can compare it). Values set in CMakeLists.txt.
extern "C" { __attribute__((used)) const char morphos_version_tag[] =
  "$VER: LibreSprite " RELEASE_VERSION " (" MORPHOS_PORT_DATE ")"; }

// Started from Workbench, libnix opens a console window (CON:10/10/320/80/) the
// first time the program writes to stdout/stderr, and LibreSprite writes messages
// there (tablet support, loaded files...). Send them to NIL: instead. Started from
// the Shell, the output still goes to the Shell (this is only used for Workbench).
extern "C" { char __stdiowin[] = "NIL:"; }
#endif

#ifdef __amigaos4__
// AmigaOS 4: la pila la reserva dos.library al lanzar el programa según la
// "stack cookie" del ejecutable (vale desde el Shell y desde Workbench).
static const char __attribute__((used)) stackcookie[] = "$STACK: 4000000";
// Version string for the Version command and Workbench's Information.
static const char __attribute__((used)) versiontag[] =
  "$VER: LibreSprite " AMIGAOS4_PORT_VERSION " (21.11.2026) AmigaOS 4 port of LibreSprite 1.3-dev";

// clib4 (pthread_create) duplica Input(), Output() y ErrorOutput() para cada
// hilo, y si alguno no existe falla con EAGAIN y el hilo no se crea. Desde
// Workbench, o con Run sin *>, falta alguno: sin esto no se carga ningún
// fichero (el Job de carga se queda en "Working..." al 0%). Se abren en NIL:
// antes de que se cree ningún hilo.
#include <dos/dos.h>
#include <proto/dos.h>
__attribute__((constructor)) static void amiga_std_handles()
{
  if (!Input())
    SelectInput(Open("NIL:", MODE_OLDFILE));
  if (!Output())
    SelectOutput(Open("NIL:", MODE_NEWFILE));
  if (!ErrorOutput())
    SelectErrorOutput(Open("NIL:", MODE_NEWFILE));
}
#endif

#ifdef EMSCRIPTEN
#define LIFETIME static
#else
#define LIFETIME
#endif

namespace {

  // Memory leak detector wrapper
  class MemLeak {
  public:
#ifdef MEMLEAK
    MemLeak() { base_memleak_init(); }
    ~MemLeak() { base_memleak_exit(); }
#else
    MemLeak() { }
#endif
  };

}

// Aseprite entry point. (Called from she library.)
int app_main(int argc, char* argv[])
{
#ifdef __amigaos4__
  // Referenced so that --gc-sections/LTO keep them in the executable.
  {
    const char* volatile keep;
    keep = stackcookie;
    keep = versiontag;
    (void)keep;
  }
#endif
  // Initialize the locale. Aseprite isn't ready to handle numeric
  // fields with other locales (e.g. we expect strings like "10.32" be
  // used in std::strtod(), not something like "10,32").
  std::setlocale(LC_ALL, "en-US");
  ASSERT(std::strtod("10.32", nullptr) == 10.32);

  // Initialize the random seed.
  std::srand(static_cast<unsigned int>(std::time(nullptr)));

#ifdef _WIN32
  ::CoInitialize(NULL);
#endif

  try {
    static app::AppOptions options(argc, const_cast<const char**>(argv));
    LIFETIME auto system = std::unique_ptr<she::System>(she::create_system());
    return system->run([]{
      try {
	base::MemoryDump memoryDump; //
	MemLeak memleak;
	base::SystemConsole systemConsole;
	app::App app;

	// Change the name of the memory dump file
	{
	  std::string filename = app::memory_dump_filename();
	  if (!filename.empty())
	    memoryDump.setFileName(filename);
	}

	app.initialize(options);

	if (options.startShell())
	  systemConsole.prepareShell();

	app.run();
	return 0;
      } catch (std::exception& e) {
	std::cerr << e.what() << '\n';
	she::error_message(e.what());
	return 1;
      }
    });
  }
  catch (std::exception& e) {
    std::cerr << e.what() << '\n';
    she::error_message(e.what());
    return 1;
  }
}
