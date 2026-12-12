/* Existing-index-only word backfill. SPDX-License-Identifier: MIT */
static bool gmword_existing_files(const std::string &path)
{
    struct stat st;
    if (lstat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    for (const char *suffix : {"/iamglass", "/termlist.glass", "/postlist.glass",
                               "_v" XAPIAN_PLUGIN_VERSION, suffixDict, suffixExp}) {
        if (lstat((path + suffix).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    }
    return true;
}

static bool gmword_has(const Xapian::Database &db, const std::string &term, Xapian::docid id)
{
    auto it = db.postlist_begin(term);
    if (it == db.postlist_end(term)) return false;
    it.skip_to(id);
    return it != db.postlist_end(term) && *it == id;
}

/* Do not enter the normal backend's set_box path. It can reset an incomplete
 * database. Never advance ordinary FTS high water by inserting missing UIDs. */
extern "C" int fts_xapian_gmword_backfill_v1(struct mailbox *box, struct mail *mail,
    const char *profile, uint32_t first, uint32_t last, struct gmword_counts *counts,
    bool (*stopping)(void))
{
    if (mail->box != box || first == 0 || last < first || last - first >= 1000 ||
        strcmp(profile, GMWORD_PROFILE) != 0 || !gmword_enabled(box->storage->user) ||
        FTS_XAPIAN_USER_CONTEXT(box->storage->user) == nullptr) return -1;
    try {
        std::string path;
        if (gmword_path(box, path) != 1 || !gmword_existing_files(path)) return -1;
        Xapian::WritableDatabase db(path, Xapian::DB_OPEN | Xapian::DB_BACKEND_GLASS);
        if (!gmword_existing_files(path)) return -1;
        struct mailbox_status status;
        mailbox_get_open_status(box, STATUS_UIDVALIDITY, &status);
        const std::string generation = ":" + std::to_string(status.uidvalidity);
        const auto attempted = std::string(GMWORD_PROFILE) + ":A" + generation;
        const auto global = gmword_prefix(0, true) + generation;
        const auto subject = gmword_prefix(1, true) + generation;
        auto *normalizer = mailbox_get_namespace(box)->user->default_normalizer;
        unsigned int pending = 0;
        size_t terms = 0;
        *counts = {};
        for (uint32_t uid = first;; ++uid) {
            if (stopping()) return -1;
            if (mail_set_uid(mail, uid)) {
                const auto key = "Q" + std::to_string(uid);
                if (db.get_termfreq(key) != 1) return -1;
                const auto id = *db.postlist_begin(key);
                if (db.get_document(id).get_value(1) != Xapian::sortable_serialise(uid)) return -1;
                if (gmword_has(db, attempted, id)) {
                    ++counts->skipped;
                    counts->global_complete += gmword_has(db, global, id);
                    counts->subject_complete += gmword_has(db, subject, id);
                } else {
                    native_document doc;
                    int result;
                    T_BEGIN {
                        result = native_build_document(mail, normalizer, uid, doc);
                    } T_END;
                    if (result != 1 || !doc.word_terms || stopping()) return -1;
                    if (!pending) db.begin_transaction();
                    db.replace_document(id, doc.doc);
                    ++counts->processed;
                    auto marker = doc.doc.termlist_begin();
                    marker.skip_to(global);
                    counts->global_complete += marker != doc.doc.termlist_end() && *marker == global;
                    if (marker != doc.doc.termlist_end()) {
                        marker.skip_to(subject);
                        counts->subject_complete += marker != doc.doc.termlist_end() && *marker == subject;
                    }
                    terms += doc.terms.size() + doc.proof.postings + doc.word_terms;
                    if (++pending >= 256 || terms >= 1000000) {
                        db.commit_transaction();
                        pending = 0;
                        terms = 0;
                    }
                }
            }
            if (uid == last) break;
        }
        if (stopping()) return -1;
        if (pending) db.commit_transaction();
        db.close();
        return 0;
    } catch (const Xapian::Error &) { return -1; }
      catch (const std::exception &) { return -1; }
}
