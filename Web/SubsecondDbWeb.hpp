// Copyright AStarship <https://astarship.net>.
#pragma once
#ifndef _SubsecondDbWebHPP
#define _SubsecondDbWebHPP
#include <_Config.h>

/* SubsecondDb Web Server — control plane for the VectorDb, JSX-rendered.
This is the consumer, not the framework. It includes:
  * SubsecondDb/Gpu/VectorDb.h — the real database (VectorDb<Cap, Dim>).
  * CrabsTK/JSX/Jsx.hxx        — the JSX runtime (tree + renderer).
  * CrabsTK/Web/Crow.hxx       — the loopback HTTP transport (TCrowApp).

It does NOT re-declare HTTP types. It does NOT copy the transport.
It does NOT fake database responses: every endpoint calls a real
VectorDb method, and unsupported operations return honest 503.

Routes (Appwrite shape: collections -> documents -> CRUD + console):
  GET  /            JSX dashboard (status + vector count + mode).
  GET  /health      Plain-text liveness.
  GET  /api/status  JSON: mode, count, capacity, dim.
  POST /api/vector  Add a vector (JSON body: {"id":123,"x":[...]}).
  POST /api/search  Top-k search (JSON body: {"q":[...],"k":2}).
  *    /api/*       Honest 503 for unsupported ops (no fake success).

No C++ stdlib. ASCIICrabs types. Caller-owned arena. Single-threaded.
The ASCIICrabs implementation rollup. Jsx.hxx includes COut.hxx, whose
CPrint/TPrint machinery references non-template function bodies (Stringf,
Valuef, SScan, ATypeSizeOfPOD) that live in the .hxx impl files. The Gpu
build doesn't pull COut, so it doesn't need the rollup; the Web build does.
Including the rollup here brings in those bodies for the single TU. */

#include "_Package.hxx"

// The real database facade.
#include "VectorDb.h"
// GpuScheduler's non-template method bodies (Init, etc.) live in the .hxx.
#include "GpuScheduler.hxx"

/* The JSX runtime (tree + renderer). Gated by CRABSTK_JSX_CORE (defined in
the build). Included directly, not via the CrabsTK rollup (which pulls in
the unfinished Web/_Package.hxx). */
#include "Jsx.hxx"

// The loopback HTTP transport (TCrowApp). Gated by CRABSTK_WEB_CORE.
#include "Crow.hxx"

namespace _ {

// Compile-time bounds for the served index. Override in the build.
#ifndef SUBSECONDBD_WEB_CAPACITY
#define SUBSECONDBD_WEB_CAPACITY 1024
#endif
#ifndef SUBSECONDBD_WEB_DIM
#define SUBSECONDBD_WEB_DIM 4
#endif

/* The one database the web server serves. A small fixed index is enough for a
LAN demo; the caller can swap in a larger Capacity/Dim at the template site. */
using WebVectorDb = VectorDb<SUBSECONDBD_WEB_CAPACITY, SUBSECONDBD_WEB_DIM>;

/* WebDbMeta — the server-side identity of the served database.
The VectorDb template has no name (it's a fixed index). The name is the
web layer's concern: it's what "create a database" / "rename" mean in the
demo. A bounded CHA[64] holds the name (no heap, no std::string). Create
resets the index and sets a fresh name; Rename just changes the name.
Both are in-memory for the LAN demo (persistence is a later gate). */
struct WebDbMeta {
  CHA  name[64];
  IUD  created_seq;  // increments on every Create; 0 = never created.
  BOL  created;      // has Create been called (vs. the default instance)?

  WebDbMeta() : created_seq(0), created(false) {
    SetName("subseconddb");
  }

  // Copy a bounded name into name[] (truncates to 63 + NUL).
  void SetName(const CHA* src) {
    ISN n = 0;
    while (src && src[n] && n < 63) {
      name[n] = src[n];
      n++;
    }
    name[n] = 0;
  }
  const CHA* Name() const { return name; }

  /* Create a fresh database: reset the index, set the name, bump the seq.
  Returns Ok on success, NotInit if the db isn't up. */
  VectorDbStatus Create(WebVectorDb& db, const CHA* new_name) {
    if (!db.inited) return VectorDbStatus::NotInit;
    // Reset the index (re-Init clears it).
    if (db.Init(db.metric, db.mode) != VectorDbStatus::Ok) {
      // GPU downgrade returns NoRunner but still leaves it inited; accept it.
      if (db.mode == VectorDbMode::Gpu) return VectorDbStatus::NoRunner;
      return VectorDbStatus::NotInit;
    }
    SetName(new_name);
    created_seq++;
    created = true;
    return VectorDbStatus::Ok;
  }

