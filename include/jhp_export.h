/*
 * jhp_export.h - DLL / shared object export macros for JHP
 */
#ifndef JHP_EXPORT_H
#define JHP_EXPORT_H

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(JHP_BUILD_SHARED)
#    define JHP_API __declspec(dllexport)
#  elif defined(JHP_USE_SHARED)
#    define JHP_API __declspec(dllimport)
#  else
#    define JHP_API
#  endif
#  define JHP_MODULE_EXPORT __declspec(dllexport)
#  define JHP_LOCAL
#else
#  if defined(JHP_BUILD_SHARED)
#    define JHP_API __attribute__((visibility("default")))
#  else
#    define JHP_API
#  endif
#  define JHP_MODULE_EXPORT __attribute__((visibility("default")))
#  define JHP_LOCAL __attribute__((visibility("hidden")))
#endif

/* Thread-local storage.  MSVC spells it __declspec(thread); GCC (including
   MinGW-w64, which needs the -posix thread model for this) spells it __thread.
   Testing _WIN32 here would be wrong: MinGW defines _WIN32 but ignores
   __declspec(thread), silently turning every TLS variable into a global. */
#if defined(_MSC_VER)
#  define JHP_TLS __declspec(thread)
#else
#  define JHP_TLS __thread
#endif

#define JHP_MODULE_ENTRY_SYMBOL "jhp_module_entry"

/* MSVC has no strcasecmp/strncasecmp/strdup: map them once, here */
#if defined(_MSC_VER)
#  include <string.h>
#  ifndef strcasecmp
#    define strcasecmp  _stricmp
#  endif
#  ifndef strncasecmp
#    define strncasecmp _strnicmp
#  endif
#  ifndef strdup
#    define strdup      _strdup
#  endif
#endif

#endif /* JHP_EXPORT_H */
