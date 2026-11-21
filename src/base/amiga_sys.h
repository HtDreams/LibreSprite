// LibreSprite | Copyright (C) 2026  LibreSprite contributors
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.
//
// MorphOS y AmigaOS 4: funciones de sistema implementadas con las librerías
// nativas (dos.library, workbench.library, openurl.library). Sustituyen a las
// POSIX que libnix/newlib declaran pero no implementan (readlink, realpath,
// posix_spawnp...).
// Las cabeceras de Amiga quedan aisladas en amiga_sys.cpp.

#pragma once

#if defined(__MORPHOS__) || defined(__amigaos4__)

#include <string>
#include <vector>

namespace base {
namespace amiga {

// Ruta completa del ejecutable (equivale a readlink("/proc/self/exe") en Linux)
std::string get_app_path();

// Ruta absoluta y sin asignaciones lógicas (equivale a realpath()).
// Si el fichero no existe devuelve la ruta tal cual.
std::string get_canonical_path(const std::string& path);

// Abre una URL con el navegador configurado (openurl.library)
bool open_url(const std::string& url);

// Abre un fichero con su herramienta por defecto o una carpeta en Ambient,
// como un doble clic (workbench.library, OpenWorkbenchObject)
bool open_workbench_object(const std::string& path);

// Path names: LibreSprite uses UTF-8, AmigaDOS uses the 8-bit character set
// of the system locale (ISO-8859-1 or ISO-8859-15).
std::string to_system(const std::string& utf8);
std::string from_system(const std::string& sys);

// Full UTF-8 paths of the icons given with a Workbench start (project icons
// with this program as default tool, or icons dropped on the program icon).
std::vector<std::string> workbench_args(void* wbStartup);

// Nombres de los volúmenes montados ("Work:", "RAM Disk:"...), como la lista de
// volúmenes del Workbench. Sirve de raíz del diálogo de ficheros (en Unix es "/").
std::vector<std::string> list_volumes();

} // namespace amiga
} // namespace base

#endif
