/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_HTTP_PRIORITY_H
#define PROVEN_INTERNAL_HTTP_PRIORITY_H

/* HTTP priorities (RFC 9218; RFC-0087): what the `Priority` field and the PRIORITY_UPDATE
 * frame both carry. Internal: the event server's, and the engines' under it. */

#include "proven/http.h"

/* One value in a byte: the urgency in the low three bits, and PROVEN_HTTP_PRIO_INCREMENTAL. */
#define PROVEN_HTTP_PRIO_URGENCY 7u
#define PROVEN_HTTP_PRIO_INCREMENTAL 8u
#define PROVEN_HTTP_PRIO_DEFAULT ((proven_u8)3)      /* section 4: urgency 3, not incremental */

/* Read `text`, a Structured Fields dictionary (RFC 8941 section 3.2), over `*prio`: what it says
 * of `u` and `i` replaces what is there, the last of a key counting. An unknown key is passed
 * over, and `u` or `i` with a value out of range or of another type is its default. False, and
 * `*prio` untouched, when it does not parse. */
[[nodiscard]]
bool proven_http_priority_read_(proven_mem_view_t text, proven_u8 *prio);

/* What a request's fields say: its `priority` fields in order, as one list; the default when
 * there is none, or when one does not parse. */
[[nodiscard]]
proven_u8 proven_http_priority_of_(const proven_http_header_t *fields, proven_size_t count);

#endif