  // Rename the served database. Returns Ok, or BadPtr if the name is empty.
  VectorDbStatus Rename(const CHA* new_name) {
    if (!new_name || !new_name[0]) return VectorDbStatus::BadPtr;
    SetName(new_name);
    return VectorDbStatus::Ok;
  }

  /* Clear the vectors (re-Init the index) WITHOUT changing the name or bumping
  the created_seq. This is the "wipe the data, keep the database" operation
  — distinct from Create (which also renames + bumps seq). */
  VectorDbStatus Clear(WebVectorDb& db) {
    if (!db.inited) return VectorDbStatus::NotInit;
    VectorDbStatus st = db.Init(db.metric, db.mode);
    // NoRunner is the CPU-box result of a GPU downgrade; the index is still
    // cleared, so treat it as success for the clear.
    if (st == VectorDbStatus::Ok || st == VectorDbStatus::NoRunner)
      return VectorDbStatus::Ok;
    return st;
  }
};

/* A minimal, honest JSON body parser for the two POST routes. It reads the
bounded THttpRequest body (no heap) and extracts integer SubsecondIds and
float vectors. It does NOT parse arbitrary JSON — it recognizes the exact
shapes the demo sends:
  add:    {"id":123,"x":[1.0,2.0,3.0,4.0]}
  search: {"q":[1.0,2.0,3.0,4.0],"k":2}
Returns 0 on success, negative on malformed input. */
struct TWebJson {
  static BOL ParseId(const CHA* body, ISN body_len, IUD* out_id) {
    const CHA* p = body;
    const CHA* end = body + body_len;
    while (p < end) {
      if (p[0] == 'i' && p + 4 <= end && p[1] == 'd' && p[2] == '"' &&
          (p[3] == ':' || p[3] == ' ')) {
        p += 4;
        while (p < end && *p == ' ') p++;
        IUD v = 0;
        BOL any = false;
        while (p < end && *p >= '0' && *p <= '9') {
          v = v * 10 + IUD(*p - '0');
          p++;
          any = true;
        }
        if (any) { *out_id = v; return true; }
        return false;
      }
      p++;
    }
    return false;
  }

  /* Parse the float array after a given key ("x" or "q") into out[0..n-1].
  Returns the count parsed, or -1 if the key is absent / malformed. */
  static ISN ParseFloats(const CHA* body, ISN body_len, CHA key,
                         FPC* out, ISN out_cap) {
    const CHA* p = body;
    const CHA* end = body + body_len;
    while (p < end) {
      if (p[0] == '"' && p + 3 <= end && p[1] == key && p[2] == '"' &&
          (p[3] == ':' || p[3] == ' ')) {
        p += 4;
        while (p < end && *p == ' ') p++;
        if (p >= end || *p != '[') return -1;
        p++;  // skip '['
        ISN n = 0;
        while (p < end && *p != ']' && n < out_cap) {
          while (p < end && (*p == ' ' || *p == ',')) p++;
          if (p >= end || *p == ']') break;
          FPC v = 0;
          BOL neg = false;
          if (*p == '-') { neg = true; p++; }
          else if (*p == '+') { p++; }
          BOL any = false;
          while (p < end && *p >= '0' && *p <= '9') {
            v = v * 10 + FPC(*p - '0');
            p++;
            any = true;
          }
          if (p < end && *p == '.') {
            p++;
            FPC frac = 0.1f;
            while (p < end && *p >= '0' && *p <= '9') {
              v += FPC(*p - '0') * frac;
              frac *= 0.1f;
              p++;
              any = true;
            }
          }
          if (p < end && (*p == 'e' || *p == 'E')) {
            p++;
            BOL eneg = false;
            if (p < end && *p == '-') { eneg = true; p++; }
            else if (p < end && *p == '+') { p++; }
            IUC expv = 0;
            while (p < end && *p >= '0' && *p <= '9') {
              expv = expv * 10 + IUC(*p - '0');
              p++;
            }
            FPC scale = 1.0f;
            for (IUC e = 0; e < expv; e++) scale *= 10.0f;
            v = eneg ? v / scale : v * scale;
          }
          if (!any) return -1;
          out[n++] = neg ? -v : v;
        }
        if (p < end && *p == ']') p++;
        return n;
      }
      p++;
    }
    return -1;
  }

