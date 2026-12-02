#ifndef PROVEN_LOCALE_UMBRELLA_H
#define PROVEN_LOCALE_UMBRELLA_H

/**
 * @file proven_locale.h
 * @brief Entry point for the locale library, proven_locale (RFC-0065): calendars, and places' ways of
 *        writing, as objects that are passed. It stands on the base library's public headers alone and is built from the same tree,
 *        under one version.
 *
 * Its headers live in locale/include: add that directory to the include path, compile locale/src with
 * the base library, and proven.h includes this file too. No state; nothing allocates but the
 * factory and the file reader, through the caller's allocator. Part of the freestanding profile. The
 * ready locales' names are in proven/locale_ready.h, which a program that names them includes.
 */

#include "proven.h"
#include "proven/calendar.h"
#include "proven/locale.h"

#endif /* PROVEN_LOCALE_UMBRELLA_H */
