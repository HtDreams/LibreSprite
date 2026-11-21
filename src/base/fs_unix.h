// Aseprite Base Library
// Copyright (c) 2001-2016 David Capello
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#if defined(__MORPHOS__) || defined(__amigaos4__)
#include "base/amiga_sys.h"
#endif
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <climits>              // Required for PATH_MAX
#include <cstdio>               // Required for rename()
#include <cstdlib>
#include <ctime>
#include <stdexcept>
#include <vector>
#include <filesystem>

#if __APPLE__
#include <mach-o/dyld.h>
#elif __FreeBSD__
#include <sys/sysctl.h>
#endif

#include "base/path.h"
#include "base/time.h"

#define MAXPATHLEN 1024

#if defined(ANDROID)
extern std::string _AndroidDataDir;
extern std::string _AndroidStorageDir;
#endif

#if defined(__MORPHOS__) || defined(__amigaos4__)
  // AmigaDOS path names use the locale character set, not UTF-8.
  #define BASE_SYS_PATH(p) base::amiga::to_system(p).c_str()
#else
  #define BASE_SYS_PATH(p) (p).c_str()
#endif

namespace base {

bool is_file(const std::string& path)
{
  struct stat sts;
  return (stat(BASE_SYS_PATH(path), &sts) == 0 && S_ISREG(sts.st_mode)) ? true: false;
}

bool is_directory(const std::string& path)
{
  struct stat sts;
  return (stat(BASE_SYS_PATH(path), &sts) == 0 && S_ISDIR(sts.st_mode)) ? true: false;
}

void make_directory(const std::string& path)
{
  int result = mkdir(BASE_SYS_PATH(path), 0777);
  if (result < 0) {
    // TODO add errno into the exception
    throw std::runtime_error("Error creating directory");
  }
}

size_t file_size(const std::string& path)
{
  struct stat sts;
  return (stat(BASE_SYS_PATH(path), &sts) == 0) ? sts.st_size: 0;
}

void move_file(const std::string& src, const std::string& dst)
{
  int result = std::rename(BASE_SYS_PATH(src), BASE_SYS_PATH(dst));
  if (result != 0)
    // TODO add errno into the exception
    throw std::runtime_error("Error moving file");
}

void copy_file(const std::string& src, const std::string& dst)
{
#if defined(__MORPHOS__) || defined(__amigaos4__)
    std::filesystem::copy_file(base::amiga::to_system(src), base::amiga::to_system(dst), std::filesystem::copy_options::overwrite_existing);
#else
    std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing);
#endif
}

void delete_file(const std::string& path)
{
  int result = unlink(BASE_SYS_PATH(path));
  if (result != 0)
    // TODO add errno into the exception
    throw std::runtime_error("Error deleting file");
}

bool has_readonly_attr(const std::string& path)
{
  struct stat sts;
  return (stat(BASE_SYS_PATH(path), &sts) == 0 && ((sts.st_mode & S_IWUSR) == 0));
}

void remove_readonly_attr(const std::string& path)
{
  struct stat sts;
  int result = stat(BASE_SYS_PATH(path), &sts);
  if (result == 0) {
    result = chmod(BASE_SYS_PATH(path), sts.st_mode | S_IWUSR);
    if (result != 0)
      // TODO add errno into the exception
      throw std::runtime_error("Error removing read-only attribute");
  }
}

Time get_modification_time(const std::string& path)
{
  struct stat sts;
  int result = stat(BASE_SYS_PATH(path), &sts);
  if (result != 0)
    return Time();

  std::tm* t = std::localtime(&sts.st_mtime);
  return Time(
    t->tm_year+1900, t->tm_mon+1, t->tm_mday,
    t->tm_hour, t->tm_min, t->tm_sec);
}

void remove_directory(const std::string& path)
{
  int result = rmdir(BASE_SYS_PATH(path));
  if (result != 0) {
    // TODO add errno into the exception
    throw std::runtime_error("Error removing directory");
  }
}

std::string get_current_path()
{
#if defined(__MORPHOS__) || defined(__amigaos4__)
  return base::amiga::from_system(std::filesystem::current_path().string());
#endif
  return std::filesystem::current_path().string();
}