  // Parse an integer after "k":.
  static BOL ParseK(const CHA* body, ISN body_len, IUC* out_k) {
    const CHA* p = body;
    const CHA* end = body + body_len;
    while (p < end) {
      if (p[0] == '"' && p + 3 <= end && p[1] == 'k' && p[2] == '"' &&
          (p[3] == ':' || p[3] == ' ')) {
        p += 4;
        while (p < end && *p == ' ') p++;
        IUC v = 0;
        BOL any = false;
        while (p < end && *p >= '0' && *p <= '9') {
          v = v * 10 + IUC(*p - '0');
          p++;
          any = true;
        }
        if (any) { *out_k = v; return true; }
        return false;
      }
      p++;
    }
    return false;
  }

  /*Parse a string value after "<key>":" into out[0..cap-1] (NUL-terminated).
  Recognizes the exact shapes the demo sends (no JSON escapes handled: the
  browser form submits plain ASCII names). Returns true on success. */
  static BOL ParseString(const CHA* body, ISN body_len, const CHA* key,
                         CHA* out, ISN cap) {
    if (!body || cap < 2) return false;
    ISN kl = 0;
    while (key[kl]) kl++;
    const CHA* p = body;
    const CHA* end = body + body_len;
    while (p < end) {
      // Match  "<key>"  followed by ':' (and optional spaces) then '"'.
      if (p[0] == '"' && end - p >= kl + 2) {
        BOL match = true;
        for (ISN i = 0; i < kl; i++) {
          if (p[1 + i] != key[i]) { match = false; break; }
        }
        if (match && p[kl + 1] == '"') {
          const CHA* q = p + kl + 2;  // past the closing quote of the key
          while (q < end && *q == ' ') q++;
          if (q < end && *q == ':') q++;
          while (q < end && *q == ' ') q++;
          if (q >= end || *q != '"') return false;
          q++;  // past the opening quote of the value
          ISN n = 0;
          while (q < end && *q != '"' && n < cap - 1) {
            CHA c = *q;
            // Reject control chars and the quote; keep printable ASCII.
            if (c < 0x20 || c == '\\') return false;
            out[n++] = c;
            q++;
          }
          if (q >= end) return false;  // unterminated
          out[n] = 0;
          return n > 0;
        }
      }
      p++;
    }
    return false;
  }
  /*Parse a urlencoded integer value (id=123) into out (IUD). Unescapes %XX
  (the id is numeric so no escapes in practice, but be correct). Returns
  true on success. */
  static BOL ParseUrlEncodedU64(const CHA* body, ISN body_len, const CHA* key,
                                IUD* out) {
    if (!body) return false;
    CHA tmp[64];
    if (!ParseUrlEncoded(body, body_len, key, tmp, ISN(sizeof(tmp))))
      return false;
    IUD v = 0;
    BOL any = false;
    for (ISN i = 0; tmp[i]; i++) {
      if (tmp[i] < '0' || tmp[i] > '9') return false;
      v = v * 10 + IUD(tmp[i] - '0');
      any = true;
    }
    if (!any) return false;
    *out = v;
    return true;
  }

  /*Parse a urlencoded float-array value (x=1,2,3,4) into out[0..out_cap-1].
  The dashboard Add form posts x as comma-separated floats, not a JSON array.
  Returns the count parsed, or -1 if the key is absent / malformed. */
  static ISN ParseFloatsCsv(const CHA* body, ISN body_len, const CHA* key,
                            FPC* out, ISN out_cap) {
    if (!body || out_cap < 1) return -1;
    ISN kl = 0;
    while (key[kl]) kl++;
    const CHA* p = body;
    const CHA* end = body + body_len;
    while (p + kl + 1 <= end) {
      BOL match = (p[0] == key[0]);
      for (ISN i = 1; i < kl && match; i++) match = (p[i] == key[i]);
      if (match && p[kl] == '=') {
        const CHA* q = p + kl + 1;
        const CHA* stop = q;
        while (stop < end && *stop != '&') stop++;
        ISN n = 0;
        for (; q < stop && n < out_cap; ) {
          while (q < stop && (*q == ',' || *q == ' ')) q++;
          if (q >= stop) break;
          FPC v = 0;
          BOL neg = false, any = false;
          if (*q == '-') { neg = true; q++; }
          else if (*q == '+') { q++; }
          while (q < stop && *q >= '0' && *q <= '9') {
            v = v * 10 + FPC(*q - '0');
            q++;
            any = true;
          }
          if (q < stop && *q == '.') {
            q++;
            FPC frac = 0.1f;
            while (q < stop && *q >= '0' && *q <= '9') {
              v += FPC(*q - '0') * frac;
              frac *= 0.1f;
              q++;
              any = true;
            }
          }
          if (!any) return -1;
          out[n++] = neg ? -v : v;
        }
        return n;
      }
      p++;
    }
    return -1;
  }

