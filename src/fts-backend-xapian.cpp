/* Copyright (c) 2019 Joan Moreau <jom@grosjo.net>, see the included COPYING file */

#include <xapian.h>
#include <thread>
#include <cstdio>
#include <vector>
#include <mutex>
#include <regex>
#include <chrono>
#include <cmath>
extern "C" {
#include "fts-xapian-plugin.h"
#include "istream.h"
#include "str.h"
#include "rfc822-parser.h"
#include "message-parser.h"
#include "message-decoder.h"
#include "message-header-decode.h"
#include "message-address.h"
}
#include "fts-backend-xapian.h"
#include <dirent.h>
#include <filesystem>
#include <unicode/utypes.h>
#include <unicode/unistr.h>
#include <unicode/translit.h> 
#include <sys/time.h>
#if defined(__FreeBSD__) || defined(__NetBSD__)
#include <sys/vmmeter.h>
#endif

#include <pwd.h>
#include <grp.h>
#include <sys/stat.h>

#include <syslog.h>

class XDoc;
class XDocsWriter;

struct xapian_fts_backend
{
	struct fts_backend backend;
	char * path;

	char * guid;
	char * boxname;

	char * xap_db;
	char * exp_db;
	char * version_file;
	char * dict_db;
	long dict_nb;

	sqlite3 * ddb;
	Xapian::WritableDatabase * dbw;
	long pending;
	size_t native_pending_terms;

	char * old_guid;
	char * old_boxname;

		  std::vector<XDoc *> docs;
	std::vector<XDocsWriter *> threads;
	std::timed_mutex mutex;
	std::unique_lock<std::timed_mutex> * mutex_t;
	unsigned int max_threads;

#ifdef FTS_DOVECOT24
	struct event *event;
#endif

	long lastuid;
	long total_docs;
	long start_time;
};

struct xapian_fts_backend_update_context
{
	struct fts_backend_update_context ctx;
	char * tbi_field=NULL;
	bool isattachment=false;
	bool tbi_isfield;
	uint32_t tbi_uid=0;
	struct mail *native_mail;
	struct mailbox_transaction_context *native_transaction;
	uint32_t native_uid;
	bool native_failed;
};

static struct fts_xapian_settings fts_xapian_settings;

struct event_category event_category_fts_xapian = {
		  .parent = &event_category_fts,
		  .name = XAPIAN_LABEL
};

#include "fts-backend-xapian-functions.cpp"
#include "fts-gmword-index.h"
#include "fts-native-index.h"
#include "fts-gmword-backfill.h"


static struct fts_backend *fts_backend_xapian_alloc(void)
{
	struct xapian_fts_backend *backend;

	backend = i_new(struct xapian_fts_backend, 1);
	backend->backend = fts_backend_xapian;
	return &backend->backend;
}

static int fts_backend_xapian_init(struct fts_backend *_backend, const char **error_r)
{
	(void)error_r;

	struct xapian_fts_backend *backend = (struct xapian_fts_backend *)_backend;

	backend->xap_db = NULL;
	backend->exp_db = NULL;
	backend->dict_db = NULL;

	backend->docs.clear();
	backend->threads.clear();
	backend->total_docs =0;
	
	backend->lastuid = -1;

	backend->dbw = NULL;
	backend->ddb = NULL;
	backend->guid = NULL;
	backend->path = NULL;
	backend->old_guid = NULL;
	backend->old_boxname = NULL;

	struct fts_xapian_user *fuser = FTS_XAPIAN_USER_CONTEXT(_backend->ns->user);
	
#ifdef FTS_DOVECOT24
	backend->event = event_create(_backend->event);
	event_add_category(backend->event, &event_category_fts_xapian);

	if (fts_xapian_mail_user_get(_backend->ns->user, backend->event, &fuser, error_r) < 0) 
	{
		event_unref(&backend->event);
		return -1;
	}
	fts_xapian_settings.verbose = fuser->set->verbose;
	fts_xapian_settings.maxthreads = fuser->set->maxthreads;
	fts_xapian_settings.partial = fuser->set->partial;
	fts_xapian_settings.lowmemory = fuser->set->lowmemory;
#else	
	fts_xapian_settings = fuser->set;
#endif

	if(fts_xapian_settings.maxthreads>0)
	{
		backend->max_threads=fts_xapian_settings.maxthreads;
	}
	else
	{
		backend->max_threads = std::thread::hardware_concurrency()-1;
	}
	if(backend->max_threads<2) backend->max_threads = 2;

	if(fts_backend_xapian_set_path(backend)<0) return -1;

	openlog("xapian-docswriter",0,LOG_MAIL);

	if(fts_xapian_settings.verbose>0) i_info("FTS Xapian: Starting version %s with partial=%d verbose=%d max_threads=%u lowmemory=%d MB", XAPIAN_PLUGIN_VERSION, fts_xapian_settings.partial,fts_xapian_settings.verbose,backend->max_threads,fts_xapian_settings.lowmemory);

	return 0;
}

