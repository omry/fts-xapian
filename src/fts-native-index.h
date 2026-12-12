/* Copyright (c) 2002-2018 Dovecot authors (native search handling),
   distributed under GNU LGPL-2.1; see COPYING.
   Exact-search candidates from Dovecot's native decoded view. Header/body
   handling mirrors lib-mail/message-search.c (Dovecot authors, LGPL-2.1).
   This is a necessary-condition index: Dovecot still verifies candidate hits. */
#include <array>
#include <cmath>
#include <algorithm>
#include <unordered_set>

static constexpr unsigned int NATIVE_SCOPES = 11;
static constexpr unsigned int NATIVE_TEXT = 0;
static constexpr unsigned int NATIVE_BODY = 10;
static constexpr size_t NATIVE_MAX_TERMS = 131072;
static constexpr size_t NATIVE_MAX_HEADER_VIEW_BYTES = 256*1024;

static std::string native_prefix(unsigned int scope, bool coverage)
{
    return std::string(coverage ? (scope==NATIVE_TEXT ? "XN3c" : "XN2c") : "XN2g") + char('a' + scope);
}

struct native_buffer {
    buffer_t *data;
    explicit native_buffer(size_t size) : data(buffer_create_dynamic(default_pool,size)) {}
    ~native_buffer() { buffer_free(&data); }
};

#include "fts-native-proof.h"

struct native_document {
    Xapian::Document doc;
    native_proofs proof;
    size_t word_terms = 0;
    std::unordered_set<std::string> terms;
    std::array<std::string, NATIVE_SCOPES> tail;
    std::array<bool, NATIVE_SCOPES> complete;
    native_document():proof(doc) { complete.fill(true); }

    void add(unsigned int scope, const void *ptr, size_t size)
    {
        if (!complete[scope] || size == 0) return;
        const char *data = static_cast<const char *>(ptr);
        const std::string prefix = native_prefix(scope, false);
        std::string &carry = tail[scope];
        for (size_t i = 0; i < size; ++i) {
            if (carry.size() < 2) { carry.push_back(data[i]); continue; }
            std::string term = prefix + carry;
            term.push_back(data[i]);
            if (terms.find(term) == terms.end()) {
                if (terms.size() == NATIVE_MAX_TERMS) {
                    complete[scope] = false;
                    break;
                }
                terms.insert(term);
                doc.add_boolean_term(term);
            }
            carry[0] = carry[1];
            carry[1] = data[i];
        }
    }

    void finish(uint32_t uid, bool supported_normalizer)
    {
        proof.finish(supported_normalizer);
        doc.add_value(1, Xapian::sortable_serialise(uid));
        doc.add_boolean_term("Q" + std::to_string(uid));
        bool all = supported_normalizer;
        for (unsigned int h = 0; h < NATIVE_SCOPES; ++h) {
            if (complete[h] && supported_normalizer)
                doc.add_boolean_term(native_prefix(h, true));
            else all = false;
        }
        if (all) doc.add_boolean_term("XEXACT2");
    }
};

struct native_decoder {
    pool_t pool;
    struct message_parser_ctx *parser;
    struct message_decoder_context *decoder;
    native_decoder(struct istream *input, normalizer_func_t *normalizer)
    {
        struct message_parser_settings settings;
        i_zero(&settings);
        settings.hdr_flags = MESSAGE_HEADER_PARSER_FLAG_CLEAN_ONELINE;
        pool = pool_alloconly_create("xapian native view", 16384);
        parser = message_parser_init(pool, input, &settings);
        decoder = message_decoder_init(normalizer, static_cast<enum message_decoder_flags>(0));
    }
    ~native_decoder()
    {
        struct message_part *parts;
        message_parser_deinit(&parser, &parts);
        message_decoder_deinit(&decoder);
        pool_unref(&pool);
    }
};

