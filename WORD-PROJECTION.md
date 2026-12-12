# Experimental opt-in word projection

December 12, 2026. This development branch adds optional Unicode whole-word
presence terms alongside the existing native substring projection. It does not
register an IMAP search key or advertise Gmail capabilities. An experimental
companion supplies its own protocol parser and matching contract; that companion
and deployment packaging are not shipped here.

## Contract

Set `fts_xapian_gmword = v1` in the Dovecot 2.3 plugin settings to opt a user into
writing and reading these terms. It is off by default. Existing documents remain
uncovered until replaced by normal updates or the bounded backfill API. Ordinary arrival
indexing does not backfill historical documents. Compaction adds no word terms.

Scopes are decoded global MIME text and independently decoded top-level Subject
values. ICU root word boundaries and Dovecot decomposed-titlecase normalization
match the qualified companion verifier. Global text includes decoded MIME header
names/values, textual HTML source and part separators; it does not render HTML or
OCR images. It intentionally preserves that verifier's header-name behavior.
Values of repeated Subject headers are never concatenated into a new word.

Profile N3 follows Dovecot 2.3 TEXT part selection. It retains MIME headers
and text attachments, including HTML, and skips non-text binary payloads before
decoding. N2 coverage and attempted markers are ignored. Recompute on demand or
backfill affected rows. Older companions must not interpret N3 proofs.

The schema profile includes ICU and Unicode versions. Coverage and attempted
markers also include mailbox UIDVALIDITY. GUID-derived paths isolate folders.
Words over 200 UTF-8 bytes are omitted; such queries must use source verification.
Scopes exceeding 4 MiB decoded text or 131,072 distinct terms are not covered.
Attempted is distinct from complete: incomplete data cannot prove a negative.
A new profile or UIDVALIDITY requires backfill. Dependency vendor patches still
need pinned-stack requalification; a version string is not a complete ABI proof.

## Optional C interface

`src/fts-gmword-api.h` exposes begin/more/close functions. Callers provide exactly
one already-normalized eligible word and the matching schema profile. Scope 0 is
global, 1 Subject, and 2 attempted markers for bounded maintenance. The caller
must preserve its own initial UID set and final current mailbox membership.

Begin opens an existing database read-only without backend setup. Missing API,
setting, database or matching profile means fallback. Other open/read errors fail
the command. More owns a Xapian read snapshot and traverses posting/value streams,
yielding at 256-row checkpoints when its time slice expires. It publishes covered
and matching UID ranges only after completion. Close is mandatory after opening,
including cancellation and failure. It never scans the stored dictionary.

Only covered rows can prove either hits or misses. Unknown rows need source
verification without trusting potentially stale FTS candidates; callers must not
infer coverage from a high-water UID. Negation requires the same conservative
handling. This interface alone is not a complete IMAP query implementation.

## Existing-row backfill

The separate optional `fts_xapian_gmword_backfill_v1` entry point requires an
open mailbox, a mail object from that mailbox, matching profile and opt-in,
and an inclusive range of at most 1,000 UIDs. It never uses the ordinary
database initialization path. Required Glass files and sidecars are checked
before and after taking the writer lock. Missing or ambiguous native records
for live UIDs fail the batch. Only existing document IDs are replaced.

Serialize with maintenance and compaction. Pass a cancellation callback.
Transactions commit at 256 records or one million terms. On failure or
interruption, earlier commits may persist. Retry the same range in the same
mailbox generation. A successful call reports processed and skipped counts
and separate global and Subject coverage totals. Ordinary indexing must catch
up missing rows first. The API cannot coordinate external writers by itself.

## Compatibility and qualification

Xapian boolean postings use the existing library and Glass format. Native terms,
UID values and stored proof data are preserved; no custom codec is introduced.
The legacy internal version-file identifier stays 1.9.3 to avoid automatic index
reset. Qualified old local5.2 readers ignore the extra terms. An old writer can
replace a row without word coverage; the new reader must fall back for that row.
Rollback to other historical formats/readers requires separate qualification.

Isolated amd64 qualification targets Dovecot 2.3.13 Debian u5, Xapian 1.4.33 with
the downstream lifecycle fixes, and ICU 67.1. Checks cover default-disabled and
API-absent compatibility, mixed/backfilled data, Unicode/MIME, stale generation,
old writer arrivals, missing-source failure, copy/move, expunge and folder identity.
Cursor lifetime tests use fixture-only scheduling gates, absent from release
modules. Synthetic performance and storage observations are not production
capacity guarantees. Packaging, coordinated online migration, other versions and
concurrent production load are not qualified by this source publication.