static void fts_backend_xapian_deinit(struct fts_backend *_backend)
{
	struct xapian_fts_backend *backend = (struct xapian_fts_backend *)_backend;

	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: Deinit %s)",backend->path);

	if(backend->guid != NULL) fts_backend_xapian_unset_box(backend);

	if(backend->old_guid != NULL) i_free(backend->old_guid);
	backend->old_guid = NULL;

	if(backend->old_boxname != NULL) i_free(backend->old_boxname);
	backend->old_boxname = NULL;

	if(backend->path != NULL) i_free(backend->path);
	backend->path = NULL;

#ifdef FTS_DOVECOT24
	event_unref(&backend->event);
#endif

	i_free(backend);

	closelog();
}


static int fts_backend_xapian_get_last_uid(struct fts_backend *_backend, struct mailbox *box, uint32_t *last_uid_r)
{
	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: fts_backend_xapian_get_last_uid");

	struct xapian_fts_backend *backend = (struct xapian_fts_backend *)_backend;

	*last_uid_r = 0;

	if(fts_backend_xapian_set_box(backend, box) < 0)
	{
		i_error("FTS Xapian: get_last_uid: Can not select mailbox '%s'",box->name);
		return -1;
	}

	Xapian::Database * dbr;
	if(!fts_backend_xapian_open_readonly(backend, &dbr))
	{
		i_error("FTS Xapian: GetLastUID: Can not open db RO (%s)",backend->xap_db);
		return 0;
	}

	try
	{
		*last_uid_r = Xapian::sortable_unserialise(dbr->get_value_upper_bound(1));
	}
	catch(Xapian::Error e)
	{
		i_warning("FTS Xapian: fts_backend_xapian_get_last_uid for '%s' (%s)",backend->boxname,backend->guid);
		i_warning("FTS Xapian: %s",e.get_msg().c_str());
	}

	dbr->close();
	delete(dbr);
	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: Get last UID of %s (%s) = %d",backend->boxname,backend->guid,*last_uid_r);

	return 0;
}


static struct fts_backend_update_context * fts_backend_xapian_update_init(struct fts_backend *_backend)
{
	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: fts_backend_update_context");

	struct xapian_fts_backend_update_context *ctx;

	ctx = i_new(struct xapian_fts_backend_update_context, 1);
	ctx->ctx.backend = _backend;
	return &ctx->ctx;
}

static int fts_backend_xapian_update_deinit(struct fts_backend_update_context *_ctx)
{
    auto *ctx = reinterpret_cast<struct xapian_fts_backend_update_context *>(_ctx);
    auto *backend = reinterpret_cast<struct xapian_fts_backend *>(_ctx->backend);
    native_release_mail(ctx);
    bool failed = ctx->native_failed;
    try {
        if (backend->dbw != NULL) {
            backend->dbw->close();
            delete backend->dbw;
            backend->dbw = NULL;
        }
    } catch (const Xapian::Error &) { failed = true; }
    i_free(ctx);
    return failed ? -1 : 0;
}

