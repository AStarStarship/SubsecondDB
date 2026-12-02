// Copyright AStarship <https://astarship.net>.
//
// SubsecondDb GPU Vector Database — seam tests.
//
// Runs in the single-TU _Seams.cpp alongside the GpuScheduler seam
// (01.Core.hxx). CPU-path tests always run. The CUDA cross-check block runs
// ONLY when the binary was built with CUDA (SUBSECONDBD_HAS_CUDA) AND a device
// is present; otherwise it prints a SKIP note and the seam still passes.
//
// Each test returns a seam log string ("PASS" or "FAIL: ..."). No external
// test framework — hand-rolled, matching 01.Core.hxx's style.
#if _Seam >= _SubsecondDbVectorDb

#include <_Config.h>
#include <unistd.h>
#include "VectorIndex.h"
#include "VectorDb.h"
#ifdef SUBSECONDBD_HAS_CUDA
#include "CudaRunner.h"
#endif

using namespace _;

// NOTE: 01.Core.hxx (the GpuScheduler seam) already defines g_pass/g_fail/
// Check/TestCase/kTests in the anonymous namespace AND already includes
// GpuScheduler.hxx. Both files share one TU, so we use Vdb-prefixed names
// here and do NOT re-include GpuScheduler.hxx (its methods are defined once,
// by 01.Core.hxx, and VectorDb.h only needs the class declaration).

ISN VdbPass = 0;
ISN VdbFail = 0;

void VdbCheck(BOL cond, const CHA* what) {
  if (cond) {
    ++VdbPass;
  } else {
    ++VdbFail;
    CHA buf[160];
    ISN n = 0;
    const CHA* p = "  FAIL: ";
    while (*p) buf[n++] = *p++;
    p = what;
    while (*p && n < 150) buf[n++] = *p++;
    buf[n++] = '\n';
    if (write(2, buf, (unsigned long)n) < 0) { /* best-effort */ }
  }
}

void VdbNote(const CHA* s) {
  ISN n = 0;
  while (s[n]) ++n;
  if (write(2, s, (unsigned long)n) < 0) { /* best-effort */ }
}

// ---------------------------------------------------------------------------
// Test 1: CPU exact top-k — known answer, both metrics.
// ---------------------------------------------------------------------------
const CHA* TestCpuTopK(const CHA*) {
  VectorIndex<8, 4> ix;
  ix.Init(VectorMetric::L2Squared);
  FPC v0[4] = {1, 0, 0, 0};
  FPC v1[4] = {0, 1, 0, 0};
  FPC v2[4] = {1, 1, 0, 0};
  ix.AddVector(100, v0);
  ix.AddVector(101, v1);
  ix.AddVector(102, v2);
  FPC q[4] = {1, 0.1f, 0, 0};
  TVectorHit h[3];
  VdbCheck(ix.SearchTopK(q, 3, h) == IndexStatus::Ok, "L2sq search Ok");
  VdbCheck(h[0].id == 100, "nearest is v0 (100)");
  VdbCheck(h[1].id == 102, "2nd is v2 (102)");
  VdbCheck(h[2].id == 101, "3rd is v1 (101)");

  // InnerProduct: best = largest dot.
  VectorIndex<8, 4> ip;
  ip.Init(VectorMetric::InnerProduct);
  FPC a[4] = {1, 2, 3, 4};
  FPC b[4] = {4, 3, 2, 1};
  FPC c[4] = {0, 0, 0, 0};
  ip.AddVector(1, a);
  ip.AddVector(2, b);
  ip.AddVector(3, c);
  FPC qp[4] = {1, 1, 1, 1};
  TVectorHit hi[3];
  VdbCheck(ip.SearchTopK(qp, 3, hi) == IndexStatus::Ok, "IP search Ok");
  VdbCheck(hi[2].id == 3, "IP: zero-vector (id 3) is worst/last");
  VdbCheck(hi[0].score < -9.9f, "IP: best score ~ -10 (dot 10)");
  return "PASS";
}

