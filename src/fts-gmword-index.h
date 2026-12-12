/* ICU word presence alongside native substring terms. SPDX-License-Identifier: MIT */
#include "fts-gmword-api.h"
#include <unicode/ubrk.h>
#include <unicode/ustring.h>
#include <memory>
#include <unordered_set>
#include <cerrno>
#include <ctime>
extern "C" {
#include "guid.h"
#include "fts-gmword-mime.h"
#include "mailbox-list.h"
}

static const size_t gmword_max_text = 4U * 1024 * 1024;
static const size_t gmword_max_terms = 131072;
static bool gmword_enabled(struct mail_user *user) {
    const char *setting = mail_user_plugin_getenv(user, "fts_xapian_gmword");
    return setting != nullptr && strcmp(setting, "v1") == 0;
}
static std::string gmword_prefix(unsigned int scope, bool coverage) {
    return std::string(GMWORD_PROFILE) + (scope == 0 ? ":G" : ":S") + (coverage ? "C" : "W");
}

static bool gmword_tokens(const char *text, size_t bytes, std::unordered_set<std::string> &terms) {
    if (bytes > gmword_max_text) return false;
    UErrorCode error = U_ZERO_ERROR;
    int32_t length = 0;
    u_strFromUTF8(nullptr, 0, &length, text, bytes, &error);
    if (error != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(error)) return false;
    std::vector<UChar> value(length + 1);
    error = U_ZERO_ERROR;
    u_strFromUTF8(value.data(), value.size(), &length, text, bytes, &error);
    if (U_FAILURE(error)) return false;
    UBreakIterator *raw = ubrk_open(UBRK_WORD, "root", value.data(), length, &error);
    std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> it(raw, ubrk_close);
    if (U_FAILURE(error)) return false;
    int32_t start = ubrk_first(it.get()), end;
    while ((end = ubrk_next(it.get())) != UBRK_DONE) {
        if (ubrk_getRuleStatus(it.get()) != UBRK_WORD_NONE) {
            char buffer[GMWORD_MAX_WORD + 1];
            int32_t used = 0;
            error = U_ZERO_ERROR;
            u_strToUTF8(buffer, sizeof(buffer), &used, value.data() + start, end - start, &error);
            if (error == U_BUFFER_OVERFLOW_ERROR || used > GMWORD_MAX_WORD) {
                // A longer ICU word cannot equal an eligible shorter query.
            } else if (U_FAILURE(error)) return false;
            else {
                terms.emplace(buffer, used);
                if (terms.size() > gmword_max_terms) return false;
            }
        }
        start = end;
    }
    return true;
}

struct gmword_buffer {
    string_t *value;
    gmword_buffer(): value(str_new(default_pool, 4096)) {}
    ~gmword_buffer() { str_free(&value); }
};
struct gmword_decoder {
    pool_t pool;
    struct message_parser_ctx *parser;
    struct message_decoder_context *decoder;
    explicit gmword_decoder(struct istream *input) {
        pool = pool_alloconly_create("gmword projection", 4096);
        struct message_parser_settings settings;
        i_zero(&settings);
        parser = message_parser_init(pool, input, &settings);
        decoder = message_decoder_init(uni_utf8_to_decomposed_titlecase, static_cast<enum message_decoder_flags>(0));
    }
    ~gmword_decoder() {
        struct message_part *parts;
        message_parser_deinit(&parser, &parts);
        message_decoder_deinit(&decoder);
        pool_unref(&pool);
    }
};