static void fts_backend_xapian_update_set_mailbox(struct fts_backend_update_context *_ctx, struct mailbox *box)
{
    auto *ctx = reinterpret_cast<struct xapian_fts_backend_update_context *>(_ctx);
    auto *backend = reinterpret_cast<struct xapian_fts_backend *>(_ctx->backend);
    native_release_mail(ctx);
    ctx->native_uid = 0;
    if (box == NULL) return;
    if (fts_backend_xapian_set_box(backend, box) < 0) {
        ctx->native_failed = true;
        return;
    }
    ctx->native_transaction = mailbox_transaction_begin(box,
        static_cast<enum mailbox_transaction_flags>(MAILBOX_TRANSACTION_FLAG_NO_CACHE_DEC |
                                                   MAILBOX_TRANSACTION_FLAG_NO_NOTIFY),
        "fts native candidate view");
    ctx->native_mail = mail_alloc(ctx->native_transaction, static_cast<enum mail_fetch_field>(0), NULL);
}

static void fts_backend_xapian_update_expunge(struct fts_backend_update_context *_ctx, uint32_t uid)
{
	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: fts_backend_xapian_update_expunge");

	struct xapian_fts_backend_update_context *ctx = (struct xapian_fts_backend_update_context *)_ctx;
	struct xapian_fts_backend *backend = (struct xapian_fts_backend *)ctx->ctx.backend;

	sqlite3 * expdb = NULL;
	if(fts_xapian_settings.verbose>0) i_info("FTS Xapian: Opening expunge DB(%s)",backend->exp_db);

	if(sqlite3_open_v2(backend->exp_db,&expdb,SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_READWRITE,NULL))
	{
		i_error("FTS Xapian: Expunging UID=%d : Can not open %s",uid,backend->exp_db);
		return;
	}
	char *zErrMsg = 0;
	char * u = i_strdup_printf(replaceExpUID,uid);
	if(sqlite3_exec(expdb,u,NULL,0,&zErrMsg) != SQLITE_OK)
	{
		i_error("FTS Xapian: Expunging (3) UID=%d : Can not add UID : %s",uid,zErrMsg);
		if(zErrMsg!=NULL) sqlite3_free(zErrMsg);
	}
	i_free(u);
	sqlite3_close(expdb);
	if(fts_xapian_settings.verbose>0) i_info("FTS Xapian : Expunge done");
}

static bool fts_backend_xapian_update_set_build_key(struct fts_backend_update_context *_ctx,
                                                   const struct fts_backend_build_key *key)
{
    auto *ctx = reinterpret_cast<struct xapian_fts_backend_update_context *>(_ctx);
    if (ctx->native_uid != key->uid) {
        ctx->native_uid = key->uid;
        native_index_uid(ctx, key->uid);
    }
    // The native decoded view is already indexed. The outer FTS parser can
    // skip transformed header/body payloads (HTML stripping, address rewriting).
    return FALSE;
}

static void fts_backend_xapian_update_unset_build_key(struct fts_backend_update_context *_ctx)
{
	struct xapian_fts_backend_update_context *ctx = (struct xapian_fts_backend_update_context *)_ctx;

	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: fts_backend_xapian_update_unset_build_key");

	if(ctx->tbi_field!=NULL)
	{
		i_free(ctx->tbi_field);
	}
	ctx->tbi_uid=0;
	ctx->tbi_field=NULL;
}

static int fts_backend_xapian_refresh(struct fts_backend * _backend)
{
	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: fts_backend_xapian_refresh");

	return 0;
}

