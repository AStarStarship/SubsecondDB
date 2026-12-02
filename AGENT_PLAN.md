# AGENT_PLAN.md — SubsecondDb: pgvector + redis into CrabsTK/ASCIICrabs

**Owner:** the low-level (CrabsTK-updates) session, running in parallel with
astar-mary (CrabsTK Math API) and the iGeek-session (CrabsTK/ASCIICrabs core).

**Date:** 2026-10-20 (UTC).

**Scope guard (read first):**
- `../CrabsTK/` and `../ASCIICrabs/` are owned by other agents. This plan
  consumes their APIs; it does NOT edit their source. If a CrabsTK/ASCIICrabs
  change is needed, it is recorded here as a *request* for the owning session,
  not implemented here.
- `../CrabsTK/AGENT_PLAN.md` is the iGeek-session's handoff plan. It is not
  this file and is not overwritten by this work.
- The 3P targets are read-only references to port FROM, not to be modified:
  - `~/3P/pgvector` — pgvector v0.8.7, 14,123 LOC C, Postgres extension.
  - `~/3P/redis` — redis `unstable` branch (version.h says 255.255.255),
    ~216,695 LOC C in `src/` + `deps/` (jemalloc, lua, hiredis, tre, croaring,
    hdr_histogram, fpconv, linenoise, xxhash).

**The one-line goal:** make the SubsecondDb archive tier (Postgres) and its
Redis hot-cache speak the ASCII Crabs type system and run inside the Chinese
Room abstraction, so the 64-bit SubsecondId is the single key across hot KV,
GPU vector, and Postgres archive — with pgvector providing the vector index
and redis providing the hot cache, both rebuilt on contiguous no-std data.

---

## 0. Why this is a trainwreck (honest sizing)

Both targets are large, production, C codebases with deep platform entanglement:

| Target | LOC | Hard dependencies | What it actually is |
|---|---|---|---|
| pgvector 0.8.7 | 14,123 | PostgreSQL server headers (`postgres.h`, `fmgr.h`, `access/*.h`, `storage/*.h`), `palloc`/`pfree`, `elog`/`ereport`, GUC, `MemoryContext`, DSM, `LWLock`, `pg_pthread` | A Postgres **extension**: SQL types (`vector`, `halfvec`, `sparsevec`, `bit`), distance operators, and two index AMs (HNSW + IVFFlat) with build/insert/scan/vacuum callbacks |
| redis unstable | ~216,695 | POSIX (epoll/kqueue/select, fork, mmap, /dev/urandom, futex via threads), `jemalloc` or libc malloc, `lua`, `hiredis`, `tre`, `croaring`, `hdr_histogram`, `fpconv`, `linenoise`, `xxhash` | A standalone in-memory data-structure server: event loop (`ae`), dict, listpack, intset, zset, hash, stream, cluster, AOF/RDB persistence, replication, ACL, Lua scripting |

Neither is a library you `#include`. pgvector **is** a Postgres extension — it
cannot be built or run without a live Postgres server and its C ABI. redis is a
whole server, not a KV library — the useful piece for SubsecondDb is its
*data-structure and event-loop core*, not the server/protocol/cluster layers.

"Using ASCIICrabs and CrabsTK" therefore does NOT mean "rebuild redis." It
means: (a) extract the algorithmic core we need, (b) re-express it in the
ASCII Data Type system (contiguous, no stdlib, Chimera+), (c) bind it to the
Chinese Room / Door / Slot / CrabsTK IPC + Math boundaries. The plan below is
that extraction-and-rebind, ordered by the SubsecondDb phase roadmap.

---

## 1. Current verified state (evidence, not assumption)

- `SubsecondDb/Gpu/` — GPU scheduler core: **built + seam-tested (14 tests /
  68 checks)** per root README. CPU target builds without CUDA; GPU mode
  downgrades to CPU on a no-GPU box. This is the first fully-built tier.
- `SubsecondDb/Pg/` — **scaffold only.** `CMakeFiles.txt` is a 3-line stub
  (`add_executable(subsecond-db main.cpp)` referencing a `main.cpp` that does
  not exist), plus a VS project and a `_Seams/README.md`. No extension C
  source, no `--sql` install script, no SubsecondId type yet.
