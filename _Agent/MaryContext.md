# MaryContext — SubsecondDb Web + Build session (2026-10-29)

Profile: astar-mary. Workspace root: /home/astar/AStarStarship/SubsecondDb.
This dump is for context recovery after compaction. Everything below is the
state of the work as of the write — verify against disk before acting.

## Task (current, from the user)
"I think you can make a fully featured dashboard for us for SubsecondDb, and
you can build SubsecondDb while you're at it."

Scoped by the user (clarify answers):
- DASHBOARD -> drive the existing **Web/VectorDb (in-memory)** index. NOT the
  Postgres Pg extension. Fastest path, no Pg dependency.
- BUILD -> "Compile subseconddb.c into a loadable .so (verifiable build, no
  live queries) + fix the build system." No Postgres server stood up.

## What is DONE and verified (ad-hoc, 51/0 consolidated run)

### 1. Full control-panel dashboard (Web/VectorDb) — COMPLETE, LIVE
Files changed (all in the Web layer; no core VectorDb.h mutation):
- Web/SubsecondDbWeb.cpp
- Web/SubsecondDbWeb.hxx
- CrabsTK/Web/Crow.hxx  (transport: added 303/400/503/507 status labels,
  Location header + SetRedirect(), SO_RCVTIMEO + EINTR-retry robust serve loop)