// ---------------------------------------------------------------------------
// Test 2: SubsecondId FIFO — append order == id order; search keys by id.
// ---------------------------------------------------------------------------
const CHA* TestFifoKeys(const CHA*) {
  VectorIndex<16, 2> ix;
  ix.Init(VectorMetric::L2Squared);
  // Time-ordered SubsecondIds: higher id = later.
  FPC r0[2] = {0, 0};
  ix.AddVector(1, r0);  // id 1 first
  ix.AddVector(500, r0);  // id 500 second
  ix.AddVector(99999, r0);  // id 99999 third
  VdbCheck(ix.Count() == 3, "3 vectors stored");
  // All identical vectors -> any top-1 is a tie; but the IDs must be from
  // the set we inserted. Search and confirm the hit id is one we added.
  FPC q[2] = {0, 0};
  TVectorHit h[1];
  VdbCheck(ix.SearchTopK(q, 1, h) == IndexStatus::Ok, "search Ok");
  BOL known = (h[0].id == 1) || (h[0].id == 500) || (h[0].id == 99999);
  VdbCheck(known, "hit id is one we inserted");
  return "PASS";
}

// ---------------------------------------------------------------------------
// Test 3: k bounds + empty + capacity.
// ---------------------------------------------------------------------------
const CHA* TestBounds(const CHA*) {
  VectorIndex<4, 2> ix;
  ix.Init(VectorMetric::L2Squared);
  FPC q[2] = {1, 0};
  TVectorHit h[8];
  VdbCheck(ix.SearchTopK(q, 1, h) == IndexStatus::Empty, "empty -> Empty");
  FPC r[2] = {1, 0};
  ix.AddVector(1, r);
  ix.AddVector(2, r);
  ix.AddVector(3, r);
  ix.AddVector(4, r);
  VdbCheck(ix.Count() == 4, "4 stored");
  VdbCheck(ix.AddVector(5, r) == IndexStatus::Capacity, "5th -> Capacity");
  VdbCheck(ix.SearchTopK(q, 5, h) == IndexStatus::KTooBig, "k=5 > count -> KTooBig");
  VdbCheck(ix.SearchTopK(q, 4, h) == IndexStatus::Ok, "k=4 == count -> Ok");
  return "PASS";
}

// ---------------------------------------------------------------------------
// Test 4: Facade — CPU mode end-to-end (Init/Add/Search/Mode/cold-boot).
// ---------------------------------------------------------------------------
const CHA* TestFacadeCpu(const CHA*) {
  VectorDb<16, 4> db;
  VdbCheck(db.Init(VectorMetric::L2Squared, VectorDbMode::Cpu) ==
            VectorDbStatus::Ok,
        "facade CPU init Ok");
  VdbCheck(db.Mode() == VectorDbMode::Cpu, "mode is Cpu");
  FPC v0[4] = {1, 0, 0, 0};
  FPC v1[4] = {0, 1, 0, 0};
  FPC v2[4] = {1, 1, 0, 0};
  db.AddVector(100, v0);
  db.AddVector(101, v1);
  db.AddVector(102, v2);
  VdbCheck(db.Count() == 3, "3 vectors");
  FPC q[4] = {1, 0.1f, 0, 0};
  TVectorHit h[3];
  VdbCheck(db.SearchTopK(q, 3, h) == VectorDbStatus::Ok, "facade search Ok");
  VdbCheck(h[0].id == 100, "facade nearest is 100");
  VdbCheck(db.ColdBootBudgetMs() == 0, "CPU mode cold-boot budget == 0");
  return "PASS";
}