static int fts_backend_xapian_update_build_more(struct fts_backend_update_context *_ctx, const unsigned char *data, size_t size)
{
	struct xapian_fts_backend_update_context *ctx = (struct xapian_fts_backend_update_context *)_ctx;
	struct xapian_fts_backend *backend = (struct xapian_fts_backend *) ctx->ctx.backend;

	if(ctx->tbi_uid<1) return 0;
	if(strlen(ctx->tbi_field)<1) return 0;
	if(data == NULL) return 0;

	const char * d = (const char *) data;
	if(strlen(d)<(unsigned long)fts_xapian_settings.partial) return 0;

	long h = atol(ctx->tbi_field);

	if(backend->docs.size()>0) backend->docs.front()->raw_load(h,d,size,fts_xapian_settings.verbose,"fts_backend_xapian_index");
			
	return 0;
}

static int fts_backend_xapian_optimize(struct fts_backend *_backend)
{
    auto *backend = reinterpret_cast<struct xapian_fts_backend *>(_backend);
    DIR *dirp = opendir(backend->path);
    if (dirp == NULL) return -1;
    int ret = 0;
    struct dirent *entry;
    while ((entry = readdir(dirp)) != NULL) {
        std::string name = entry->d_name;
        if (!name.starts_with("db_") || !name.ends_with(suffixExp)) continue;
        // readdir names are relative to the index directory, not process cwd.
        std::string path = std::string(backend->path)+"/"+name;
        struct stat sb;
        if (stat(path.c_str(), &sb) != 0 || !S_ISREG(sb.st_mode)) continue;
        sqlite3 *raw = NULL;
        int opened = sqlite3_open_v2(path.c_str(), &raw,
            SQLITE_OPEN_FULLMUTEX | SQLITE_OPEN_READWRITE, NULL);
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> expdb(raw, sqlite3_close);
        if (opened != SQLITE_OK) { ret = -1; continue; }
        try {
            std::unique_ptr<Xapian::WritableDatabase> db;
            for (;;) {
                // Bound queue memory and transaction size even after a long
                // maintenance gap. Keep queued UIDs until Xapian commits.
                std::vector<uint32_t> uids;
                if (sqlite3_exec(raw, "select ID from expunges order by ID limit 1024;",
                    fts_backend_xapian_sqlite3_vector_int, &uids, NULL) != SQLITE_OK)
                    throw std::runtime_error("expunge queue read");
                if (uids.empty()) break;
                if (!db) {
                    std::string index = path.substr(0,path.size()-strlen(suffixExp));
                    db.reset(native_open_writer(index.c_str(), Xapian::DB_OPEN |
                                                Xapian::DB_BACKEND_GLASS));
                }
                // Q<uid> is shared by native and legacy index formats. Deleting
                // by term avoids one ranked search and Document load per UID.
                for (uint32_t uid : uids) db->delete_document("Q"+std::to_string(uid));
                db->commit();
                // Crash/retry before queue removal is safe: deletions are
                // idempotent. Never drop queue rows before index persistence.
                if (sqlite3_exec(raw,"begin immediate;",NULL,NULL,NULL) != SQLITE_OK)
                    throw std::runtime_error("expunge queue lock");
                for (uint32_t uid : uids) {
                    std::string sql = "delete from expunges where ID="+std::to_string(uid)+";";
                    if (sqlite3_exec(raw,sql.c_str(),NULL,NULL,NULL) != SQLITE_OK)
                        throw std::runtime_error("expunge queue delete");
                }
                if (sqlite3_exec(raw,"commit;",NULL,NULL,NULL) != SQLITE_OK)
                    throw std::runtime_error("expunge queue commit");
            }
            if (db) db->close();
        } catch (const Xapian::Error &) {
            i_error("FTS Xapian: expunge maintenance failed; queued UIDs retained");
            ret = -1;
        } catch (const std::exception &) {
            i_error("FTS Xapian: expunge maintenance failed; queued UIDs retained");
            ret = -1;
        }
        // Also releases any incomplete SQLite transaction after failure.
    }
    closedir(dirp);
    return ret;
}