static bool gmword_global(struct mail *mail, std::unordered_set<std::string> &terms) {
    struct istream *input;
    if (mail_get_stream_because(mail, nullptr, nullptr, "gmword projection", &input) < 0) return false;
    i_stream_seek(input, 0);
    gmword_decoder reader(input);
    gmword_buffer text;
    struct message_part *last = nullptr;
    struct gmword_mime mime{};
    struct message_block raw, decoded;
    int ret;
    while ((ret = message_parser_parse_next_block(reader.parser, &raw)) > 0) {
        if (gmword_include(&mime, &raw) && message_decoder_decode_next_block(reader.decoder, &raw, &decoded)) {
            if (decoded.part != last) { str_append_c(text.value, '\n'); last = decoded.part; }
            if (decoded.hdr != nullptr) {
                str_append(text.value, decoded.hdr->name);
                str_append(text.value, ": ");
                str_append_data(text.value, decoded.hdr->full_value, decoded.hdr->full_value_len);
                str_append_c(text.value, '\n');
            } else if (decoded.size > 0) str_append_data(text.value, decoded.data, decoded.size);
            else str_append_c(text.value, '\n');
            if (str_len(text.value) > gmword_max_text) return false;
        }
    }
    return ret < 0 && input->stream_errno == 0 && gmword_tokens(str_c(text.value), str_len(text.value), terms);
}

static bool gmword_subject(struct mail *mail, std::unordered_set<std::string> &terms) {
    const char *const *values;
    if (mail_get_headers(mail, "subject", &values) < 0) return false;
    std::vector<std::string> headers;
    size_t total = 0;
    for (unsigned int i = 0; values[i] != nullptr; i++) {
        size_t bytes = strlen(values[i]);
        total += bytes;
        if (total > gmword_max_text || headers.size() >= gmword_max_terms) return false;
        headers.emplace_back(values[i], bytes);
    }
    for (const auto &value : headers) {
        gmword_buffer text;
        message_header_decode_utf8(reinterpret_cast<const unsigned char *>(value.data()), value.size(),
                                  text.value, uni_utf8_to_decomposed_titlecase);
        if (!gmword_tokens(str_c(text.value), str_len(text.value), terms)) return false;
    }
    return true;
}

static size_t gmword_add(struct mail *mail, Xapian::Document &doc) {
    if (!gmword_enabled(mail->box->storage->user)) return 0;
    struct mailbox_status status;
    mailbox_get_open_status(mail->box, STATUS_UIDVALIDITY, &status);
    std::string generation = ":" + std::to_string(status.uidvalidity);
    size_t added = 1;
    for (unsigned int scope = 0; scope < 2; scope++) {
        std::unordered_set<std::string> terms;
        bool complete = scope == 0 ? gmword_global(mail, terms) : gmword_subject(mail, terms);
        if (!complete) continue;
        for (const auto &word : terms) doc.add_boolean_term(gmword_prefix(scope, false) + word);
        doc.add_boolean_term(gmword_prefix(scope, true) + generation);
        added += terms.size() + 1;
    }
    doc.add_boolean_term(std::string(GMWORD_PROFILE) + ":A" + generation);
    return added;
}

static double gmword_now() {
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return value.tv_sec + value.tv_nsec / 1e9;
}
struct gmword_cursor {
    Xapian::Database db;
    Xapian::PostingIterator covered, end, hit, hit_end;
    Xapian::ValueIterator values, values_end;
    std::vector<uint32_t> covered_uids, hits;
    uint32_t uidnext;
    bool has_word, published = false;
    gmword_cursor(const std::string &path, const std::string &coverage, const std::string &term,
                  uint32_t next): db(path, Xapian::DB_BACKEND_GLASS), uidnext(next), has_word(!term.empty()) {
        covered = db.postlist_begin(coverage); end = db.postlist_end(coverage);
        if (has_word) { hit = db.postlist_begin(term); hit_end = db.postlist_end(term); }
        values = db.valuestream_begin(1); values_end = db.valuestream_end(1);
    }
};