std::string get_app_path()
{
  std::vector<char> path(MAXPATHLEN);

#if __APPLE__
  uint32_t size = path.size();
  while (_NSGetExecutablePath(&path[0], &size) == -1)
    path.resize(size);
#elif __FreeBSD__
  size_t size = path.size();
  const int mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1 };
  while (sysctl(mib, 4, &path[0], &size, NULL, 0) == -1)
      path.resize(size);
#elif defined(ANDROID)
  return _AndroidDataDir + "/";
#elif (defined(__MORPHOS__) || defined(__amigaos4__))
  // MorphOS: no hay /proc. Ruta del ejecutable desde PROGDIR: (dos.library)
  return base::amiga::get_app_path();
#else  /* linux */
  readlink("/proc/self/exe", &path[0], path.size());
#endif

  return std::string(&path[0]);
}

std::string get_temp_path()
{
  char* tmpdir = getenv("TMPDIR");
  if (tmpdir)
    return tmpdir;
#if defined(__MORPHOS__) || defined(__amigaos4__)
  return "T:";      // directorio temporal estándar de AmigaDOS
#else
  return "/tmp";
#endif
}

std::string get_user_docs_folder()
{
#ifdef ANDROID
  return _AndroidStorageDir;
#else
  char* tmpdir = getenv("HOME");
  if (tmpdir)
    return tmpdir;
  else
    return "/";
#endif
}

std::string get_canonical_path(const std::string& path)
{
#if defined(__MORPHOS__) || defined(__amigaos4__)
  // libnix no implementa realpath(): Lock() + NameFromLock()
  return base::amiga::get_canonical_path(path);
#endif
  char buffer[PATH_MAX];
  if (realpath(path.c_str(), buffer) == NULL) {
    return path;
  }
  return buffer;
}

std::vector<std::string> list_files(const std::string& path)
{
  std::vector<std::string> files;
  DIR* handle = opendir(BASE_SYS_PATH(path));
  if (handle) {
    dirent* item;
    while ((item = readdir(handle)) != nullptr) {
#if defined(__MORPHOS__) || defined(__amigaos4__)
      std::string filename = base::amiga::from_system(item->d_name);
#else
      std::string filename = item->d_name;
#endif
      if (filename != "." && filename != "..")
        files.push_back(filename);
    }

    closedir(handle);
  }
  return files;
}

#if defined(ANDROID)
std::vector<std::string> get_font_paths()
{
    return {
        "/system/fonts",
        _AndroidDataDir + "/data/fonts",
        _AndroidStorageDir + "/fonts"
    };
}

#elif (defined(__MORPHOS__) || defined(__amigaos4__))

std::vector<std::string> get_font_paths()
{
    // MorphOS: fuentes del sistema en FONTS: (TrueType/OpenType en subcajones).
    // Las rutas que no existan se ignoran al recorrerlas.
    return {
        "FONTS:",
        "FONTS:_ttf",
        "FONTS:_TrueType",
        "FONTS:_OpenType"
    };
}

#elif !__APPLE__

std::vector<std::string> get_font_paths()
{
    // getenv() devuelve NULL si HOME no existe: construir std::string con NULL
    // lanza "basic_string: construction from null is not valid".
    const char* homeEnv = getenv("HOME");
    std::string home = homeEnv ? homeEnv : "";
    if (home.empty())
        home = "~";
    return {
        "/usr/share/fonts",
        "/usr/local/share/fonts",
        home + "/.local/share/fonts",
        home + "/.fonts",
        "/usr/share/fonts/OTF",
        "/usr/local/share/fonts/OTF",
        home + "/.local/share/fonts/OTF",
        "/usr/share/fonts/OTF",
        "/usr/local/share/fonts/OTF",
        home + "/.local/share/fonts/OTF",
        home + "/.font/OTF",
        "/usr/share/fonts/TTF",
        "/usr/local/share/fonts/TTF",
        home + "/.local/share/fonts/TTF",
        home + "/.font/TTF",
        "/usr/share/fonts/ttf",
        "/usr/local/share/fonts/ttf",
        home + "/.local/share/fonts/ttf",
        home + "/.font/ttf"
    };
}
#endif

}