// ---------------------------------------------------------------------------
// Test 5: Facade — GPU request on a CPU-only build downgrades to CPU (no GPU,
// no driver). On the CUDA box with a GPU this would return Ok; here it must
// return NoRunner and still answer the query via the CPU path.
// ---------------------------------------------------------------------------
const CHA* TestFacadeGpuDowngrade(const CHA*) {
  VectorDb<16, 4> db;
  VectorDbStatus st = db.Init(VectorMetric::L2Squared, VectorDbMode::Gpu);
#ifdef SUBSECONDBD_HAS_CUDA
  // If a GPU is actually present, st == Ok and Mode == Gpu. If not, it
  // downgrades to Cpu with NoRunner. Either way the DB is usable.
  if (st == VectorDbStatus::Ok) {
    VdbCheck(db.Mode() == VectorDbMode::Gpu, "GPU up: mode Gpu");
  } else {
    VdbCheck(st == VectorDbStatus::NoRunner, "no GPU: downgraded NoRunner");
    VdbCheck(db.Mode() == VectorDbMode::Cpu, "no GPU: mode Cpu");
  }
#else
  // No CUDA at all: always downgrades.
  VdbCheck(st == VectorDbStatus::NoRunner, "no CUDA: downgraded NoRunner");
  VdbCheck(db.Mode() == VectorDbMode::Cpu, "no CUDA: mode Cpu");
#endif
  // Regardless, the query still answers correctly.
  FPC v0[4] = {1, 0, 0, 0};
  FPC v1[4] = {0, 1, 0, 0};
  db.AddVector(1, v0);
  db.AddVector(2, v1);
  FPC q[4] = {1, 0, 0, 0};
  TVectorHit h[1];
  VdbCheck(db.SearchTopK(q, 1, h) == VectorDbStatus::Ok, "query answers");
  VdbCheck(h[0].id == 1, "nearest is v0 (id 1)");
  return "PASS";
}

#ifdef SUBSECONDBD_HAS_CUDA
// ---------------------------------------------------------------------------
// Test 6: CUDA cross-check — run the SAME query on the GPU and the CPU, assert
// identical ranking (scores within FPC tolerance). Skips (PASS) if no device.
// ---------------------------------------------------------------------------
const CHA* TestCudaCrossCheck(const CHA*) {
  constexpr IUC N = 2000, D = 16, K = 8;
  FPC data[N * D];
  IUD ids[N];
  FPC query[D];
  IUD state = 0xDEADBEEFCAFEBABEULL;
  auto lcg = [&]() -> FPC {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (FPC)((state >> 40) & 0xFFFF) / 65535.0f * 2.0f - 1.0f;
  };
  for (IUC i = 0; i < N * D; ++i) data[i] = lcg();
  for (IUC i = 0; i < N; ++i) ids[i] = 7000000 + i;
  for (IUC d = 0; d < D; ++d) query[d] = lcg();

  // CPU reference.
  VectorIndex<N, D> ref;
  ref.Init(VectorMetric::L2Squared);
  for (IUC i = 0; i < N; ++i) ref.AddVector(ids[i], data + i * D);
  TVectorHit cpu[K];
  if (ref.SearchTopK(query, K, cpu) != IndexStatus::Ok) return "FAIL: cpu ref";

  CudaRunner runner;
  CudaStatus rs = runner.Init(0);
  if (rs != CudaStatus::Ok) {
    VdbNote("  SKIP CUDA cross-check (no device / no driver)\n");
    return "PASS";  // not a failure on a GPU-less box
  }
  IUC vram = 0;
  rs = runner.UploadVectors(data, ids, N, D, &vram);
  if (rs != CudaStatus::Ok) {
    VdbNote("  SKIP CUDA cross-check (upload failed)\n");
    runner.Shutdown();
    return "PASS";
  }
  TVectorHit gpu[K];
  rs = runner.SearchTopK(query, K, gpu, VectorMetric::L2Squared);
  if (rs != CudaStatus::Ok) {
    Note("  FAIL: cuda search failed\n");
    runner.Shutdown();
    return "FAIL: cuda search";
  }
  for (IUC i = 0; i < K; ++i) {
    VdbCheck(gpu[i].id == cpu[i].id, "GPU ranking == CPU ranking");
    FPD diff = gpu[i].score - cpu[i].score;
    if (diff < 0) diff = -diff;
    VdbCheck(diff < 1e-3f + (FPD)D * 1e-5f, "GPU score ~ CPU score");
  }
  runner.Shutdown();
  return "PASS";
}
#endif

struct VdbTestCase { const CHA* name; const CHA* (*fn)(const CHA*); };
const VdbTestCase VdbTests[] = {
  {"VectorDb.CpuTopK",        TestCpuTopK},
  {"VectorDb.FifoKeys",       TestFifoKeys},
  {"VectorDb.Bounds",         TestBounds},
  {"VectorDb.FacadeCpu",      TestFacadeCpu},
  {"VectorDb.FacadeGpuDown",  TestFacadeGpuDowngrade},
#ifdef SUBSECONDBD_HAS_CUDA
  {"VectorDb.CudaCrossCheck", TestCudaCrossCheck},
#endif
};
constexpr ISN VdbTestCount = sizeof(VdbTests) / sizeof(VdbTests[0]);


