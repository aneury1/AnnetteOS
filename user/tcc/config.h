/* AnnetteOS freestanding configuration for bundled TinyCC. */
#ifndef _ANNETTE_TCC_CONFIG_H
#define _ANNETTE_TCC_CONFIG_H

#define TCC_VERSION "0.9.28rc"

/* Target is always 32-bit i386, the native AnnetteOS architecture. */
#define TCC_TARGET_I386 1

/* We do not ship TCC's optional checkers (they need host runtime support). */
#define CONFIG_TCC_BCHECK 0
#define CONFIG_TCC_BACKTRACE 0

/* Single-threaded freestanding environment. */
#define CONFIG_TCC_SEMLOCK 0
#define CONFIG_TCC_STATIC 1

/* Compile tccdefs.h to C strings at build time (no runtime header needed). */
#define CONFIG_TCC_PREDEFS 1
#define CONFIG_NEW_MACHO 0

/* Paths are only used by the preprocessor search logic; our file shim
 * resolves these virtual names to the embedded headers. */
#define CONFIG_TCCDIR "/usr/local/lib/tcc"
#define CONFIG_TCC_SYSINCLUDEPATHS "/usr/include:/include"
#define CONFIG_TCC_LIBPATHS "{B}:/usr/lib"
#define CONFIG_TCC_CRTPREFIX "/usr/lib"
#define TCC_LIBTCC1 ""
#define CONFIG_SYSROOT ""

#endif
