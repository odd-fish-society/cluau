// PCRE2's configuration: its shipped src/config.h.generic, after the
// switches PCRE2's CMake configure finds on Linux and cluau's options
// (8-bit, Unicode, no JIT). Only PCRE2's own sources include it.
#define SUPPORT_PCRE2_8 1
#define SUPPORT_UNICODE 1
#define HAVE_ASSERT_H 1
#define HAVE_ATTRIBUTE_UNINITIALIZED 1
#define HAVE_BUILTIN_MUL_OVERFLOW 1
#define HAVE_BUILTIN_UNREACHABLE 1
#define HAVE_DIRENT_H 1
#define HAVE_MEMFD_CREATE 1
#define HAVE_SECURE_GETENV 1
#define HAVE_SETRLIMIT 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1

#include "config.h.generic"