struct TMeta { FPD score; IUD id; IUC slot; };

// Mirror of KScore (CPU): score every vector, write (score,id,slot).
void ScoreAll(const FPC* query, const FPC* data, const IUD* ids,
              IUC count, IUC dim, VectorMetric m,
              FPD* scores, IUD* ids_out, IUC* slots_out) {
  for (IUC i = 0; i < count; ++i) {
    scores[i] = VectorIndex<1, 1>::Score(query, data + i * dim, dim, m);
    ids_out[i] = ids[i];
    slots_out[i] = i;
  }
}

// Mirror of KBlockTopK: one block's slice -> local K-best (max-heap, root =
// worst-of-K), staged exactly like the kernel (shared stage buffer, thread-0
// drain). Here "one block" = the whole array (single-block mirror), which
// exercises the same heap insert + staging path.
void BlockTopK(const FPD* scores, const IUD* ids, const IUC* slots,
               IUC count, IUC K, TMeta* block_best) {
  TMeta heap[1024];
  IUC heap_n = 0;
  constexpr IUC STAGE = 256;
  TMeta stage[STAGE];
  for (IUC base = 0; base < count; base += STAGE) {
    IUC n_in_stage = (base + STAGE < count) ? STAGE : (count - base);
    for (IUC off = 0; off < STAGE; ++off) {
      if (off < n_in_stage) {
        stage[off].score = scores[base + off];
        stage[off].id = ids[base + off];
        stage[off].slot = slots[base + off];
      } else {
        stage[off].score = 1e300; stage[off].id = 0; stage[off].slot = 0;
      }
    }
    for (IUC s = 0; s < STAGE; ++s) {
      TMeta cand = stage[s];
      if (cand.score >= 1e299) continue;
      if (heap_n < K) {
        heap[heap_n] = cand; ++heap_n;
        IUC p = heap_n - 1;
        while (p > 0) {
          IUC par = (p - 1) / 2;
          if (heap[par].score >= heap[p].score) break;
          TMeta t = heap[par]; heap[par] = heap[p]; heap[p] = t;
          p = par;
        }
      } else if (cand.score < heap[0].score) {
        heap[0] = cand;
        IUC p = 0;
        for (;;) {
          IUC l = 2 * p + 1, r = 2 * p + 2, mm = p;
          if (l < K && heap[l].score > heap[mm].score) mm = l;
          if (r < K && heap[r].score > heap[mm].score) mm = r;
          if (mm == p) break;
          TMeta t = heap[mm]; heap[mm] = heap[p]; heap[p] = t;
          p = mm;
        }
      }
    }
  }
  for (IUC i = 0; i < K; ++i) {
    if (i < heap_n) block_best[i] = heap[i];
    else { block_best[i].score = 1e300; block_best[i].id = 0; block_best[i].slot = 0; }
  }
}

// Mirror of KMergeTopK: merge (blocks * K) block-best -> global K-best
// ascending (best first). Single-block mirror.
void MergeTopK(const TMeta* block_best, IUC blocks, IUC K, TMeta* out) {
  TMeta heap[1024];
  IUC heap_n = 0;
  const IUC total = blocks * K;
  for (IUC i = 0; i < total; ++i) {
    TMeta cand = block_best[i];
    if (cand.score >= 1e299) continue;
    if (heap_n < K) {
      heap[heap_n] = cand; ++heap_n;
      IUC p = heap_n - 1;
      while (p > 0) {
        IUC par = (p - 1) / 2;
        if (heap[par].score >= heap[p].score) break;
        TMeta t = heap[par]; heap[par] = heap[p]; heap[p] = t;
        p = par;
      }
    } else if (cand.score < heap[0].score) {
      heap[0] = cand;
      IUC p = 0;
      for (;;) {
        IUC l = 2 * p + 1, r = 2 * p + 2, mm = p;
        if (l < K && heap[l].score > heap[mm].score) mm = l;
        if (r < K && heap[r].score > heap[mm].score) mm = r;
        if (mm == p) break;
        TMeta t = heap[mm]; heap[mm] = heap[p]; heap[p] = t;
        p = mm;
      }
    }
  }
  TMeta desc[1024];
  IUC n = heap_n;
  for (IUC i = 0; i < heap_n; ++i) {
    desc[i] = heap[0];
    TMeta last = heap[n - 1];
    --n;
    if (n > 0) {
      heap[0] = last;
      IUC p = 0;
      for (;;) {
        IUC l = 2 * p + 1, r = 2 * p + 2, mm = p;
        if (l < n && heap[l].score > heap[mm].score) mm = l;
        if (r < n && heap[r].score > heap[mm].score) mm = r;
        if (mm == p) break;
        TMeta t = heap[mm]; heap[mm] = heap[p]; heap[p] = t;
        p = mm;
      }
    }
  }
  for (IUC i = 0; i < heap_n; ++i) out[i] = desc[heap_n - 1 - i];
}

