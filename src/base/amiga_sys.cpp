// LibreSprite | Copyright (C) 2026  LibreSprite contributors
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#if defined(__MORPHOS__) || defined(__amigaos4__)

#include "base/amiga_sys.h"

#include <algorithm>
#include <cstring>

#include <dos/dos.h>
#include <exec/tasks.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/wb.h>
#include <workbench/startup.h>

#ifdef __amigaos4__
#include <proto/locale.h>
#endif

#ifdef __MORPHOS__
#include <proto/openurl.h>

// Bases de las librerías que no abre el arranque de libnix. Se abren solo
// mientras se usan (abrir una URL o una carpeta es algo puntual).
struct Library* WorkbenchBase = nullptr;
struct Library* OpenURLBase = nullptr;
#else
#include <dos/dostags.h>

// AmigaOS 4: IExec e IDOS los abre el arranque de newlib. workbench.library
// se abre solo mientras se usa, con su interfaz "main".
struct Library* WorkbenchBase = nullptr;
struct WorkbenchIFace* IWorkbench = nullptr;
#endif

namespace base {
namespace amiga {

// Tamaño suficiente para rutas de AmigaDOS (volumen + directorios + fichero)
static const int kMaxPath = 1024;

std::string get_app_path()
{
  char dir[kMaxPath] = {0};
  char name[256] = {0};

  // Directorio del programa: el lock de PROGDIR: convertido a ruta absoluta
  BPTR lock = GetProgramDir();
  if (!lock || !NameFromLock(lock, (STRPTR)dir, sizeof(dir)))
    std::strcpy(dir, "PROGDIR:");

  // Nombre del ejecutable. Desde el Shell lo da GetProgramName(); desde
  // Workbench no hay CLI y se usa el nombre de la tarea.
#ifdef __amigaos4__
  if (!GetCliProgramName((STRPTR)name, sizeof(name)) || !name[0]) {
#else
  if (!GetProgramName((STRPTR)name, sizeof(name)) || !name[0]) {
#endif
    struct Task* task = FindTask(nullptr);
    const char* taskName = (task && task->tc_Node.ln_Name) ? task->tc_Node.ln_Name : "libresprite";
    std::strncpy(name, taskName, sizeof(name) - 1);
  }

  AddPart((STRPTR)dir, FilePart((STRPTR)name), sizeof(dir));
  return from_system(dir);
}

std::string get_canonical_path(const std::string& path)
{
  BPTR lock = Lock((CONST_STRPTR)to_system(path).c_str(), SHARED_LOCK);
  if (!lock)
    return path;

  char buffer[kMaxPath];
  std::string result = path;
  if (NameFromLock(lock, (STRPTR)buffer, sizeof(buffer)))
    result = from_system(buffer);
  UnLock(lock);
  return result;
}

bool open_url(const std::string& url)
{
#ifdef __MORPHOS__
  OpenURLBase = OpenLibrary((CONST_STRPTR)"openurl.library", 0);
  if (!OpenURLBase)
    return false;
  ULONG ok = URL_OpenA((STRPTR)url.c_str(), nullptr);
  CloseLibrary(OpenURLBase);
  OpenURLBase = nullptr;
  return ok != 0;
#else
  // AmigaOS 4: el comando OpenURL (paquete openurl, incluido en OS 4.1) abre la
  // URL con el navegador configurado. Asíncrono: no bloquea la interfaz.
  std::string cmd = "OpenURL \"" + url + "\"";
  BPTR in = Open("NIL:", MODE_OLDFILE);
  BPTR out = Open("NIL:", MODE_NEWFILE);
  LONG rc = SystemTags(cmd.c_str(),
                       SYS_Input, in, SYS_Output, out,
                       SYS_Asynch, TRUE, TAG_DONE);
  if (rc == -1) {
    if (in) Close(in);
    if (out) Close(out);
    return false;
  }
  return true;
#endif
}

bool open_workbench_object(const std::string& path)
{
  // OpenWorkbenchObject está en workbench.library v44+
  WorkbenchBase = OpenLibrary((CONST_STRPTR)"workbench.library", 44);
  if (!WorkbenchBase)
    return false;
#ifdef __amigaos4__
  IWorkbench = (struct WorkbenchIFace*)GetInterface(WorkbenchBase, "main", 1, nullptr);
  if (!IWorkbench) {
    CloseLibrary(WorkbenchBase);
    WorkbenchBase = nullptr;
    return false;
  }
#endif
  BOOL ok = OpenWorkbenchObjectA((STRPTR)to_system(path).c_str(), nullptr);
#ifdef __amigaos4__
  DropInterface((struct Interface*)IWorkbench);
  IWorkbench = nullptr;
#endif
  CloseLibrary(WorkbenchBase);
  WorkbenchBase = nullptr;
  return ok != FALSE;
}

} // namespace amiga
} // namespace base

namespace base {
namespace amiga {

// ---- Character set of path names ----------------------------------------

// ISO-8859-15 differs from ISO-8859-1 in 8 code points.
static const struct { unsigned char byte; unsigned short code; } kLatin9[] = {
  { 0xA4, 0x20AC }, { 0xA6, 0x0160 }, { 0xA8, 0x0161 }, { 0xB4, 0x017D },
  { 0xB8, 0x017E }, { 0xBC, 0x0152 }, { 0xBD, 0x0153 }, { 0xBE, 0x0178 }
};

// Returns true if the system locale uses ISO-8859-15 (IANA MIBenum 111).
static bool system_is_latin9()
{
  static int latin9 = -1;
  if (latin9 < 0) {
    latin9 = 0;
#ifdef __amigaos4__
    struct Library* base = OpenLibrary("locale.library", 50);
    if (base) {
      struct LocaleIFace* iface = (struct LocaleIFace*)GetInterface(base, "main", 1, nullptr);
      if (iface) {
        struct Locale* loc = (iface->OpenLocale)(nullptr);
        if (loc) {
          latin9 = (loc->loc_CodeSet == 111) ? 1: 0;
          (iface->CloseLocale)(loc);
        }
        DropInterface((struct Interface*)iface);
      }
      CloseLibrary(base);
    }
#endif
  }
  return latin9 == 1;
}

static bool is_ascii(const std::string& s)
{
  for (unsigned char c : s)
    if (c >= 0x80)
      return false;
  return true;
}

std::string to_system(const std::string& utf8)
{
  if (is_ascii(utf8))
    return utf8;

  const bool latin9 = system_is_latin9();
  std::string out;
  out.reserve(utf8.size());
  const unsigned char* p = (const unsigned char*)utf8.c_str();
  const unsigned char* end = p + utf8.size();
  while (p < end) {
    unsigned int code;
    int len;
    if (p[0] < 0x80) { code = p[0]; len = 1; }
    else if ((p[0] & 0xE0) == 0xC0 && end - p >= 2 && (p[1] & 0xC0) == 0x80) {
      code = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); len = 2;
    }
    else if ((p[0] & 0xF0) == 0xE0 && end - p >= 3 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
      code = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); len = 3;
    }
    else if ((p[0] & 0xF8) == 0xF0 && end - p >= 4) {
      code = 0xFFFF; len = 4;
    }
    else {
      // Not UTF-8: keep the byte as it is.
      out += char(p[0]);
      ++p;
      continue;
    }
    p += len;

