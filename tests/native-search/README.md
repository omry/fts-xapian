# Synthetic native-search regression fixtures

These unchanged drivers were used to qualify the local4 source now on this
branch. They use generated messages and fixed example.invalid identities only.
`synthetic-only` is a test-only static password inside the isolated guest.
Never point them at a real mailbox or run them directly on a host.

Each invocation requires a NEW disposable Linux guest/container:

- Only loopback networking (`--network none`), no published ports, no host mail,
  configuration or credential mounts; private PID/user namespaces.
- Guest UID 0, 1 GiB memory and 128 PID limits; an empty `/fixture` path (absent
  before execution), `/qualification-image` directory and writable `/out`.
- Matching Dovecot 2.3 core/imapd/SDK, the candidate module installed in the guest,
  Python 3, Xapian development headers/library, C++ compiler and user/group tools.
  The previous qualification used Debian Dovecot 2.3.13 u5/Xapian 1.4.18.
- This repository mounted read-only at `/workflow`. No host installation.
- Guest package identities recorded in `/out/versions.tsv` (the main regression
  records them; they must identify the actual guest packages, not invented values).

Compile the helpers INSIDE the guest:

```sh
g++ -O2 -std=c++17 /workflow/tests/native-search/check-index.cpp -lxapian -o /out/check-index
g++ -O2 -std=c++17 /workflow/tests/native-search/hold-index-lock.cpp -lxapian -o /out/hold-index-lock
```

Run ONE driver per fresh guest, preserving its exit status and numeric result:

```sh
python3 /workflow/tests/native-search/regress-exact.py
python3 /workflow/tests/native-search/prove-without-mail.py
python3 /workflow/tests/native-search/incremental-native.py
python3 /workflow/tests/native-search/autoindex-native.py
```

These are alternatives for separate guests, not a sequence in one guest.
`regress-exact.py` compares UID sets with native Dovecot over Unicode,
phrases/whitespace, short terms, MIME/HTML/encodings, header boundaries and resource
limits. Results go to `/out/regression.json`. Its optional `--legacy-index`
requires an ABI-matching unmodified 1.9.3 module at `/out/stock-plugin.so`;
`--missing-dictionary` checks conservative fallback after dictionary removal.
The previous-candidate legacy case requires supplying that retained module in
place of the stock input; it is not included here.

`prove-without-mail.py` proves selected searches still work after synthetic source
files become unreadable, with native-only and fallback controls.
`incremental-native.py` checks HTML APPEND/COPY/EXPUNGE and bounded writer-lock
recovery. `autoindex-native.py` observes post-commit indexing before SEARCH.
`qualify.py` supplies common helpers; invoking it directly generates a larger
plaintext performance fixture (default 4,000 messages), so it is not the default
entry point for this small regression suite.

Copy results out before deleting the guest. Numeric fixture output and synthetic
logs may be inspected locally; no production data is needed. Do not mistake these
scripts for a portable image-builder or a qualified production installation path.
The guest prerequisites above must be supplied separately. No fork-specific
container build or rerun is claimed by importing these already tested drivers.