- `SubsecondDb/_impl.hxx`, `_seams.hxx` — include chains present at repo root.
- `../ASCIICrabs/Room.hpp`, `Door.hpp` — read this session. Room is the
  abstract state machine (Floor = ASCII List, Walls = heap, Doors = Slot
  pairs). Door/Slot is the abstract communication boundary. **These are
  abstract; the concrete Linux transport + DB client belong in CrabsTK** (per
  the iGeek handoff's abstract/concrete split, which this plan inherits).
- `../CrabsTK/IPC/Pipe.h/.hxx` — exists but the iGeek handoff documents it as
  a **prototype with known faults** (singleton Master/Slave return the same
  object, 8-byte header assumption, no wraparound, no process-shared memory
  ordering). SubsecondDb's Redis<->Postgres IPC must ride on a *repaired*
  Pipe, not the current one.
- `../CrabsTK/Who/` — salted passwords landed this session (PBK2$, verified
  24/24). The rest of `Who/` still has pre-existing compile blockers
  (`StringClone`/`Expr`/`cout` references) owned by the CrabsTK session.
- `../CrabsTK/Data/Record.h/.hpp/.hxx`, `Dataset.h/.hpp/.hxx`, `AsciiPlot.*` —
  the reusable contiguous record/codec/plot API. SubsecondDb's row/archive
  codec should build on `TRecord`/`TReader`/`TWriter`, not invent a new one.
- `../CrabsTK/Math/Blas.h` + `blas_test.cpp` — the Math API astar-mary is
  building. pgvector's distance kernels (L2/IP/cosine, half-precision) and
  HNSW/IVF inner products are the primary consumers. **Do not implement BLAS
  here** — depend on Math, and record any missing kernel as a Math request.

---

## 2. Architecture boundary (the invariant that keeps this from becoming a mess)

```
+--------------------------------------------------------------------------+
|  ASCIICrabs (ABSTRACT — owned by iGeek/CrabsTK session, DO NOT EDIT)      |
|  TRoom / TDoor / TSlot / TBIn / TBOut / TList / Crabs interpreter         |
|  Floor = contiguous ASCII List; Door = abstract comm boundary             |
+--------------------------------------------------------------------------+
                                   |  (abstract contracts only)
+--------------------------------------------------------------------------+
|  CrabsTK (CONCRETE — owned by CrabsTK + astar-mary sessions, DO NOT EDIT) |
|  IPC/Pipe (Linux shared-mem transport)    Data/Record+Dataset (codec)     |
|  Math/Blas (distance + linear algebra)     Who (auth)  Clock/Env/File     |
+--------------------------------------------------------------------------+
                                   |  (bind to, do not fork)
+--------------------------------------------------------------------------+
|  SubsecondDb (THIS REPO — the archive + hot-cache backend)                |
|  Pg/   Postgres extension: SubsecondId type, compaction fn, collision     |
|        ledger table, pgvector-backed vector index (archive tier)          |
|  Hot/  (new) redis-core-derived in-memory KV + hot vector cache,          |
|        SubsecondId-keyed, bridged to Postgres via CrabsTK IPC             |
|  Gpu/  (existing) GPU scheduler for the vector tier                       |
+--------------------------------------------------------------------------+
```

Rules:
1. No PostgreSQL server internals or redis server code in CrabsTK/ASCIICrabs.
   Postgres C ABI belongs in `SubsecondDb/Pg/`; redis-derived data structures
   belong in `SubsecondDb/Hot/`.
2. No C++ stdlib in the new contiguous code (hard repo rule). Use ASCII Data
   Types (`CHA/ISC/IUC/IUD/IUB/BOL/FPD`), `namespace _`, Chimera+ naming.
3. The 64-bit SubsecondId is the only key crossing tiers. pgvector rows and
   redis cache entries are both addressed by it.
4. Concurrency boundaries are explicit: a Room round-robins its Doors and
   reads from Slot rings. The Postgres backend and the redis hot-cache each
   own their mutation; cross-tier handoff is a bounded message over Pipe,
   never a shared pointer.

---

## 3. Work backlog

Priorities P0→P3 follow the SubsecondDb phase roadmap (Phase 1 = Postgres +
SubsecondId, Phase 2 = auth + IPC + hot KV, Phase 3 = CUDA vector). pgvector
work is Phase 3-adjacent (it *is* the vector index); redis-core work is the
Phase 2 hot KV.

### P0 — Foundations: make `Pg/` a real, buildable extension skeleton

The archive tier must exist before vector or cache can attach to it.

- [ ] **P0.1** Replace the 3-line `Pg/CMakeFiles.txt` stub with a real CMake
  that builds a Postgres extension module (`vector`-style `MODULE_big` or a
  plain loadable `.so`) against the **local** Postgres server headers. Record
  the exact `pg_config --includedir` / `pg_config --version` used. Do NOT
  assume a Postgres version — probe it.
- [ ] **P0.2** Write the `subseconddb--1.0.sql` install script: declare the
  `subsecondid` type (64-bit, the SubsecondId), its I/O functions, and the
  `collision_ledger` table (8-bit `(before, after)` counts). This is the
  SubsecondDb-specific SQL, separate from pgvector's `vector.sql`.
- [ ] **P0.3** Implement `subsecondid` C type: `subsecondid_in/out/send/recv`,
  the 27-bit seconds + 8-bit ticker + 28-bit source decomposition, and the
  "the id's seconds field IS the time" range-scan operator. Contiguous, no
  stdlib, Chimera+ (`TSubsecondId` POD).
- [ ] **P0.4** Implement the hot-to-archive compaction function: takes a
  SubsecondId time-window, moves rows hot→archive on the 3-month cadence
  inside the 4.25-year Hot UUID epoch. Pure SQL + a C helper that reads the
  id's seconds field — no query, the id IS the index.
- [ ] **P0.5** Seam-test harness in `Pg/_Seams/`: a focused native test that
  round-trips a SubsecondId through in/out/send/recv, verifies the
  bit-decomposition, and exercises the collision ledger O(1) scan. Must build
  and run **without a live Postgres** for the pure-logic parts; the SQL parts
  get a `pg_regress`-style test that runs when a server is available.
- [ ] **P0.6** Record the build + test commands and real exit codes in the
  checkpoint block (section 4). No "compiles" without a run.

P0 gate: `Pg/` builds a loadable module, `subseconddb--1.0.sql` installs into a
scratch Postgres, and the seam tests pass. Nothing in P1+ starts until this is
green on THIS host.

### P1 — pgvector extraction: vector type + distance kernels (no index yet)

pgvector is the vector index brain. We do NOT rebuild its Postgres extension;
we extract the *algorithmic* pieces into contiguous CrabsTK-idiomatic code and
rebind them. The Postgres-extension shell stays in `~/3P/pgvector` as the
reference; our copy is the data + math.

- [ ] **P1.1** Port the three vector POD types to `SubsecondDb/Pg/vector/`
  (or a new `SubsecondDb/Vector/` if they serve both tiers): `TVector`
  (FP32, dim≤2000), `THalfVector` (FP16), `TSparseVector` (int32 idx + FP32
  val), plus the bit-packed `TBitVector`. Each is a contiguous header + data,
  ASCII Data Type, `namespace _`, Chimera+ (`TVector` POD / `AVector` autoject
  where heap growth is needed). Reference: `~/3P/pgvector/src/vector.{c,h}`,
  `halfvec.{c,h}`, `sparsevec.{c,h}`, `bitvec.{c,h}`, `halfutils.{c,h}`,
  `bitutils.{c,h}`.
- [ ] **P1.2** Port the distance kernels: L2 (`l2_squared_distance`),
  inner-product (`l2_norm`/`inner_product`), cosine. These are the hot inner
  loops. **Do not implement BLAS here** — these call into
  `../CrabsTK/Math/Blas.h` (astar-mary's API) for the vectorized dot/norm
  paths, with a scalar fallback. Record any missing Math kernel (e.g. FP16
  dot, batched L2) as a **Math request** in section 5, not as a local BLAS.
  Reference: the distance functions in `vector.c` / `halfvec.c` /
  `sparsevec.c`.
- [ ] **P1.3** Port the FP16 half-precision conversion
  (`halfutils.c` `half_to_float`/`float_to_half`) — needed for the halfvec
  tier and for GPU handoff. This is self-contained math, no BLAS dependency.
- [ ] **P1.4** Seam-test the kernels against the reference pgvector values:
  generate fixed vectors, compute L2/IP/cosine with our port AND with the
  reference (compiled from `~/3P/pgvector/src` in a throwaway harness), assert
  bit- or tolerance-exact agreement. This is the correctness gate before any
  index work. Record the tolerances and the vector set.
- [ ] **P1.5** Bind the vector types to the SubsecondId: a vector row is
  `(subsecondid, dim, [data])`. The id is the primary key; the vector is the
  payload. This is the join that lets the archive tier do semantic search.

P1 gate: `TVector`/`THalfVector`/`TSparseVector` + distance kernels build
contiguous, pass the reference cross-check (P1.4), and a `(subsecondid,
vector)` row round-trips through the P0 seam harness.

### P2 — pgvector index algorithms: HNSW + IVFFlat, decoupled from Postgres

This is the largest chunk. pgvector's HNSW (`hnsw*.c`, ~12,000 LOC) and
IVFFlat (`ivf*.c`, ~9,000 LOC) are written against Postgres internals
(`palloc`, `MemoryContext`, `LWLock`, DSM, index AM callbacks, TID/ctid). We
extract the *graph/kmeans algorithms* and replace the Postgres substrate with
contiguous CrabsTK memory + the Gpu/ scheduler for placement.

- [ ] **P2.1** Inventory every Postgres-internal call in `hnsw*.c` + `ivf*.c`
  (palloc/pfree, MemoryContext, elog, LWLock, DSM, `IndexBuildRangeScanCallback`,
  TID/ItemPointer, `pg_pthread`, GUC). Produce a mapping table: each call →
  its contiguous/CrabsTK equivalent (RAMFactory, seam_log, GpuScheduler,
  explicit ring, TRecord). This table is the contract for the port.
- [ ] **P2.2** Extract the HNSW core: layered graph construction
  (`hnswbuild.c`), insert (`hnswinsert.c`), search/scan (`hnswscan.c`),
  neighbor selection + heuristics (`hnswutils.c`), vacuum
  (`hnswvacuum.c`). Replace Postgres memory with a caller-owned contiguous
  arena; replace TID with SubsecondId; replace DSM with GpuScheduler placement
  (CPU RAM-resident for the no-GPU path, VRAM for the GPU path per the Gpu/
  scheduler's `CapVectorSearch`).
- [ ] **P2.3** Extract the IVFFlat core: kmeans training (`ivfkmeans.c`),
  build (`ivfbuild.c`), insert (`ivfinsert.c`), probe scan (`ivfscan.c`),
  utilities (`ivfutils.c`), vacuum (`ivfvacuum.c`). Same substrate swap.
- [ ] **P2.4** Keep the two index AMs *behind a common query interface*
  (`TVectorIndexSearch(index, query_vec, k, &results)`) so SubsecondDb can
  pick HNSW vs IVFFlat by workload, and so the Gpu/ scheduler can place the
  index. Do not let the Postgres index-AM callback shape leak into the API.
- [ ] **P2.5** Seam-test: build an index over a fixed vector set, query for
  top-k, and cross-check the result set + distances against the reference
  pgvector index (built in a scratch Postgres from `~/3P/pgvector`). This
  proves the extraction preserved the algorithm. Record k, the set size, and
  the recall/distance agreement.
- [ ] **P2.6** GPU path: wire the index's distance batch to the Gpu/ scheduler
  (the existing `VectorDb.h`/`VectorIndex.h` + `CudaRunner.cu`), CPU mode as
  the no-GPU fallback. This is Phase 3 proper — it consumes the P2.2/P2.3
  extraction and the Gpu/ scheduler that is already built.

P2 gate: HNSW + IVFFlat extract cleanly, the cross-check against reference
pgvector passes (P2.5), and the CPU-path index serves top-k queries over
SubsecondId-keyed vectors. GPU path is a later sub-gate.

### P3 — redis-core extraction: the hot KV cache (not the server)

SubsecondDb's hot tier is an in-memory, SubsecondId-keyed KV with a vector
cache. redis is the reference for the *data structures and event loop*; we
extract those, not the server/protocol/cluster/AOF/Lua layers.

- [ ] **P3.1** Inventory the redis pieces SubsecondDb actually needs:
  `dict.c` (hash table), `intset.c` (sorted int set), `listpack.c` (compact
  list encoding), `ae.c` (event loop), `anet.c` (socket helper), `ziplist`-class
  encodings, `evict.c` (LRU/LFU eviction policy), `expire.c` (key TTL). Map
  each to a contiguous CrabsTK equivalent and note which are *not* needed
  (cluster, replication, AOF, RDB, Lua, ACL, pubsub, streams). This is the
  scope fence — it keeps "port redis" from becoming "rebuild redis."
- [ ] **P3.2** Port the hot-KV data structure: a contiguous hash map keyed by
  64-bit SubsecondId, value = a bounded row (or a pointer into the vector
  cache). Build on `../CrabsTK/Data/Record.h` (`TRecord`) for the value
  codec. Add LRU/LFU eviction (from `evict.c`'s policy, not its server
  integration) and TTL (from `expire.c`'s expiry semantics, driven by the
  CrabsTK monotonic clock, not redis's).
- [ ] **P3.3** Port the vector-cache layer: the hot copy of the vector index
  working set, SubsecondId-keyed, sized to fit RAM (the `CapLargeMem` path in
  the Gpu/ scheduler). This is what makes "hot" sub-ms: the id → vector is one
  contiguous lookup, no query.
- [ ] **P3.4** Bridge hot→archive over CrabsTK IPC: the hot KV writes
  SubsecondId-keyed rows to the Postgres archive via a bounded Pipe message
  (the repaired Pipe, P-dep in section 5). The 3-month compaction cadence
  (P0.4) pulls them cold. This is the hot-to-archive data flow made concrete.
- [ ] **P3.5** Auth: the hot KV is the SubsecondId-keyed micro-auth service
  (Phase 2). Consume `../CrabsTK/Who/` (salted passwords, this session) for
  username+password verification. **Do not invent crypto** and do not bolt on
  SubsecondDb auth into Who — coordinate with the Who owner. The auth check is
  at the Door boundary before a row is served.
- [ ] **P3.6** Seam-test: fill the hot KV, evict under pressure, expire by
  TTL, read back by SubsecondId, and verify a hot→archive round-trip over
  Pipe lands the row in Postgres. Cross-check the eviction/expiry policy
  against the redis reference semantics.

P3 gate: the hot KV serves a SubsecondId→row in one contiguous lookup, evicts
and expires per policy, and a hot→archive round-trip over Pipe is verified.
Auth is at the Door, backed by Who.

### P4 — Integration, demo, and the honest gaps

- [ ] **P4.1** End-to-end demo: insert a SubsecondId-keyed vector into the
  archive (Pg), promote it hot (Hot), semantic-search it (Vector index from
  P2), and verify the same id is served from hot faster than from archive.
  One copyable command, headless, no UI.
- [ ] **P4.2** Document the abstract/concrete boundary as built: what runs in
  the Room, what runs in CrabsTK adapters, what runs in SubsecondDb. This is
  the handoff note for the next session.
- [ ] **P4.3** Record every unsupported platform, every skipped redis layer,
  and every pgvector Postgres-internal that could not be decoupled cleanly.
  No silent stubs.

---

## 4. Checkpoint contract (fill at each step, before compaction)

```
Current item:
Files changed:
Failing reproduction (command / exit / observed failure):   [if a bug]
Build command (exact, with pg_config / include paths):
Passing focused checks (commands / counts / exits):
Cross-check vs reference (pgvector/redis) if applicable:
Remaining failures / assumptions / unsupported platforms:
Evidence path:
Next small item:
```

- Work one item at a time. Do not mark a box complete for a plan, a stub, or
  "it compiles." Quote exact commands and real exit codes.
- Distinguish ad-hoc checks, native seam tests, `pg_regress`/SQL tests, and
  full-suite runs.
- Use fresh scratch resources; clean up only what the test owns. Never run
  global cleanup or touch another agent's working tree.
- Linux cannot verify the Visual Studio project: keep the `.vcxproj` honest
  (regenerate steps documented), don't hand-author a fake one.

---

## 5. Cross-session requests (NOT to be implemented here)

These are dependencies on other agents' code. They are *requests*, tracked
here, raised to the owning session. Do not edit those repos to satisfy them.

| # | Request | Owner | Blocks |
|---|---|---|---|
| R1 | **Repaired `CrabsTK/IPC/Pipe`** — the iGeek handoff documents the current Pipe as a prototype (singleton Master/Slave, 8-byte header, no wrap, no process-shared ordering). The hot→archive bridge (P3.4) needs a real two-endpoint, process-shared, wraparound-safe Pipe. | CrabsTK session (iGeek handoff P0) | P3.4, P4.1 |
| R2 | **Math distance kernels** — FP16 dot, batched L2/norm, cosine for the vector tiers. pgvector's hot loops call these. | astar-mary (CrabsTK Math API) | P1.2, P2.2/P2.3 |
| R3 | **Who module compile health** — `CrabsTK/Who/` has pre-existing blockers (`StringClone`/`Expr`/`cout`) outside the salted-password work. P3.5 consumes Who auth; it needs Who to compile. | CrabsTK session | P3.5 |
| R4 | **ASCIICrabs Room/Door/Slot concrete binding** — the abstract Door/Slot needs a concrete CrabsTK transport adapter to move bounded messages (the iGeek handoff P1). SubsecondDb's cross-tier IPC rides on it. | CrabsTK session | P3.4, P4.1 |
| R5 | **Postgres server availability** — P0/P2 SQL + `pg_regress` parts need a local Postgres. Confirm which version is installed (or approve installing one) before P0.1. | user / ops | P0.1, P0.5, P2.5 |

---

## 6. Immediate next action (the first small slice)

**P0.1**: probe `pg_config` on THIS host to confirm a Postgres server + headers
exist and record the version. If absent, raise R5 to the user before writing
any CMake. Then replace the `Pg/CMakeFiles.txt` stub with a real extension
build and prove it compiles a trivial loadable module. This is the smallest
step that de-risks the entire archive tier and requires no other agent's code.

Nothing in P1–P4 starts until P0 is green on this host.

---

## Appendix A — pgvector source map (port FROM, read-only)

| File | LOC | Port to | Priority |
|---|---|---|---|
| `vector.c/.h` | 1349/37 | `TVector` + L2/IP/cosine | P1.1/P1.2 |
| `halfvec.c/.h` | 1225/77 | `THalfVector` + FP16 kernels | P1.1/P1.2 |
| `halfutils.c/.h` | 300/263 | FP16 conversion (self-contained) | P1.3 |
| `sparsevec.c/.h` | 1290/51 | `TSparseVector` | P1.1 |
| `bitvec.c/.h`, `bitutils.c/.h` | 70+224 | `TBitVector` + bit ops | P1.1 |
| `hnsw.c/.h` | 402/558 | HNSW index AM shell | P2.2 |
| `hnswbuild.c` | 1176 | HNSW graph construction | P2.2 |
| `hnswinsert.c` | 801 | HNSW insert | P2.2 |
| `hnswscan.c` | 350 | HNSW top-k search | P2.2 |
| `hnswutils.c` | 1458 | neighbor heuristics | P2.2 |
| `hnswvacuum.c` | 818 | HNSW vacuum | P2.2 |
| `ivfflat.c/.h` | 319/383 | IVFFlat index AM shell | P2.3 |
| `ivfbuild.c` | 1098 | IVFFlat build | P2.3 |
| `ivfkmeans.c` | 570 | kmeans training | P2.3 |
| `ivfinsert.c` | 222 | IVFFlat insert | P2.3 |
| `ivfscan.c` | 434 | IVFFlat probe scan | P2.3 |
| `ivfutils.c` | 460 | IVFFlat utilities | P2.3 |
| `ivfvacuum.c` | 164 | IVFFlat vacuum | P2.3 |

## Appendix B — redis source map (extract core, read-only; the rest is NOT ported)

**Extract (the hot-KV core):**
- `src/dict.c` → contiguous hash map (P3.2)
- `src/intset.c` → sorted int set (P3.2, if needed)
- `src/listpack.c` → compact value encoding (P3.2)
- `src/ae.c`, `src/anet.c` → event loop + socket (P3.4, or reuse CrabsTK IPC)
- `src/evict.c` → LRU/LFU policy (P3.2)
- `src/expire.c` → TTL semantics (P3.2)

**NOT ported (server scope, out of fence):** `cluster*.c`, `aof.c`, `rdb.c`
(persistence is Postgres's job), `replication*.c`, `eval.c`/`function_lua.c`
(Lua), `acl.c`, `pubsub.c`, `stream.c`, `geo.c`, `hyperloglog.c`,
`bitops.c`/`bitroar.c`, `debug.c`, `defrag.c`, `bio.c`, `config.c`, `server.c`
(the main loop). `deps/` (jemalloc/lua/hiredis/tre/croaring/hdr_histogram/
fpconv/linenoise/xxhash) are redis-server dependencies, not hot-KV
dependencies — none are ported.