static int fts_backend_xapian_rescan(struct fts_backend *_backend)
{
	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: fts_backend_xapian_rescan");

	struct xapian_fts_backend *backend = (struct xapian_fts_backend *) _backend;

	struct stat sb;
	if(!( (stat(backend->path, &sb)==0) && S_ISDIR(sb.st_mode)))
	{
		i_error("FTS Xapian: Index folder (%s) inexistent",backend->path);
		return -1;
	}

	std::error_code errorCode;
	if(fts_xapian_settings.verbose>0) i_info("FTS Xapian: Rescan by deleting %s",backend->path);
	std::filesystem::remove_all(backend->path,errorCode);

	return 0;
}

/* Gram conjunctions are necessary conditions, not exact substring proofs.
   Keep lower and upper
   bounds and let Dovecot verify uncertain messages against the original query.
   In particular, NOT must swap the bounds; complementing an approximate match
   set alone would discard real matches. */
struct xapian_match_bounds {
	Xapian::Query definite;
	Xapian::Query possible;
    bool exact=false;
};

static xapian_match_bounds
fts_backend_xapian_bounds(struct fts_backend *backend, struct mail_search_arg *args, const Xapian::Database &db,
			 bool and_args)
{
	xapian_match_bounds result = {
		and_args ? Xapian::Query::MatchAll : Xapian::Query::MatchNothing,
		and_args ? Xapian::Query::MatchAll : Xapian::Query::MatchNothing, true
	};
	bool handled = false;
	for (struct mail_search_arg *a = args; a != NULL; a = a->next) {
		long header;
		switch (a->type) {
		case SEARCH_TEXT: header = NATIVE_TEXT; break;
		case SEARCH_BODY: header = NATIVE_BODY; break;
		case SEARCH_HEADER:
		case SEARCH_HEADER_ADDRESS:
		case SEARCH_HEADER_COMPRESS_LWSP:
			header = a->hdr_field_name == NULL ? -1 :
				fts_backend_xapian_clean_header(a->hdr_field_name);
			if (header < 1) continue; /* Dovecot evaluates unindexed headers. */
            if (a->type == SEARCH_HEADER_ADDRESS && (header<2 || header>5)) continue;
			break;
		default: continue; /* Dovecot handles nested levels and other predicates. */
		}
		if (a->no_fts) continue;
		auto match = native_candidates(backend, db, header, a->value.str);
		xapian_match_bounds leaf = { match.definite, match.possible, match.exact };
		if (a->match_not) {
			leaf.definite = Xapian::Query(Xapian::Query::OP_AND_NOT,
				Xapian::Query::MatchAll, match.possible);
			leaf.possible = Xapian::Query(Xapian::Query::OP_AND_NOT,
                Xapian::Query::MatchAll, match.definite);
		}
		Xapian::Query::op op = and_args ? Xapian::Query::OP_AND : Xapian::Query::OP_OR;
        result.exact=result.exact&&leaf.exact;
		result.definite = Xapian::Query(op, result.definite, leaf.definite);
		result.possible = Xapian::Query(op, result.possible, leaf.possible);
		a->match_always = true;
		handled = true;
	}
	if (!handled) return { Xapian::Query::MatchNothing, Xapian::Query::MatchAll };
	return result;
}

static void
fts_backend_xapian_collect(Xapian::Database &db, const Xapian::Query &query,
			  ARRAY_TYPE(seq_range) *uids)
{
    if (query.empty()) return;
    Xapian::Enquire enquire(db);
    enquire.set_query(query);
    enquire.set_weighting_scheme(Xapian::BoolWeight());
    enquire.set_docid_order(Xapian::Enquire::ASCENDING);
    Xapian::MSet matches = enquire.get_mset(0, db.get_doccount());
    std::vector<uint32_t> ordered;
    ordered.reserve(matches.size());
    auto values = db.valuestream_begin(1);
    for (auto it = matches.begin(); it != matches.end(); ++it) {
        values.skip_to(*it);
        if (values == db.valuestream_end(1) || values.get_docid() != *it)
            throw Xapian::DatabaseCorruptError("FTS candidate UID is absent");
        double uid = Xapian::sortable_unserialise(*values);
        if (uid < 1 || uid > UINT32_MAX || uid != std::floor(uid))
            throw Xapian::DatabaseCorruptError("FTS candidate UID is invalid");
        ordered.push_back(static_cast<uint32_t>(uid));
    }
    // UID insertion otherwise becomes quadratic on shuffled old docids.
    std::sort(ordered.begin(), ordered.end());
    for (uint32_t uid : ordered) seq_range_array_add(uids, uid);
}

