# Experimental native-search branch

This branch targets native Dovecot substring-search correctness using Xapian.
It is a public development fork of upstream fts-xapian 1.9.3, commit
`35b623f856c2734eff8ec27e456f0ad808bd35ae`; it has not been rebased onto newer
upstream master. The December 11, 2026 update synchronizes the plugin source
used by the downstream `local5.2` build. It is not an upstream release or a
claim of support for every Dovecot version. No new protocol matching mode is
registered here. The December 12 opt-in [word projection](WORD-PROJECTION.md)
provides a versioned read-only bridge for an external experimental companion;
it does not advertise Gmail protocol support. Parsed-address matching remains
outside this backend.

## Changes since the original local4 snapshot

- Replace per-byte BODY positional postings with Xapian-compressed document data
  and word-piece presence terms, while preserving native verification for
  incomplete/legacy proofs. Header byte proofs remain; complete-header markers
  permit safe TEXT negative proofs under the defined conditions.
- Bound dictionary-assisted positive substring proofs: at most 8,192 visited
  terms, roughly 1 MiB of term bytes and 256 matching terms. Reaching a budget
  leaves unresolved candidates; it never proves a miss. Resolve complete stored
  BODY/TEXT candidates with set operations rather than a Query object per miss.
- Preserve malformed EOF-header and header/body-newline safety. TEXT and BODY
  remain decoded native substring predicates, not unordered word-token matching.
- Skip optional delimiter-presence terms containing NUL bytes. Glass escapes
  NUL bytes in keys, so a term below the raw piece limit could previously exceed
  the backend key limit and fail indexing. Stored proof text, grams and native
  fallback remain available; no index conversion is needed for this guard.
- Add parser/allocation/Xapian-stage diagnostics without deliberately printing
  message content or search keys.
- After successful mailbox DELETE, write a best-effort private GUID ticket in
  `xapian-indexes/.deleted/`. Failure to notify never fails DELETE. This plugin
  does **not** reclaim indexes: a separately supplied coordinator must prove
  GUID absence, open-reference safety and recovery policy before any removal.
  No deployment-specific coordinator or automatic purge is shipped here.

The original snapshot and hashes remain in branch history. The updated runtime
source hashes are in `tests/native-search/SOURCE-SHA256SUMS`.

## Correctness and compatibility

The backend produces definite/possible UID bounds using the native decoded and
normalized representation. NOT complements the opposite bounds. An unresolved
candidate is verified by native Dovecot; missing/incomplete proof is not absence.
MIME reset boundaries are retained in stored proof text. BODY proofs may establish
TEXT hits, but BODY-only coverage cannot establish every TEXT miss.

Proof capture remains bounded: 1 MiB decoded data budget/document, 200-byte
word pieces, 256-byte query proofs and bounded trigram generation. The existing
word pieces are implementation evidence for substring search, not Unicode word
boundary postings. Long tokens and budget overflow require conservative handling.
NUL-containing queries and unsupported/future payloads retain native verification.
No new codec, integer encoding or Xapian disk-format fork is introduced.

Old databases remain readable, with conservative native fallback. Fully enriching
old records with newly available proof requires reindexing those records; ordinary
indexing of later arrivals does not rewrite old documents. Compaction packs data
and does not add missing semantic proof. New compacted indexes remain writable.
Older local4 readers do not understand the new compressed representation. Native
search with FTS disabled is a recovery option; reader/index-pair rollback and
mixed-record compatibility must be qualified for the chosen versions. This source
sync does not authorize an unattended reindex, install or index deletion.

## Validation provenance and limitations

These changes were previously built and qualified downstream against Debian
Dovecot 2.3.13 (`1:2.3.13+dfsg1-2+deb11u5`). The deployed-equivalent local5.2
module SHA256 is
`d3e2e95826d82ce096bd57b7adabf734daab9ade551d30f428e3579aa52575e4`;
it ran with Xapian `1.4.33-0~local1`. Xapian version matters: separate upstream
Glass/compaction fixes were needed for the downstream lifecycle. This plugin
repository does not contain or install that patched Xapian package.

Prior qualifications include indexed/native UID parity, complete/incomplete
proofs, bounded expansion, malformed headers, Unicode/MIME, denied source reads,
compacted-index APPEND/COPY/EXPUNGE, background indexing, bounded writer-lock
failure/retry and deletion notification. Synthetic NUL-key tests demonstrated
both the old failure and the fixed writer with an unchanged compatible reader.
The compact representation substantially reduced prior positional storage in a
measured archive; broad fragment searches and indexing write amplification remain
costs. None of these measurements is a universal capacity guarantee.

The December 11 publication reconstructed the exact reviewed local5.2 recipe;
that source sync was not a fresh runtime qualification. The December 12 word
projection was built and exercised separately as described in WORD-PROJECTION.md.
That does not rerun every historical local5.2 qualification. Packaging, configuration,
account rollout, root maintenance helpers and protected operational evidence are
not copied into this repository. No private mail, query plans, credentials or
production configuration are included.

Newer Dovecot/FTS ABI support, explicit FUZZY policy, strict resource isolation,
arbitrary client-query costs and self-contained installation remain unqualified.
See [synthetic fixture instructions](tests/native-search/README.md). The upstream
PR/discussion remains deferred; syncing this fork does not submit changes upstream.