  // Small hex helpers for urlencoded %XX decoding.
  static BOL is_hex(CHA c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
  }
  static IUC hexval(CHA c) {
    if (c >= '0' && c <= '9') return IUC(c - '0');
    if (c >= 'a' && c <= 'f') return IUC(c - 'a' + 10);
    return IUC(c - 'A' + 10);
  }

  /*Parse a urlencoded form value (name=VALUE) into out[0..cap-1]. Browser
  form submits (application/x-www-form-urlencoded), not JSON. Unescapes
  %XX and '+' -> space. Returns true on success. */
  static BOL ParseUrlEncoded(const CHA* body, ISN body_len, const CHA* key,
                             CHA* out, ISN cap) {
    if (!body || cap < 2) return false;
    ISN kl = 0;
    while (key[kl]) kl++;
    const CHA* p = body;
    const CHA* end = body + body_len;
    while (p + kl + 1 <= end) {
      BOL match = (p[0] == key[0]);
      for (ISN i = 1; i < kl && match; i++) match = (p[i] == key[i]);
      if (match && p[kl] == '=') {
        const CHA* q = p + kl + 1;
        // The value runs to the next '&' or end-of-body.
        const CHA* stop = q;
        while (stop < end && *stop != '&') stop++;
        ISN n = 0;
        for (; q < stop && n < cap - 1; q++) {
          if (q + 2 < end && q[0] == '%' && is_hex(q[1]) && is_hex(q[2])) {
            out[n++] = CHA(hexval(q[1]) * 16 + hexval(q[2]));
            q += 2;
          } else if (q[0] == '+') {
            out[n++] = ' ';
          } else {
            out[n++] = q[0];
          }
        }
        out[n] = 0;
        return n > 0;
      }
      p++;
    }
    return false;
  }
};

// Format an unsigned 64-bit integer into a bounded buffer. Returns length.
inline ISN FmtU64(CHA* out, ISN out_cap, IUD v) {
  CHA tmp[20];
  ISN n = 0;
  if (v == 0) { tmp[n++] = '0'; }
  else {
    while (v > 0) { tmp[n++] = CHA('0' + (v % 10)); v /= 10; }
  }
  ISN o = 0;
  for (ISN i = n; i > 0 && o < out_cap - 1; i--) out[o++] = tmp[i - 1];
  out[o] = 0;
  return o;
}

// Format a double into a bounded buffer (fixed 6-decimal, no locale).
inline ISN FmtF64(CHA* out, ISN out_cap, FPD v) {
  if (out_cap < 2) return 0;
  BOL neg = v < 0;
  FPD a = neg ? -v : v;
  IUD ip = IUD(a);
  FPD frac = a - FPD(ip);
  IUD fr = IUD(frac * 1000000.0f + 0.5f);
  CHA tmp[40];
  ISN n = 0;
  if (neg) tmp[n++] = '-';
  CHA itmp[20];
  ISN in = 0;
  if (ip == 0) itmp[in++] = '0';
  else { while (ip > 0) { itmp[in++] = CHA('0' + (ip % 10)); ip /= 10; } }
  for (ISN i = in; i > 0 && n < 24; i--) tmp[n++] = itmp[i - 1];
  tmp[n++] = '.';
  CHA ftmp[6];
  for (ISN i = 0; i < 6; i++) {
    ftmp[i] = CHA('0' + (fr % 10));
    fr /= 10;
  }
  for (ISN i = 5; i >= 0 && n < 30; i--) tmp[n++] = ftmp[i];
  tmp[n] = 0;
  ISN o = 0;
  for (ISN i = 0; i < n && o < out_cap - 1; i++) out[o++] = tmp[i];
  out[o] = 0;
  return o;
}

/*Build a JSON status object into a bounded buffer. Returns length.
Includes the database name + created flag so the dashboard can show status. */
inline ISN BuildStatusJson(CHA* out, ISN out_cap, const WebVectorDb& db,
                           const WebDbMeta& meta) {
  ISN n = 0;
  auto put = [&](const CHA* s) {
    while (*s && n < out_cap - 1) out[n++] = *s++;
  };
  put("{\"name\":\"");
  // Emit the name; the bounded copy only kept printable ASCII (no quotes/
  // backslashes/control), so it's safe to emit verbatim inside a JSON string.
  put(meta.Name());
  put("\",\"created\":");
  put(meta.created ? "true" : "false");
  put(",\"created_seq\":");
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), meta.created_seq);
    for (ISN i = 0; i < bl && n < out_cap - 1; i++) out[n++] = nb[i];
  }
  put(",\"mode\":\"");
  put(db.Mode() == VectorDbMode::Gpu ? "gpu" : "cpu");
  put("\",\"count\":");
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(db.Count()));
    for (ISN i = 0; i < bl && n < out_cap - 1; i++) out[n++] = nb[i];
  }
  put(",\"capacity\":");
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(SUBSECONDBD_WEB_CAPACITY));
    for (ISN i = 0; i < bl && n < out_cap - 1; i++) out[n++] = nb[i];
  }
  put(",\"dim\":");
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(SUBSECONDBD_WEB_DIM));
    for (ISN i = 0; i < bl && n < out_cap - 1; i++) out[n++] = nb[i];
  }
  put(",\"empty\":");
  put(db.Empty() ? "true" : "false");
  put("}");
  out[n] = 0;
  return n;
}