static bool native_text_type(struct message_header_line *hdr)
{
    struct rfc822_parser_context parser;
    rfc822_parser_init(&parser, hdr->full_value, hdr->full_value_len, NULL);
    rfc822_skip_lwsp(&parser);
    string_t *type = t_str_new(64);
    (void)rfc822_parse_content_type(&parser, type);
    bool text = strncasecmp(str_c(type), "text/", 5) == 0 ||
                strncasecmp(str_c(type), "message/", 8) == 0;
    rfc822_parser_deinit(&parser);
    return text;
}

static void native_header_views(native_document &doc, unsigned int field,
                                struct message_header_line *hdr,
                                normalizer_func_t *normalizer)
{
    if (hdr->full_value_len > NATIVE_MAX_HEADER_VIEW_BYTES) {
        // Avoid multiple large address/whitespace normalization buffers. Only
        // this header scope becomes uncertain; BODY/TEXT remain independent.
        doc.complete[field] = false;
        return;
    }
    native_buffer storage(hdr->full_value_len+32);
    buffer_t *decoded = storage.data;
    string_t *compressed = t_str_new(hdr->full_value_len);
    bool space = false;
    for (size_t i=0; i<hdr->full_value_len; ++i) {
        unsigned char c=hdr->full_value[i];
        if (c==' ' || c=='\t') {
            if (!space) str_append_c(compressed,' ');
            space=true;
        } else {space=false;str_append_c(compressed,c);}
    }
    message_header_decode_utf8(str_data(compressed),str_len(compressed),decoded,normalizer);
    doc.tail[field].clear();
    doc.add(field,decoded->data,decoded->used);
    if (field>=2 && field<=5) {
        // FROM/TO/CC/BCC search the normalized address, while HEADER searches
        // the raw decoded value. Index their union; native verification picks
        // the representation required by this particular search argument.
        struct message_address *address=message_address_parse(pool_datastack_create(),
            hdr->full_value,hdr->full_value_len,UINT_MAX,MESSAGE_ADDRESS_PARSE_FLAG_FILL_MISSING);
        string_t *formatted=t_str_new(hdr->full_value_len);
        message_address_write(formatted,address);
        buffer_set_used_size(decoded,0);
        message_header_decode_utf8(str_data(formatted),str_len(formatted),decoded,normalizer);
        doc.tail[field].clear();
        doc.add(field,decoded->data,decoded->used);
    }
    doc.tail[field].clear();
}

static int native_build_document(struct xapian_fts_backend_update_context *ctx,
                                 uint32_t uid, native_document &doc)
{
    if (!mail_set_uid(ctx->native_mail, uid)) return 0; // Concurrent expunge.
    struct istream *input;
    if (mail_get_stream_because(ctx->native_mail, NULL, NULL,
                               "fts native candidate indexing", &input) < 0)
        return -1;
    normalizer_func_t *normalizer = ctx->ctx.backend->ns->user->default_normalizer;
    native_decoder reader(input, normalizer);
    struct message_part *previous = NULL;
    struct message_block raw, block;
    bool text_body = true;
    int ret;
    while ((ret = message_parser_parse_next_block(reader.parser, &raw)) > 0) {
        if (raw.part != previous) {
            message_decoder_decode_reset(reader.decoder);
            text_body = raw.hdr != NULL;
            previous = raw.part;
            for (auto &tail : doc.tail) tail.clear();
            doc.proof.gap();
        }
        if (raw.hdr != NULL) {
            if (raw.hdr->name_len == 12 &&
                strcasecmp(raw.hdr->name, "Content-Type") == 0) {
                if (raw.hdr->continues) raw.hdr->use_full_value = TRUE;
                else text_body = native_text_type(raw.hdr);
            }
        } else if (!text_body) continue;
        if (!message_decoder_decode_next_block(reader.decoder, &raw, &block)) continue;
        if (block.hdr != NULL) {
            auto *hdr = block.hdr;
            // Do not prove TEXT misses across malformed non-newline headers.
            if(hdr->no_newline)doc.proof.streams[1].complete=false;
            // Native TEXT includes the end-of-headers CRLF too.
            doc.proof.add(1,hdr->name,hdr->name_len);
            doc.proof.add(1,hdr->middle,hdr->middle_len);
            doc.proof.add(1,hdr->full_value,hdr->full_value_len);
            if(!hdr->no_newline)doc.proof.add(1,"\r\n",2);
            doc.add(NATIVE_TEXT, hdr->name, hdr->name_len);
            doc.add(NATIVE_TEXT, hdr->middle, hdr->middle_len);
            doc.add(NATIVE_TEXT, hdr->full_value, hdr->full_value_len);
            if (!hdr->no_newline) doc.add(NATIVE_TEXT, "\r\n", 2);
            long field = fts_backend_xapian_clean_header(hdr->name);
            if (field > 0 && field < 10) {
                doc.tail[field].clear();
                doc.add(field, hdr->full_value, hdr->full_value_len);
                doc.tail[field].clear();
                native_header_views(doc,field,raw.hdr,normalizer);
            }
        } else {
            doc.proof.add(0,block.data,block.size);
            doc.add(NATIVE_TEXT, block.data, block.size);
            doc.add(NATIVE_BODY, block.data, block.size);
        }
    }
    if (ret == 0 || input->stream_errno != 0) {
        i_error("FTS Xapian diagnostic: stage=parser ret=%d errno=%d", ret, input->stream_errno);
        return -1;
    }
    doc.finish(uid, normalizer == uni_utf8_to_decomposed_titlecase);
    doc.word_terms = gmword_add(ctx->native_mail, doc.doc);
    return 1;
}

