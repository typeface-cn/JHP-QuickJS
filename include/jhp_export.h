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