// Build a JSON vectors-list object into a bounded buffer. Returns length.
// Shape: {"vectors":[{"id":123,"x":[1,2,3,4]}, ...], "shown":N, "total":M}
// Caps the number of vectors rendered (max_show) so a full index doesn't blow
// the bounded buffer; "total" reports the true count.
inline ISN BuildVectorsJson(CHA* out, ISN out_cap, const WebVectorDb& db,
                            IUC max_show) {
  const IUC count = db.Count();
  const IUC dim = SUBSECONDBD_WEB_DIM;
  const IUD* ids = db.index.Ids();
  const FPC* data = db.index.Data();
  IUC shown = count < max_show ? count : max_show;
  ISN o = 0;
  auto put = [&](const CHA* s) {
    while (*s && o < out_cap - 1) out[o++] = *s++;
  };
  put("{\"vectors\":[");
  for (IUC i = 0; i < shown; i++) {
    if (i) put(",");
    put("{\"id\":");
    {
      CHA nb[24];
      ISN bl = FmtU64(nb, ISN(sizeof(nb)), ids[i]);
      for (ISN k = 0; k < bl && o < out_cap - 1; k++) out[o++] = nb[k];
    }
    put(",\"x\":[");
    for (IUC d = 0; d < dim; d++) {
      if (d) put(",");
      CHA nb[40];
      ISN bl = FmtF64(nb, ISN(sizeof(nb)), (FPD)data[i * dim + d]);
      for (ISN k = 0; k < bl && o < out_cap - 1; k++) out[o++] = nb[k];
    }
    put("]}");
  }
  put("],\"shown\":");
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(shown));
    for (ISN k = 0; k < bl && o < out_cap - 1; k++) out[o++] = nb[k];
  }
  put(",\"total\":");
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(count));
    for (ISN k = 0; k < bl && o < out_cap - 1; k++) out[o++] = nb[k];
  }
  put("}");
  out[o] = 0;
  return o;
}

// Build a JSON search-result array into a bounded buffer. Returns length.
inline ISN BuildSearchJson(CHA* out, ISN out_cap, const TVectorHit* hits,
                           IUC n) {
  ISN o = 0;
  auto put = [&](const CHA* s) {
    while (*s && o < out_cap - 1) out[o++] = *s++;
  };
  put("{\"hits\":[");
  for (IUC i = 0; i < n; i++) {
    if (i) put(",");
    put("{\"id\":");
    {
      CHA nb[24];
      ISN bl = FmtU64(nb, ISN(sizeof(nb)), hits[i].id);
      for (ISN k = 0; k < bl && o < out_cap - 1; k++) out[o++] = nb[k];
    }
    put(",\"score\":");
    {
      CHA nb[40];
      ISN bl = FmtF64(nb, ISN(sizeof(nb)), hits[i].score);
      for (ISN k = 0; k < bl && o < out_cap - 1; k++) out[o++] = nb[k];
    }
    put("}");
  }
  put("]}");
  out[o] = 0;
  return o;
}

}       //< namespace _
#endif  //< _SubsecondDbWebHPP