static int gmword_path(struct mailbox *box, std::string &path) {
    struct mailbox_metadata metadata;
    if (mailbox_get_metadata(box, MAILBOX_METADATA_GUID, &metadata) < 0) return -1;
    struct mail_namespace *ns = mailbox_get_namespace(box);
    if (ns->alias_for != nullptr) ns = ns->alias_for;
    const char *root = mailbox_list_get_root_forced(ns->list, MAILBOX_LIST_PATH_TYPE_INDEX);
    if (root == nullptr) return 0;
    path = std::string(root) + "/" XAPIAN_FILE_PREFIX "/db_" + guid_128_to_string(metadata.guid);
    return 1;
}

extern "C" int fts_xapian_gmword_begin_v1(struct mailbox *box, unsigned int scope,
    const char *word, const char *profile, uint32_t uidnext, void **cursor) {
    *cursor = nullptr;
    if (strcmp(profile, GMWORD_PROFILE) != 0 || scope > 2 || strlen(word) > GMWORD_MAX_WORD) return 0;
    if (!gmword_enabled(box->storage->user) || FTS_XAPIAN_USER_CONTEXT(box->storage->user) == nullptr) return 0;
    std::string path;
    int available = gmword_path(box, path);
    if (available != 1) return available;
    struct stat st;
    if (stat(path.c_str(), &st) < 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return -1;
    if (scope == 2) {
        if (stat((path + "_v" XAPIAN_PLUGIN_VERSION).c_str(), &st) < 0 || !S_ISREG(st.st_mode)) return -1;
        if (stat((path + suffixDict).c_str(), &st) < 0 || !S_ISREG(st.st_mode)) return -1;
    }
    try {
        struct mailbox_status status;
        mailbox_get_open_status(box, STATUS_UIDVALIDITY, &status);
        std::string coverage = (scope == 2 ? std::string(GMWORD_PROFILE) + ":A" : gmword_prefix(scope, true)) +
                               ":" + std::to_string(status.uidvalidity);
        std::string term = scope == 2 ? "" : gmword_prefix(scope, false) + word;
        *cursor = new gmword_cursor(path, coverage, term, uidnext);
        return 1;
    } catch (const Xapian::Error &) { return -1; }
      catch (const std::exception &) { return -1; }
}

extern "C" int fts_xapian_gmword_more_v1(void *opaque, double slice_end,
    ARRAY_TYPE(seq_range) *hits, ARRAY_TYPE(seq_range) *covered) {
    auto *cursor = static_cast<gmword_cursor *>(opaque);
    if (cursor->published) return 1;
    try {
        unsigned int work = 0;
        while (cursor->covered != cursor->end) {
            Xapian::docid id = *cursor->covered;
            cursor->values.skip_to(id);
            if (cursor->values == cursor->values_end || cursor->values.get_docid() != id) return -1;
            double uid = Xapian::sortable_unserialise(*cursor->values);
            if (uid < 1 || uid > UINT32_MAX || uid != std::floor(uid)) return -1;
            if (cursor->uidnext == 0 || uid < cursor->uidnext) {
                cursor->covered_uids.push_back(static_cast<uint32_t>(uid));
                if (cursor->has_word && cursor->hit != cursor->hit_end) {
                    cursor->hit.skip_to(id);
                    if (cursor->hit != cursor->hit_end && *cursor->hit == id)
                        cursor->hits.push_back(static_cast<uint32_t>(uid));
                }
            }
            ++cursor->covered;
            if (++work % 256 == 0 && gmword_now() >= slice_end) return 0;
        }
        for (auto *uids : {&cursor->covered_uids, &cursor->hits}) std::sort(uids->begin(), uids->end());
        for (uint32_t uid : cursor->covered_uids) seq_range_array_add(covered, uid);
        for (uint32_t uid : cursor->hits) seq_range_array_add(hits, uid);
        cursor->published = true;
        return 1;
    } catch (const Xapian::Error &) { return -1; }
      catch (const std::exception &) { return -1; }
}

extern "C" void fts_xapian_gmword_close_v1(void **opaque) {
    delete static_cast<gmword_cursor *>(*opaque);
    *opaque = nullptr;
}