static int fts_backend_xapian_lookup(struct fts_backend *_backend, struct mailbox *box, struct mail_search_arg *args, enum fts_lookup_flags flags, struct fts_result *result)
{
	struct xapian_fts_backend *backend = (struct xapian_fts_backend *)_backend;
	if (fts_backend_xapian_set_box(backend, box) < 0) return -1;
	i_array_init(&result->definite_uids, 0);
	i_array_init(&result->maybe_uids, 0);
	i_array_init(&result->scores, 0);
	Xapian::Database *db;
	if (!fts_backend_xapian_open_readonly(backend, &db)) return -1;
	int status = 0;
	try {
		xapian_match_bounds bounds = fts_backend_xapian_bounds(_backend, args, *db,
			(flags & FTS_LOOKUP_FLAG_AND_ARGS) != 0);
		fts_backend_xapian_collect(*db, bounds.definite, &result->definite_uids);
		if(!bounds.exact)fts_backend_xapian_collect(*db, Xapian::Query(Xapian::Query::OP_AND_NOT,
			bounds.possible, bounds.definite), &result->maybe_uids);
	} catch (const Xapian::Error &error) {
		i_error("FTS Xapian: candidate lookup failed");
		status = -1;
	} catch (const std::exception &) {
		i_error("FTS Xapian: candidate allocation failed");
		status = -1;
	}
	db->close();
	delete db;
	return status;
}

static int fts_backend_xapian_lookup_multi(struct fts_backend *_backend, struct mailbox *const boxes[], struct mail_search_arg *args, enum fts_lookup_flags flags, struct fts_multi_result *result)
{
	if(fts_xapian_settings.verbose>1) i_info("FTS Xapian: fts_backend_xapian_lookup_multi");

	ARRAY(struct fts_result) box_results;

	struct fts_result *box_result;
	int i;

	p_array_init(&box_results, result->pool, 0);
	for (i = 0; boxes[i] != NULL; i++)
	{
		box_result = array_append_space(&box_results);
		box_result->box = boxes[i];
		if(fts_backend_xapian_lookup(_backend, boxes[i], args, flags, box_result)<0)
		{
			void* p=&box_results;
			p_free(result->pool, p);
			return -1;
		}
	}

	array_append_zero(&box_results);
	result->box_results = array_idx_modifiable(&box_results, 0);

	return 0;
}

struct fts_backend fts_backend_xapian =
{
	.name = "xapian",
	.flags = FTS_BACKEND_FLAG_BUILD_FULL_WORDS,
	.v = {
		.alloc = fts_backend_xapian_alloc,
		.init = fts_backend_xapian_init,
		.deinit = fts_backend_xapian_deinit,
		.get_last_uid = fts_backend_xapian_get_last_uid,
		.update_init = fts_backend_xapian_update_init,
		.update_deinit = fts_backend_xapian_update_deinit,
		.update_set_mailbox = fts_backend_xapian_update_set_mailbox,
		.update_expunge = fts_backend_xapian_update_expunge,
		.update_set_build_key = fts_backend_xapian_update_set_build_key,
		.update_unset_build_key = fts_backend_xapian_update_unset_build_key,
		.update_build_more = fts_backend_xapian_update_build_more,
		.refresh = fts_backend_xapian_refresh,
		.rescan = fts_backend_xapian_rescan,
		.optimize = fts_backend_xapian_optimize,
		.can_lookup = fts_backend_default_can_lookup,
		.lookup = fts_backend_xapian_lookup,
		.lookup_multi = fts_backend_xapian_lookup_multi,
	}
};