// Bound writer contention in both ingestion and maintenance. Other errors
// propagate immediately; retrying corrupt/missing databases cannot help.
static Xapian::WritableDatabase *native_open_writer(const char *path, int flags)
{
    auto deadline = std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for (;;) {
        try { return new Xapian::WritableDatabase(path, flags); }
        catch (const Xapian::DatabaseLockError &) {
            if (std::chrono::steady_clock::now() >= deadline) throw;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
}

static bool native_index_uid(struct xapian_fts_backend_update_context *ctx, uint32_t uid)
{
    auto *backend = reinterpret_cast<struct xapian_fts_backend *>(ctx->ctx.backend);
    if (ctx->native_failed || ctx->native_mail == NULL) return false;
    int ret = -1;
    T_BEGIN {
        try {
            native_document doc;
            ret = native_build_document(ctx, uid, doc);
            if (ret > 0) {
                if (backend->dbw == NULL) {
                    backend->dbw = native_open_writer(backend->xap_db,
                        Xapian::DB_CREATE_OR_OPEN | Xapian::DB_BACKEND_GLASS);
                    backend->pending = 0;
                    backend->native_pending_terms = 0;
                }
                backend->dbw->replace_document("Q" + std::to_string(uid), doc.doc);
                ++backend->pending;
                backend->native_pending_terms += doc.terms.size()+doc.proof.postings+doc.word_terms;
                long free_kb = fts_backend_xapian_get_free_memory(0);
                if (backend->pending >= 256 || backend->native_pending_terms >= 1000000 ||
                    (free_kb > 0 && free_kb < long(fts_xapian_settings.lowmemory)*1024)) {
                    backend->dbw->close();
                    delete backend->dbw;
                    backend->dbw = NULL;
                }
            }
        } catch (const Xapian::Error &error) {
            i_error("FTS Xapian diagnostic: stage=xapian type=%s system=%s", error.get_type(), error.get_error_string());
            ret = -1;
        } catch (const std::bad_alloc &) {
            i_error("FTS Xapian diagnostic: stage=allocation"); ret = -1;
        } catch (const std::exception &) {
            i_error("FTS Xapian diagnostic: stage=standard-exception"); ret = -1;
        }
    } T_END;
    if (ret < 0) {
        ctx->native_failed = true;
        ctx->ctx.failed = true;
        i_error("FTS Xapian: native-view indexing failed");
    }
    return ret >= 0;
}

static void native_release_mail(struct xapian_fts_backend_update_context *ctx)
{
    if (ctx->native_mail != NULL) mail_free(&ctx->native_mail);
    if (ctx->native_transaction != NULL)
        mailbox_transaction_rollback(&ctx->native_transaction);
}

struct native_match {Xapian::Query definite,possible; bool exact=false;};

// Bounded positive proofs from already-indexed word pieces. Never infer a miss.
static Xapian::Query native_piece_proofs(const Xapian::Database &db,
    unsigned int scope,const std::string &key,const Xapian::Query &remaining)
{
    if(key.size()<3 || !std::all_of(key.begin(),key.end(),native_word_byte) ||
       db.get_termfreq(native_word_presence(0,key))!=0 ||
       (scope==NATIVE_TEXT && db.get_termfreq(native_word_presence(1,key))!=0))
        return Xapian::Query::MatchNothing;
    Xapian::Enquire sample(db);sample.set_weighting_scheme(Xapian::BoolWeight());
    sample.set_query(remaining);
    if(sample.get_mset(0,65).size()<65)return Xapian::Query::MatchNothing;
    std::vector<Xapian::Query> terms;
    size_t scanned=0,bytes=0;
    for(unsigned int stream=0;stream<(scope==NATIVE_TEXT?2u:1u);++stream) {
        std::string prefix=native_word_presence(stream,"");
        auto end=db.allterms_end(prefix);
        for(auto it=db.allterms_begin(prefix);it!=end && scanned<8192 &&
            bytes<1024*1024 && terms.size()<256;++it) {
            std::string term=*it;++scanned;bytes+=term.size();
            if(term.find(key,prefix.size())!=std::string::npos)terms.emplace_back(term);
        }
    }
    if(terms.empty())return Xapian::Query::MatchNothing;
    return Xapian::Query(Xapian::Query::OP_AND,Xapian::Query("XP1"),
        Xapian::Query(Xapian::Query::OP_OR,terms.begin(),terms.end()));
}

static native_match native_stored_candidates(const Xapian::Database &db,
    unsigned int scope,const std::string &key,Xapian::Query lower,Xapian::Query upper)
{
    if(key.find('\0')!=std::string::npos || db.get_termfreq("XP2")==0)return {lower,upper};
    Xapian::Query remaining(Xapian::Query::OP_AND,
        Xapian::Query(Xapian::Query::OP_AND_NOT,upper,lower),Xapian::Query("XP2"));
    Xapian::Query pieces=native_piece_proofs(db,scope,key,remaining);
    if(!pieces.empty()) {
        lower=Xapian::Query(Xapian::Query::OP_OR,lower,pieces);
        remaining=Xapian::Query(Xapian::Query::OP_AND_NOT,remaining,pieces);
    }
    // A CR/LF-free key cannot span the header/body newline boundary.
    bool text_miss=scope==NATIVE_TEXT && key.find_first_of("\r\n")==std::string::npos;
    Xapian::Query complete_proof("XP2cB");
    if(scope==NATIVE_TEXT)complete_proof=Xapian::Query(Xapian::Query::OP_AND,
        complete_proof,Xapian::Query("XP2cH"));
    bool can_miss=scope==NATIVE_BODY || text_miss;
    std::vector<Xapian::Query> hits,unknown;
    for(bool complete:{true,false}) {
        Xapian::Enquire e(db);e.set_weighting_scheme(Xapian::BoolWeight());
        e.set_docid_order(Xapian::Enquire::ASCENDING);
        e.set_query(Xapian::Query(complete?Xapian::Query::OP_AND:Xapian::Query::OP_AND_NOT,
                                 remaining,complete_proof));
        Xapian::MSet candidates=e.get_mset(0,db.get_doccount());
        for(auto it=candidates.begin();it!=candidates.end();++it) {
            Xapian::Document doc=db.get_document(*it);
            std::string data=doc.get_data();
            bool valid=data.size()>=4 && data.size()<=2*NATIVE_PROOF_BYTES+4 &&
                       data.compare(0,4,"XP2\0",4)==0;
            bool found=valid && data.find(key,4)!=std::string::npos;
            if(!found && !(complete && can_miss))continue;
            double value=Xapian::sortable_unserialise(doc.get_value(1));
            if(value<1 || value>UINT32_MAX || value!=std::floor(value))
                throw Xapian::DatabaseCorruptError("FTS candidate UID is invalid");
            uint32_t uid=static_cast<uint32_t>(value);
            if(found || !valid)(found?hits:unknown).emplace_back("Q"+std::to_string(uid));
        }
    }
    if(!hits.empty())lower=Xapian::Query(Xapian::Query::OP_OR,lower,
        Xapian::Query(Xapian::Query::OP_OR,hits.begin(),hits.end()));
    if(can_miss)upper=Xapian::Query(Xapian::Query::OP_OR,lower,
        Xapian::Query(Xapian::Query::OP_OR,
            Xapian::Query(Xapian::Query::OP_OR,unknown.begin(),unknown.end()),
            Xapian::Query(Xapian::Query::OP_AND_NOT,upper,
                Xapian::Query(Xapian::Query::OP_AND,Xapian::Query("XP2"),complete_proof))));
    return {lower,upper,native_subset(db,upper,lower)};
}

static native_match native_candidates(struct fts_backend *backend,
                                       const Xapian::Database &db,
                                       unsigned int scope, const char *value)
{
    auto *normalizer = backend->ns->user->default_normalizer;
    if (value == NULL || normalizer != uni_utf8_to_decomposed_titlecase)
        return {Xapian::Query::MatchNothing,Xapian::Query::MatchAll};
    native_buffer storage(strlen(value)+32);
    buffer_t *buffer = storage.data;
    int result = normalizer(reinterpret_cast<const unsigned char *>(value), strlen(value), buffer);
    std::string key(reinterpret_cast<const char *>(buffer->data), buffer->used);
    if (result < 0) return {Xapian::Query::MatchNothing,Xapian::Query::MatchAll};
    Xapian::Query upper=Xapian::Query::MatchAll;
    if(key.size()>=3) {
    std::vector<std::pair<Xapian::doccount, std::string>> grams;
    const std::string prefix = native_prefix(scope, false);
    for (size_t i = 0; i < 32 && i <= key.size()-3; ++i) {
        size_t pos = key.size() <= 34 ? i : i*(key.size()-3)/31;
        std::string term = prefix + key.substr(pos, 3);
        grams.emplace_back(db.get_termfreq(term), term);
    }
    std::sort(grams.begin(), grams.end());
    std::vector<Xapian::Query> clauses;
    std::string previous;
    for (const auto &gram : grams) {
        if (clauses.size() == 4) break;
        if (gram.second == previous) continue;
        previous = gram.second;
        clauses.emplace_back(gram.second);
    }
    Xapian::Query possible(Xapian::Query::OP_AND, clauses.begin(), clauses.end());
    upper=Xapian::Query(Xapian::Query::OP_OR, possible,
        Xapian::Query(Xapian::Query::OP_AND_NOT, Xapian::Query::MatchAll,
                      Xapian::Query(native_prefix(scope, true))));
    }
    if((scope!=NATIVE_BODY&&scope!=NATIVE_TEXT)||key.empty()||key.size()>NATIVE_PROOF_KEY)
        return {Xapian::Query::MatchNothing,upper};
    Xapian::Query fast=native_proof_key(scope,key,true);
    if(native_subset(db,upper,fast))return {fast,fast,true};
    Xapian::Query lower=Xapian::Query(Xapian::Query::OP_OR,fast,
        Xapian::Query(Xapian::Query::OP_AND,
            Xapian::Query(Xapian::Query::OP_AND_NOT,upper,fast),native_proof_key(scope,key,false)));
    if(scope==NATIVE_BODY) {
        if(native_subset(db,upper,Xapian::Query("XP1cB")))return {lower,lower,true};
        upper=Xapian::Query(Xapian::Query::OP_OR,lower,
            Xapian::Query(Xapian::Query::OP_AND_NOT,upper,Xapian::Query("XP1cB")));
    }
    return native_stored_candidates(db,scope,key,lower,upper);
}
