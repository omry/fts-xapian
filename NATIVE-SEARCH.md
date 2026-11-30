# Experimental native-search branch

This branch starts from upstream fts-xapian 1.9.3, commit
`35b623f856c2734eff8ec27e456f0ad808bd35ae`. It is a development fork for validating
native Dovecot search semantics and resource costs. It is not an upstream release
or a production deployment recommendation. Upstream discussion and a pull request
are deferred until the operator is confident in the fork.

The initial implementation is the frozen local4 candidate. No further matching
changes were introduced while transferring it into this repository. The three
modified existing source files match the 1.9.3 release artifact before patching;
the applied patch SHA256 is
`7aa7424eafa85f0da6963a1c8d7d3a4ce75433a172a8fca92d0be2c75501387c`.
The verified release artifact SHA256 is
`b2ab1623d45d19f3086e8044957b1572d65659849ccc19bd6b276dac07f98df7`.
This branch has not been rebased onto upstream's newer master.

## Matching behavior

A word/token hit is not enough to prove an arbitrary substring or phrase.
The index supplies definite and possible matches against Dovecot's decoded,
normalized native text. Definite matches are accepted directly; only unresolved
candidates require native verification. NOT complements the opposite bounds.
Byte positions prove contiguous substrings; word/delimiter positions provide a
cheaper proof for words and phrases without discarding spaces or punctuation.
MIME-part gaps prevent false matches across native part boundaries. BODY proofs
also prove TEXT; a separate header stream covers TEXT in headers.

Proof work is bounded at 1 MiB decoded data per document, 200-byte word pieces,
and 256-byte query proofs. Missing, legacy or incomplete proof must not establish
absence. Coverage markers permit safe native fallback for old indexes. Result
collection uses Boolean weights and UID value streams rather than relevance
ranking and repeated document retrieval. Ingestion is synchronous with bounded
writer waits and commits; maxthreads remains relevant to legacy code only.

## Qualification and open limitations

The exact source was previously built as local candidate
`1.9.3-0+deb11u1+local4` against Dovecot
`1:2.3.13+dfsg1-2+deb11u5` and Xapian 1.4.18. Synthetic native-oracle qualification
passed 409 comparisons each in fresh, stock-legacy, previous-candidate-legacy
and missing-dictionary modes. Source-denied, APPEND/COPY/EXPUNGE, queued indexing,
and competing-writer checks passed. The imported fixture drivers are unchanged.
No fresh fork-specific binary build is claimed by this source transfer.

Additional synthetic scaling runs cover 100, 1,000 and 10,000 messages. In the
10,000-message, 4 KiB-body fixture, warm SELECT+UID SEARCH medians were about
37 ms for common words and 63 ms for substrings, versus 311/309 ms for correct
upstream results. These are fixture measurements, not actual-mail guarantees.

Known costs and gaps remain:

- The positional index can be much larger: 339 MiB as built for 41 MiB of
  synthetic messages. A separate 1,000-message index compacted from 50 to 20 MiB.
- Words beyond the proof budget and absent short strings can fall back to native
  reads: about 40 ms versus 1–3 ms upstream in the oversize-message fixture.
- Cross-word fragments in repetitive text can be slower than upstream; cold
  positional reads can also be expensive.
- Actual-mail performance and memory economics remain unqualified for local4.
  Synthetic performance and correctness do not prove general production safety.
- Explicit FUZZY search policy and current upstream Dovecot-version compatibility
  are not qualified. This branch intentionally targets native matching semantics;
  it does not claim to preserve every intentional fuzzy-search policy.

No automatic index deletion or reindex is provided. Reindexing is needed to add
proofs to existing entries. Upstream/earlier local modules cannot interpret the
new representation; rollback requires native search with FTS disabled, or a
matching retained module/index pair. Production packaging, activation and
rollback require separate qualification and approval.

See [synthetic fixture instructions](tests/native-search/README.md). This fork
contains implementation and synthetic fixtures only, with no mailbox samples,
private queries, deployment inputs or operational captures.
