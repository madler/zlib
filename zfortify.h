/* zfortify.h -- private defaults for glibc CMake builds */

/* Respect the caller's setting and avoid fortification without optimization. */
#if !defined(_FORTIFY_SOURCE) && defined(__OPTIMIZE__) && __OPTIMIZE__ > 0
#  define _FORTIFY_SOURCE 2
#endif