Endpoints (all live-verified):
  GET  /              full HTML control panel (5466B, well-formed, <8192 body cap)
  GET  /health        "SubsecondDb OK"
  GET  /api/status    {name, created, created_seq, mode, count, capacity, dim, empty}
  POST /api/vector    add — accepts BOTH JSON {"id":n,"x":[..]} and urlencoded id=n&x=f,f,f,f
  GET  /api/vectors   list stored vectors {"vectors":[{id,x}],"shown":N,"total":M} (cap 32)
  POST /api/db/create urlencoded name=.. -> 303 redirect to / (resets vectors, sets name, bumps created_seq)
  POST /api/db/rename urlencoded name=.. -> 303 redirect to /
  POST /api/db/clear  -> 303 redirect to / (wipes vectors, KEEPS name + created_seq)
  POST /api/search    JSON {"q":[..],"k":n} -> {hits:[{id,score,slot}]}
  *    /api/*         honest 503; unknown -> 404

Dashboard design (key constraint): the v1 TJsx renderer supports dynamic
bindings ONLY as attribute values (SetDynProp), not inline text, and emits a
closing tag for every element (no void-element table). So:
  - Dynamic STATUS (name/mode/count/dim/capacity) -> JSX-rendered into the
    panel's attributes; a CSS `.panel::before{content:attr(name) ...}` renders
    them as a visible status card.
  - Static forms (create/rename/clear/add/search) -> server-side, 303 redirect.
  - Dynamic LISTS (vectors, search results) -> a small inline <script> in the
    page shell fetches /api/vectors and POSTs /api/search, building DOM with
    textContent + createElement (no innerHTML, so no </script> escape risk).
  - Page shell (DOCTYPE, <head> with dark CSS, the <script>) is static and is
    emitted verbatim in HandleIndex around the JSX-rendered <div class="panel">.
  - Context uses 5 JSX vars (mode, name, dim, capacity, count) — under the
    8-var ceiling (16 hits the unfixed P0 in NewContext that empties dyn props).

Key code locations (Web/SubsecondDbWeb.cpp):
  BuildDashboard()  ~line 40   the JSX control panel tree
  HandleIndex()     ~line 300  assembles full HTML page (shell + panel + script)
  HandleAddVector() ~line 360  dual JSON/urlencoded parse
  HandleRename/HandleCreate/HandleClear  ~line 274-330 (303 redirects)
  HandleListVectors ~line 382   /api/vectors
  HandleSearch()    ~line 333   /api/search
Web/SubsecondDbWeb.hxx:
  WebDbMeta struct (~line 65)   name[64], created_seq, created, SetName, Create, Rename, Clear
  TWebJson (~line 130)          ParseId, ParseFloats, ParseK, ParseString, ParseUrlEncoded,
                                ParseUrlEncodedU64, ParseFloatsCsv, is_hex, hexval
  BuildStatusJson (~line 300)   now takes (db, meta), emits name/created/created_seq
  BuildVectorsJson (~line 428)  new — vectors list JSON
  FmtU64, FmtF64                 bounded number formatters

### 2. Postgres build system — FIXED and verified; .so BLOCKED on draft source
- Pg/Makefile  (NEW)  pgxs-based: MODULE_big/EXTNAME=subseconddb, EXTVERSION=1.0,
  OBJS=subseconddb.o, DATA=<the two SQL files>, CONTROL=subseconddb.control,
  includes $(PG_CONFIG --pgxs). `make` works: pgxs invokes gcc with correct
  PG17 flags (-I/usr/include/postgresql/17/server, -fPIC, -fvisibility=hidden).
- Pg/BUILD_REPORT.md  (NEW)  full blocker analysis + options A/B/C.
- Pg/CMakeFiles.txt  (UNCHANGED)  the broken 177-byte stub — left in place
  (deletion is the user's call). It's inert (CMake never reads it).
- Pg/subseconddb.c  (UNCHANGED)  a DRAFT that does not compile. Blockers
  (all verified against PG 17 headers):
    1. line 20: #include "...h"  (placeholder, FATAL — stops the compile)
    2. PG_MODULE_MAGIC; twice (line 32 AND line 293) — redefinition
    3. `subsecondid` type used 24x, never typedef'd/#define'd. NOTE: the SQL
       (subseconddb--1.0.sql line 9) defines it as a COMPOSITE type, so the C
       base-type assumption (PG_GETARG_SUBSECONDID) doesn't match the SQL either.
    4. `uint32_u32` union used 6x (.uc/.ui members), never typedef'd.
    5. 10 non-existent PG symbols: PG_RETURN_SUBSECONDID, PG_GETARG_SUBSECONDID,
       PG_RETURN_JSONB_P, PG_GETARG_JSONB_P, jsonb_build_object_array, JBV_VALUE,
       JBV_END, jsonb_free_iterate, jsonb_start_iterate, jsonb_iterate
       (real PG17 JSONB uses JsonbValue/JsonbIterator/pushJsonbIterator/jsonb_iterate/jsonb_build_object)
    6. line 117: PG_RETURN_BYTEA_P(cstring_to_text_with_len(..)) — text* vs bytea* mismatch.
  ALSO a correctness bug (not compile): the SubsecondId bit macros (lines 40-46)
  are internally inconsistent (27 vs 28 source bits, ticker mask is 2 bits not 8,
  decomposition doesn't sum to 64).
  The SQL extension is PURE SQL (no LANGUAGE C functions) and does NOT depend on
  the .so to load — so it's usable via SQL even while the C draft is unfinished.

## PENDING DECISION (user, not answered yet)
The .so is blocked on the draft C source. I offered three options and am waiting:
  A. I bring subseconddb.c to compilable (define subsecondid + uint32_u32,
     replace all bogus JSONB macros with real PG17 API, fix include, remove dup
     PG_MODULE_MAGIC, fix bytea/text, re-derive bit decomposition). Largest lift;
     touches the core DB implementation.
  B. Minimal compilable .so (PG_MODULE_MAGIC once + 10 PG_FUNCTION_INFO_V1 stubs)
     to prove the build end-to-end; defer the real logic.
  C. Leave the C as-is (known draft); build system fixed; SQL works standalone.
DO NOT pick one unilaterally — this rewrites the user's core database code.

## Running server
- Binary: /home/astar/.hermes/cache/scratch/subseconddb-web (rebuilt after last edit)
- Last live pid seen: 523750 (verify with ps before assuming — I restart often)
- LAN: http://192.168.50.231:3007  (loopback http://127.0.0.1:3007)
- Port 3007, INADDR_ANY bind (LAN-visible)
- State: name=subseconddb, count=0 (reset clean for the browser after each verify)

## How to rebuild + run the Web demo (the proven command)
  cd /home/astar/AStarStarship/SubsecondDb/Web
  INC="-I. -I../Gpu -I../../ASCIICrabs -I../../ASCIICrabs/_Seams -I../../CrabsTK/JSX -I../../CrabsTK/Web -I../../CrabsTK"
  DEF="-DSEAM=57 -DCRABSTK_JSX_CORE=56 -DCRABSTK_WEB_CORE=57"
  g++ -std=gnu++23 -Wall -x c++ SubsecondDbWeb.cpp $INC $DEF -O1 -o /home/astar/.hermes/cache/scratch/subseconddb-web
  (background) /home/astar/.hermes/cache/scratch/subseconddb-web
Build is clean (exit 0); only a pre-existing unused warning HandleApiUnimplemented remains (not mine).

## Build system (Pg) command
  cd /home/astar/AStarStarship/SubsecondDb/Pg
  cp ../control subseconddb.control
  make    # works up to the first draft-source error (the documented blocker)
Clean up after: rm -f subseconddb.control subseconddb.o

## Verified facts (ground truth, re-checked against disk)
- VectorIndex API (Gpu/VectorIndex.h): AddVector(id,row), SearchTopK(q,k,hits),
  Count/Empty/DimOf, Ids()/Data() (for listing), metric L2Squared|InnerProduct.
  APPEND-ONLY by design (no per-row delete — do NOT fake one).
- VectorDb (Gpu/VectorDb.h): Init(metric,mode), AddVector, SearchTopK,
  Count/Empty/Mode, LoadCorpus/SaveCorpus (CrabsTK, off by default). No name field
  (hence WebDbMeta carries the name in the Web layer).
- Postgres 17 dev headers ARE present (/usr/include/postgresql/17/server, pg_config
  works); NO running postgres server (so no live queries — matches the scoped task).
- ASCIICrabs gaps doc (the "C++ Wikipedia Tokenizer" findings): all 6 gaps are
  either already fixed or future features — NO junk to clear. (Resolved earlier;
  the user deleted that file.)

## Lessons / pitfalls (this session)
- v1 TJsx renderer: dynamic values ONLY as attributes; no HTML escaping (a < in
  text is fine except it's literal; avoid `>` in text — the parser rejects it);
  closing tag emitted for every element (input -> <input></input>, browsers ok);
  16+ context vars hits the P0 (use <=8).
- THttpResponse body is bounded to 8192 bytes — the full dashboard page is
  5466B so it fits; if it grows past 8192 it will TRUNCATE (bump THttpResponse
  body[] if needed).
- Crow.hxx serve loop: a single-threaded blocking server wedges on a client that
  connects and sends nothing. Fixed with SO_RCVTIMEO(10s) + break-on-timeout
  (NOT continue — that spun on the unclosed fd and wedged on the 2nd stall) +
  accept retry on EINTR. Still a known limitation: can't serve others WHILE
  blocked in recv on one stalled client (bounded to 10s). Normal browser traffic
  (20/20 rapid requests) is fine.
- Minor transport quirk (cosmetic, unaddressed): 303 empty-body responses show
  a garbled Content-Length (status-code length leaks in). Browsers cope via
  Connection: close. Flag if the user cares.
- Test-harness gotchas I hit (NOT server bugs): urllib auto-follows 303 (use
  curl -i / a no-redirect opener to see the 303); `grep -q` for `class="panel"`
  needs the pattern passed correctly; pgrep -f matches the harness's own bash
  wrapper (use ps -p <pid>); `ss`/`netstat` grep for :3007 is flaky (use a
  direct curl connect to confirm listening).
- User style: verify everything with real tool output (ad-hoc, stated as not
  suite-green); no faked success; non-destructive (don't delete the user's
  files — I left CMakeFiles.txt untouched); user is Astarcale (not David).

## Scratch files (all cleaned up; recreated per-verify as needed)
- /home/astar/.hermes/cache/scratch/subseconddb-web   (the running binary — KEEP)
- verify harnesses were mktemp hermes-verify-*.py/.sh, all rm'd after use.

## Code/ tooling + compile-time direction (2026-10-29, new)

### What Code/ is (read: Lexer.h/.hxx, Fitter.h/.hxx, Stripper.h/.hxx, CodeModule)
- CrabsTK/Code/ = the in-house C++ tooling pipeline: Lexer → Stripper → Fitter.
  No-stdlib, no allocation, caller-owned buffers, round-trip byte spans.
- Lexer (710 lines, production-grade): Clang-derived token taxonomy
  (TokenKinds.def, BSD), binary-search keyword table (C + C++11 + C++20),
  raw string literals, C++20 tokens (spacshipspace, ^^^, <<<<, etc.),
  longest-match operators, line/col tracking. Handles everything JSX/C++ needs.
- Fitter (203 lines, v1): enforces Chimera+ dialect. std:: detection (hard error),
  header guard check, tab detection, seam gate. Spacing/indent normalization
  deferred to v2 (explicitly commented). "Prettier for agents."
- Stripper (71 lines, complete): removes comment tokens, merges adjacent
  whitespace, round-trip safe.
- CodeModule (stub): wraps a Git repo, not implemented.
- Minor known bug: Lexer.hxx line 338 `(ISN)(pos - start_pos)` is a no-op cast
  (pos and start_pos are both ISN). Cosmetic. Raw-string line recount (lines
  312-321) is approximate (admitted in comment) — fine for JSX (no raw strings).

### The design (confirmed by user, 2026-10-29)
- .csx = C# side. .cpx = C++ side (C++ plus X). The extension, not the language.
- NO JSX files to parse. NO modified clang. NO C++ compiler.
- Prop drilling = the agent writes the element tree with explicit props in C++
  (the builder-function style already working in the TJsx runtime).
- "Compile time" step two = a TRANSFORM that takes the prop-drilled tree and
  emits optimized C++ (static, props baked in, no runtime interpretation).
  This is the Gate C JsxTransform.hxx work (the "emitted builder" contract).
- TWO-PHASE compiler: phase 1 (runtime TJsx tree, PROVEN working on SubsecondDb
  dashboard) proves the tree model. Phase 2 (codegen → optimized C++) is the
  missing transform. Standard pattern (React/Preact: interpret the tree, then
  compile the tree to direct calls).
- Code/ tooling sits BESIDE the site pipeline, not in it: it lexes .cpx sources
  for the Fitter (dialect enforcement) and a future LSP (agent feedback).
  It's the C++ authoring toolchain, not the site compiler.

### The real prize (user: "single-file header and .h/.hxx release of ASCIICrabs,
tree shaking, optimized code for agent context — the biggest win")
The single-file header is NOT just packaging. It's the CONTEXT DELIVERY
mechanism for agents. Right now agents #include a web of headers, each pulling
in more, and the context window fills with 90% of the library the task doesn't
need. Tree-shaken single-file headers deliver EXACTLY the API surface for the
task, inlined, optimized, in one bounded file. No include graph to navigate.

The website (SubsecondDb dashboard) is the PROOF-OF-CONCEPT. The real product
is: agent needs "I'm writing a Subseconddb web endpoint" → gets a tree-shaken
header with TWebJson + VectorDb + Crow + TJsx inlined (~40KB), everything else
shaken out → reads ONE file, has the full API surface, writes the code.

Key insight: the Code/Fitter ALREADY walks the token stream and identifies
referenced symbols (std:: detection, header guard, seam gate). Extend that walk
to build a symbol reference graph (definitions vs references) → keep/drop
decision → emit kept definitions into one header. THE FITTER'S REFERENCE WALK
IS THE TREE SHAKER. 80% of the way there already.

Pipeline:
  ASCIICrabs / CrabsTK sources (.h/.hxx)
    → Code/Lexer (tokenize, byte spans)
    → Code/Fitter + new TreeShaker (walk tokens, symbol ref graph, keep/drop)
    → single-file .hxx (kept definitions, inlined, optimized, no-stdlib,
      bounded, ready for agent context)

The no-stdlib/no-allocation/caller-owned-buffer discipline is what makes the
tree-shaken headers SMALL ENOUGH for an agent context window. A std::-based
library would bloat every header with template instantiations + allocator
boilerplate. The discipline is the feature.

Design verdict (final): right design, right time, and the right architecture
for the actual goal. The runtime proved the tree model. The Lexer/Fitter give
the C++ tooling + the tree-shaker substrate. The missing pieces are the
reference-graph extension to the Fitter and the single-file emitter.


### Remaining work (step two, not yet started)
1. The transform: tree → optimized C++ builder (Gate C JsxTransform.hxx rewrite).
2. The single-file rollup: concatenate generated builder + TJsx + Crow + shell
   into one .hxx (mechanical: #include-guard the pieces, namespace them).
3. Code/ Fitter v2 pass: spacing/indent normalization (currently deferred).
4. Code/ CodeModule: Git repo wrapper (currently a stub).
Open question (asked user, not answered): does the emitted C++ target the
existing TJsx runtime (emitted builders that still call the engine) or raw
byte emission (no TJsx at all, direct HTML writing with props inlined)?

### WebWorld + adversarial RL (iGeek side, user will build)
WebWorld = iGeek env where agents train to make, attack, defend websites.
Three roles, three models, one world:
  - Builder (1B-3B, offline): emits C++ handlers/routes. Reward: compiles,
    passes endpoint tests, context efficiency, latency.
  - Attacker (1B-2B, offline): emits HTTP requests/payloads. Reward: exploit
    works, is novel (not OWASP replay), is minimal.
  - Defense (0.5B-1B, ONLINE, in request path): raw-byte HTTP classifier,
    <2ms, ALLOW/DROP/SANITIZE. The bouncer, not the back-office guard.
    Trained by adversarial co-training with Attacker. Must be calibrated
    (precision/recall tradeoff via RL, not hand-tuned) so it blocks attacks
    without blocking legitimate agent traffic.
Adversarial co-training loop: Attacker finds new exploits → Defense retrains
on them → Defense blocks them. Defense doesn't get stale.
Hardware: 2x5070Ti 16GB (TP=2, ~28GB usable), 96GB DDR5, 6400. Defense runs
TP=1 on one GPU (~3GB VRAM), Builder/Attacker training on the other.

### Licensing + revenue (user decision, 2026-10-29)
- iGeek = source-available (not open-source). All ML/RL/WebWorld code lives
  in iGeek. NO ML code in SubsecondDb.
- SubsecondDb = Postgres extension license (free for commercial use).
  Components: Postgres + in-memory KV + CrabsTK + GPU-accelerated vector DB.
- Revenue: SubsecondDb hosting (sell hosting, not the software). Not the
  primary revenue stream, but funds development.
- Dependency graph: iGeek (top) → SubsecondDb → CrabsTK → ASCIICrabs.
  iGeek depends on SubsecondDb. SubsecondDb never knows iGeek exists.

### Scope for this session (user: "focus on SubsecondDb working with our
C++ JSX engine, I'll add WebWorld")
- MY scope: SubsecondDb + CrabsTK JSX engine. The tree shaker (A), the .cpx
  transform (B), the single-file header. WebWorld is the user's to build.
- WebWorld is "excellent proof of concept for how badass our API is" — the
  user will add it as a demo of the API's capability, not as part of the
  SubsecondDb deliverable.

## Not yet done / open (beyond the pending A/B/C decision)
- If user picks A or B: implement, rebuild, verify the .so (file/nm shows a
  proper PG module with the 10 PG_FUNCTION_INFO_V1 symbols).
- Optional (offered, not requested): a /api/db/reset that resets without bumping
  created_seq (currently "reset" is done via /api/db/create, which bumps seq).
- The Content-Length cosmetic quirk in Crow.hxx (see lessons).