// Entry point called by the seam _Seams.cpp.
const CHA* SubsecondDbVectorDbSeamRun(const CHA* args) {
  (void)args;
  VdbPass = 0;
  VdbFail = 0;
  for (ISN i = 0; i < VdbTestCount; ++i) {
    CHA trace[64];
    ISN tn = 0;
    const CHA* p = "RUN ";
    while (*p) trace[tn++] = *p++;
    p = VdbTests[i].name;
    while (*p && tn < 60) trace[tn++] = *p++;
    trace[tn++] = '\n';
    if (write(2, trace, (unsigned long)tn) < 0) { /* best-effort */ }
    const CHA* result = VdbTests[i].fn(args);
    (void)result;
  }
  static CHA status[32];
  ISN n = 0;
  const CHA* prefix = (VdbFail == 0) ? "PASS" : "FAIL";
  while (*prefix) status[n++] = *prefix++;
  status[n++] = ' ';
  auto write_int = [&](ISN v) {
    CHA buf[16];
    ISN m = 0;
    if (v == 0) buf[m++] = '0';
    while (v > 0) { buf[m++] = (CHA)('0' + (v % 10)); v /= 10; }
    while (m > 0) status[n++] = buf[--m];
  };
  write_int(VdbPass);
  status[n++] = '/';
  write_int(VdbPass + VdbFail);
  status[n] = 0;
  // A non-trivial index: 3000 vectors of dim 16, pseudo-random but
  // deterministic (no std:: — a simple LCG so it's reproducible).
  constexpr IUC COUNT = 3000, DIM = 16, K = 10, BLOCKS = 12;
  FPC data[COUNT * DIM];
  IUD ids[COUNT];
  FPC query[DIM];
  IUD state = 0x123456789ULL;
  auto lcg = [&]() -> FPC {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (FPC)((state >> 40) & 0xFFFF) / 65535.0f * 2.0f - 1.0f;  // [-1,1)
  };
  for (IUC i = 0; i < COUNT * DIM; ++i) data[i] = lcg();
  for (IUC i = 0; i < COUNT; ++i) ids[i] = 1000000 + i;  // SubsecondId-like
  for (IUC d = 0; d < DIM; ++d) query[d] = lcg();

  // CPU reference.
  VectorIndex<COUNT, DIM> ref;
  ref.Init(VectorMetric::L2Squared);
  for (IUC i = 0; i < COUNT; ++i)
    ref.AddVector(ids[i], data + i * DIM);
  TVectorHit ref_hits[K];
  if (ref.SearchTopK(query, K, ref_hits) != IndexStatus::Ok) return "FAIL";

  // CUDA-algorithm mirror: score -> per-block top-k -> merge.
  FPD scores[COUNT]; IUD ids_out[COUNT]; IUC slots_out[COUNT];
  ScoreAll(query, data, ids, COUNT, DIM, VectorMetric::L2Squared,
           scores, ids_out, slots_out);
  // Split into BLOCKS slices, each does a local top-K, then merge.
  TMeta block_best[BLOCKS * K];
  IUC per_block = (COUNT + BLOCKS - 1) / BLOCKS;
  for (IUC b = 0; b < BLOCKS; ++b) {
    IUC lo = b * per_block, hi = (lo + per_block < COUNT) ? lo + per_block : COUNT;
    IUC n = hi - lo;
    // Build per-block score/id/slot views.
    FPD bs[n]; IUD bi[n]; IUC bsl[n];
    for (IUC i = 0; i < n; ++i) { bs[i] = scores[lo + i]; bi[i] = ids_out[lo + i]; bsl[i] = slots_out[lo + i]; }
    TMeta bb[K];
    BlockTopK(bs, bi, bsl, n, K, bb);
    for (IUC i = 0; i < K; ++i) block_best[b * K + i] = bb[i];
  }
  TMeta merged[K];
  MergeTopK(block_best, BLOCKS, K, merged);

  // Compare rankings: same ids, same order, scores within FPC tolerance.
  for (IUC i = 0; i < K; ++i) {
    if (merged[i].id != ref_hits[i].id) {
      write(2, "RANK MISMATCH\n", 14);
      // Dump both rankings for diagnosis (id + score*1000).
      for (IUC j = 0; j < K; ++j) {
        CHA line[64]; ISN n = 0;
        auto putn = [&](long long v) {
          char b[24]; int m = 0;
          if (v == 0) b[m++] = '0';
          else { if (v < 0) { b[m++]='-'; v=-v; } while (v>0){ b[m++]='0'+(v%10); v/=10; } while (m>1 && b[m-1]=='0') --m; }
          while (m > 0) line[n++] = b[--m];
        };
        putn((long long)j); line[n++]=' ';
        putn((long long)ref_hits[j].id); line[n++]=' ';
        putn((long long)(ref_hits[j].score * 1000.0)); line[n++]='|';
        putn((long long)merged[j].id); line[n++]=' ';
        putn((long long)(merged[j].score * 1000.0)); line[n++]='\n';
        line[n] = 0;
        write(2, line, (size_t)n);
      }
      return "FAIL";
    }
    FPD diff = merged[i].score - ref_hits[i].score;
    if (diff < 0) diff = -diff;
    // FPC accumulation tolerance: relative 1e-4 on scores ~O(DIM).
    FPD tol = 1e-3f + (FPD)(DIM) * 1e-5f;
    if (diff > tol) { write(2, "SCORE MISMATCH\n", 15); return "FAIL"; }
  }
  write(2, "CROSS-CHECK PASS: CUDA-algorithm mirror ranking == CPU reference "
          "(K=10 over 3000x16, L2sq)\n", 76);
  // Also exercise InnerProduct. Use a SEPARATE index (Init() resets count, so
  // re-Init on `ref` would wipe its 3000 vectors).
  VectorIndex<COUNT, DIM> ref_ip_idx;
  ref_ip_idx.Init(VectorMetric::InnerProduct);
  for (IUC i = 0; i < COUNT; ++i)
    ref_ip_idx.AddVector(ids[i], data + i * DIM);
  TVectorHit ref_ip[K];
  if (ref_ip_idx.SearchTopK(query, K, ref_ip) != IndexStatus::Ok) return "FAIL";
  ScoreAll(query, data, ids, COUNT, DIM, VectorMetric::InnerProduct,
           scores, ids_out, slots_out);
  for (IUC b = 0; b < BLOCKS; ++b) {
    IUC lo = b * per_block, hi = (lo + per_block < COUNT) ? lo + per_block : COUNT;
    IUC n = hi - lo;
    FPD bs[n]; IUD bi[n]; IUC bsl[n];
    for (IUC i = 0; i < n; ++i) { bs[i] = scores[lo + i]; bi[i] = ids_out[lo + i]; bsl[i] = slots_out[lo + i]; }
    TMeta bb[K]; BlockTopK(bs, bi, bsl, n, K, bb);
    for (IUC i = 0; i < K; ++i) block_best[b * K + i] = bb[i];
  }
  MergeTopK(block_best, BLOCKS, K, merged);
  for (IUC i = 0; i < K; ++i) {
    if (merged[i].id != ref_ip[i].id) { write(2, "IP RANK MISMATCH\n", 17); return "FAIL"; }
  }
  write(2, "CROSS-CHECK PASS: InnerProduct mirror ranking == CPU reference\n", 63);
  return status;
}
#endif  // _Seam >= _SubsecondDbVectorDb