    int byte = -1;
    if (latin9) {
      for (auto& m : kLatin9)
        if (m.code == code) byte = m.byte;
      if (byte < 0 && code < 0x100) {
        bool replaced = false;
        for (auto& m : kLatin9)
          if (m.byte == code) replaced = true;
        if (!replaced) byte = int(code);
      }
    }
    else if (code < 0x100)
      byte = int(code);
    out += (byte >= 0 ? char(byte): '_');
  }
  return out;
}

std::string from_system(const std::string& sys)
{
  if (is_ascii(sys))
    return sys;

  const bool latin9 = system_is_latin9();
  std::string out;
  out.reserve(sys.size() * 2);
  for (unsigned char c : sys) {
    unsigned int code = c;
    if (latin9)
      for (auto& m : kLatin9)
        if (m.byte == c) code = m.code;
    if (code < 0x80)
      out += char(code);
    else if (code < 0x800) {
      out += char(0xC0 | (code >> 6));
      out += char(0x80 | (code & 0x3F));
    }
    else {
      out += char(0xE0 | (code >> 12));
      out += char(0x80 | ((code >> 6) & 0x3F));
      out += char(0x80 | (code & 0x3F));
    }
  }
  return out;
}

std::vector<std::string> workbench_args(void* wbStartup)
{
  std::vector<std::string> args;
  struct WBStartup* wbs = (struct WBStartup*)wbStartup;
  if (!wbs)
    return args;
  // The first argument is the program itself.
  for (LONG i=1; i<wbs->sm_NumArgs; ++i) {
    const struct WBArg& arg = wbs->sm_ArgList[i];
    char buffer[kMaxPath];
    if (!arg.wa_Lock || !arg.wa_Name || !arg.wa_Name[0])
      continue;
    if (!NameFromLock(arg.wa_Lock, (STRPTR)buffer, sizeof(buffer)))
      continue;
    if (!AddPart((STRPTR)buffer, arg.wa_Name, sizeof(buffer)))
      continue;
    args.push_back(from_system(buffer));
  }
  return args;
}

std::vector<std::string> list_volumes()
{
  std::vector<std::string> volumes;

  // Mientras la lista DOS está bloqueada no se puede llamar a otras funciones de
  // dos.library: aquí solo se copian los nombres.
  const ULONG flags = LDF_VOLUMES | LDF_READ;
  struct DosList* dl = LockDosList(flags);
  while ((dl = NextDosEntry(dl, LDF_VOLUMES)) != nullptr) {
    // Sin dol_Task el volumen no está montado (disco extraído): acceder a él
    // abriría el requester "Inserte el volumen...".
#ifdef __amigaos4__
    if (!dl->dol_Port)
#else
    if (!dl->dol_Task)
#endif
      continue;

    // dol_Name es un BSTR: primer byte = longitud, sin terminador garantizado
    const unsigned char* bstr = (const unsigned char*)BADDR(dl->dol_Name);
    if (!bstr || bstr[0] == 0)
      continue;
    std::string name = from_system(std::string((const char*)bstr + 1, bstr[0]));
    name += ':';

    // Dos discos pueden tener el mismo nombre: se muestra uno
    if (std::find(volumes.begin(), volumes.end(), name) == volumes.end())
      volumes.push_back(name);
  }
  UnLockDosList(flags);

  std::sort(volumes.begin(), volumes.end());
  return volumes;
}

} // namespace amiga
} // namespace base

// libnix/libc.a trae isnan() e isnanf(), pero no __isnanf() ni __isnanl(), que usa
// la macro isnan() de <math.h> con float y long double. Si faltan, el enlazador las
// busca en ppc-morphos/lib/libm.a y se trae s_isnan.o entero, que también define
// isnan(): "definiciones múltiples de isnan". Con estas dos, s_isnan.o no hace falta.
#ifdef __MORPHOS__
extern "C" {
int __isnanf(float x) { return __builtin_isnan(x); }
int __isnanl(long double x) { return __builtin_isnan(x); }
}
#endif

#endif // __MORPHOS__ || __amigaos4__
