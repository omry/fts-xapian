/* Optional, versioned bridge to fts-xapian. SPDX-License-Identifier: MIT */
#ifndef FTS_GMWORD_API_H
#define FTS_GMWORD_API_H
#include "seq-range-array.h"
#include <unicode/uchar.h>
#include <unicode/uvernum.h>
#define GMWORD_PROFILE "GW4-" U_ICU_VERSION "-" U_UNICODE_VERSION "-N3"
#define GMWORD_MAX_WORD 200
#ifdef GMWORD_OPTIONAL_API
#define GMWORD_API __attribute__((weak))
#else
#define GMWORD_API
#endif
#ifdef __cplusplus
extern "C" {
#endif
struct mailbox;
struct mail;
/* Update only an existing UID. No database creation, reset or new UID insertion.
 * Returns 0 on success and -1 for failure or interruption. */
struct gmword_counts {
    uint32_t processed, skipped, global_complete, subject_complete;
};
int fts_xapian_gmword_backfill_v1(struct mailbox *box, struct mail *mail,
    const char *profile, uint32_t first, uint32_t last, struct gmword_counts *counts,
    bool (*stopping)(void)) GMWORD_API;
/* scope0: decoded global text;1: top-level subject;2: attempted backfill marker.
 * begin:1=opened,0=unavailable/fallback,-1=error. more:1=done,0=yield,-1=error.
 * UID arrays must be initialized; only a completed cursor publishes arrays.
 * close is mandatory after any opened cursor, including cancel/error. */
int fts_xapian_gmword_begin_v1(struct mailbox *box, unsigned int scope,
    const char *word, const char *profile, uint32_t uidnext, void **cursor) GMWORD_API;
int fts_xapian_gmword_more_v1(void *cursor, double slice_end,
    ARRAY_TYPE(seq_range) *hits, ARRAY_TYPE(seq_range) *covered) GMWORD_API;
void fts_xapian_gmword_close_v1(void **cursor) GMWORD_API;
#ifdef __cplusplus
}
#endif
#undef GMWORD_API
#endif
