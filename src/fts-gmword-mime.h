/* Match Dovecot 2.3 message-search.c part selection (LGPL-2.1).
 * Keep MIME headers, but decode payloads only for text and message parts.
 * State is per parser and survives cooperative yields. */
#ifndef FTS_GMWORD_MIME_H
#define FTS_GMWORD_MIME_H
#include "rfc822-parser.h"
struct gmword_mime {
    struct message_part *part;
    bool text;
};
static inline bool gmword_include(struct gmword_mime *state, struct message_block *raw)
{
    struct message_header_line *hdr = raw->hdr;
    if (raw->part != state->part) {
        state->part = raw->part;
        state->text = hdr != NULL;
    }
    if (hdr == NULL) return state->text;
    if (hdr->name_len == 12 && strcasecmp(hdr->name, "Content-Type") == 0) {
        if (hdr->continues) {
            hdr->use_full_value = TRUE;
        } else {
            T_BEGIN {
                struct rfc822_parser_context parser;
                rfc822_parser_init(&parser, hdr->full_value, hdr->full_value_len, NULL);
                rfc822_skip_lwsp(&parser);
                string_t *type = t_str_new(64);
                (void)rfc822_parse_content_type(&parser, type);
                state->text = strncasecmp(str_c(type), "text/", 5) == 0 ||
                              strncasecmp(str_c(type), "message/", 8) == 0;
                rfc822_parser_deinit(&parser);
            } T_END;
        }
    }
    return TRUE;
}
#endif
