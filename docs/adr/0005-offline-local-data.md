---
status: "accepted"
date: "2026-10-11"
---

# Keep operation offline and data on the machine

## Context and Problem Statement

`nesso grep`, `nesso index`, and `nesso search` read local logs and
JSON. Those files can contain secrets. The model weights are not in
git. Should the process open a connection on its own?

## Considered Options

* Offline-only
* Optional telemetry, opt-in
* Auto-download of models at runtime

## Decision Outcome

Chosen option: "Offline-only", for implicit network use. nesso does
not open a connection on its own. `scripts/fetch-model` is a script
the user runs; the binary does not. An explicit, user-initiated model
download is allowed if one is added later.

### Consequences

* Good, because a run reads local files and writes stdout, stderr,
  and, for `index`, the corpus file. `index` and an embedding `search`
  may also write a stamp-validated SHA-256 of `model.onnx` under the
  cache home; that file is the digest and the file stamp, not log text.
  `NESSO_TRACE=1` prints timings on stderr. That output is not transmitted.
* Good, because a machine that already has `model.onnx` and
  `vocab.txt` can run with no network. The `.deb` and the runtime
  image ship both files in `/usr/share/nesso`.
* Bad, because a source checkout has no model. Without the two files
  the command exits 2 and names `scripts/fetch-model`.
* Bad, because there is no crash reporter. A failure is exit status 2
  and a line on stderr.
* Bad, because no CI check enforced this when the record was written.
  [#136](https://github.com/lorenzocaprari/nesso/pull/136) (`705d574`)
  later added `packaging/scripts/check-network-free` to `packaging/scripts/build-release-binary`,
  which fails the release build on a denied `NEEDED` library, an unallowed
  networking libc import, or a statically linked curl or OpenSSL symbol or
  version string.

## Amendment 2026-12-05 (embedding cache)

The first consequence above reads: "a run reads local files and writes stdout, stderr, and, for `index`, the corpus file." That stays true for every run that does not ask for more. [ADR 0020](0020-local-corpus-and-embedding-cache.md) adds one opt-in exception: `grep --cache`, `index --cache`, or `NESSO_CACHE=1` may also write the embedding cache under the user's cache directory (`$XDG_CACHE_HOME/nesso`, else `~/.cache/nesso`). It holds message hashes and vectors derived from the logs, not the lines, stays on the machine, and is never transmitted. Lines read from stdin are not written to it. `nesso mcp` does not write it. The offline decision is unchanged.

## More Information

`src/` and the C++ tests do not call socket, HTTP, or curl APIs.
`conan.lock` resolves libcurl 8.21.0 and openssl 3.6.3 because date
3.0.1 requires libcurl when `use_system_tz_db` is false and
`header_only` is false (the defaults on Linux). nesso sets neither.
Both are absent from the shipped v0.1.0 `.deb`. Set
`use_system_tz_db=True` on date so they leave the lock. The v0.1.0
binary has no `curl_` or `SSL_CTX` strings. POSIX telemetry in ONNX
Runtime 1.18.1 is empty.

Date is annotated tag
[v0.1.0](https://github.com/lorenzocaprari/nesso/releases/tag/v0.1.0),
commit
[9c5773d](https://github.com/lorenzocaprari/nesso/commit/9c5773d86b5caab49b5dd6f09bca0cdf0775913b).
`scripts/fetch-model`, `packaging/Dockerfile.runtime`,
`.clusterfuzzlite/build.sh`, `SECURITY.md`,
`test/functional/features/errors.feature`.

Amended 2026-12-05: `index` and an embedding `search` write a stamp-validated
SHA-256 of `model.onnx` under `$XDG_STATE_HOME/nesso/model-sha256`, or
`$HOME/.local/state/nesso/model-sha256` when `XDG_STATE_HOME` is unset. That
directory is not the embedding cache. A lexical `search` with a BM25 hit does
not write it. The file is not log text. If it cannot be written, the model is
hashed on every load. See [docs/usage.md](../usage.md).
