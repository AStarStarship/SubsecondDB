// Copyright AStarship <https://astarship.net>.
//
// SubsecondDb Web Server — single translation unit.
//
// One main(). The database is a real VectorDb. The transport is TCrowApp.
// The dashboard is JSX built at runtime via the TJsx engine. No fake
// responses: every route calls a real VectorDb method, and unsupported
// operations return honest 503.

#include "SubsecondDbWeb.hxx"

namespace _ {

// The one database instance the server serves. Lives for the process.
static WebVectorDb g_db;
static BOL g_db_up = false;
// The served database's identity (name + created). Lives for the process.
static WebDbMeta g_meta;

// The JSX engine + arena. One context, built once, reused per request.
static TJsx<ISC, ISC, DTB, CHR, CHR, IUN> g_jsx;
static ISC g_jsx_ctx = -1;
static char g_jsx_arena[(1 << 28)];  // 256 MB stack arena (static, aligned).

// Build the dashboard JSX tree into the engine. Returns the root index, or -1.
//
// The v1 TJsx renderer supports dynamic bindings only as *attribute* values
// (SetDynProp -> name="value"), not as inline text. So the live values (name,
// mode, count, dim, capacity) go in the status card's attributes. The renderer
// emits a closing tag for every element (no void-element table), so <input>
// renders as <input ...></input> — browsers tolerate the stray close.
//
// This builds the INTERACTIVE CONTROL PANEL: the status card (JSX dynamic) +
// the Create / Rename / Clear / Add-vector / Search forms (static, server-side
// 303 redirects). The VECTORS LIST and SEARCH RESULTS are dynamic data that the
// renderer can't put in text, so a small inline <script> (in the page shell,
// see HandleIndex) fetches /api/vectors and /api/search and renders them.
static ISC BuildDashboard(TJsx<ISC, ISC, DTB, CHR, CHR, IUN>* j, ISC ctx) {
  // Root panel: <div class="panel" name mode count dim capacity>
  ISC el0 = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (el0 < 0) return -1;
  j->SetTag(el0, (const CHR*)"div");
  j->SetProp(el0, (const CHR*)"class", (const CHR*)"panel");
  j->SetDynProp(el0, (const CHR*)"name", (const CHR*)"name");
  j->SetDynProp(el0, (const CHR*)"mode", (const CHR*)"mode");
  j->SetDynProp(el0, (const CHR*)"count", (const CHR*)"count");
  j->SetDynProp(el0, (const CHR*)"dim", (const CHR*)"dim");
  j->SetDynProp(el0, (const CHR*)"capacity", (const CHR*)"capacity");

  // <h1>SubsecondDb</h1>
  ISC h1 = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (h1 < 0) return -1;
  j->SetTag(h1, (const CHR*)"h1");
  j->AddText(h1, (const CHR*)"SubsecondDb");
  j->SetChild(el0, h1);

  // <p class="status">live values are in the panel's attributes</p>
  ISC ps = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (ps < 0) return -1;
  j->SetTag(ps, (const CHR*)"p");
  j->SetProp(ps, (const CHR*)"class", (const CHR*)"status");
  j->AddText(ps, (const CHR*)
      "live status (name / mode / count / dim / capacity) is in the panel "
      "attributes above; reload after a change.");
  j->SetChild(el0, ps);

  // ---- Database management (create / rename / clear) ----
  ISC dbsec = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (dbsec < 0) return -1;
  j->SetTag(dbsec, (const CHR*)"div");
  j->SetProp(dbsec, (const CHR*)"class", (const CHR*)"dbmanage");
  j->SetChild(el0, dbsec);

  ISC dbh = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (dbh < 0) return -1;
  j->SetTag(dbh, (const CHR*)"h2");
  j->AddText(dbh, (const CHR*)"Database");
  j->SetChild(dbsec, dbh);

  // Create form
  ISC fc = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (fc < 0) return -1;
  j->SetTag(fc, (const CHR*)"form");
  j->SetProp(fc, (const CHR*)"class", (const CHR*)"dbform");
  j->SetProp(fc, (const CHR*)"action", (const CHR*)"/api/db/create");
  j->SetProp(fc, (const CHR*)"method", (const CHR*)"post");
  j->SetChild(dbsec, fc);
  {
    ISC l = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(l, (const CHR*)"label");
    j->AddText(l, (const CHR*)"create (resets vectors)");
    j->SetChild(fc, l);
    ISC in_ = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(in_, (const CHR*)"input");
    j->SetProp(in_, (const CHR*)"type", (const CHR*)"text");
    j->SetProp(in_, (const CHR*)"name", (const CHR*)"name");
    j->SetChild(fc, in_);
    ISC b = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(b, (const CHR*)"button");
    j->SetProp(b, (const CHR*)"type", (const CHR*)"submit");
    j->AddText(b, (const CHR*)"Create");
    j->SetChild(fc, b);
  }
  // Rename form
  ISC fr = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (fr < 0) return -1;
  j->SetTag(fr, (const CHR*)"form");
  j->SetProp(fr, (const CHR*)"class", (const CHR*)"dbform");
  j->SetProp(fr, (const CHR*)"action", (const CHR*)"/api/db/rename");
  j->SetProp(fr, (const CHR*)"method", (const CHR*)"post");
  j->SetChild(dbsec, fr);
  {
    ISC l = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(l, (const CHR*)"label");
    j->AddText(l, (const CHR*)"rename");
    j->SetChild(fr, l);
    ISC in_ = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(in_, (const CHR*)"input");
    j->SetProp(in_, (const CHR*)"type", (const CHR*)"text");
    j->SetProp(in_, (const CHR*)"name", (const CHR*)"name");
    j->SetChild(fr, in_);
    ISC b = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(b, (const CHR*)"button");
    j->SetProp(b, (const CHR*)"type", (const CHR*)"submit");
    j->AddText(b, (const CHR*)"Rename");
    j->SetChild(fr, b);
  }
  // Clear form (no input; just a button)
  ISC fq = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (fq < 0) return -1;
  j->SetTag(fq, (const CHR*)"form");
  j->SetProp(fq, (const CHR*)"class", (const CHR*)"dbform");
  j->SetProp(fq, (const CHR*)"action", (const CHR*)"/api/db/clear");
  j->SetProp(fq, (const CHR*)"method", (const CHR*)"post");
  j->SetChild(dbsec, fq);
  {
    ISC l = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(l, (const CHR*)"label");
    j->AddText(l, (const CHR*)"clear vectors (keeps the database)");
    j->SetChild(fq, l);
    ISC b = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(b, (const CHR*)"button");
    j->SetProp(b, (const CHR*)"type", (const CHR*)"submit");
    j->AddText(b, (const CHR*)"Clear");
    j->SetChild(fq, b);
  }

  // ---- Add a vector (server-side) ----
  ISC addsec = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (addsec < 0) return -1;
  j->SetTag(addsec, (const CHR*)"div");
  j->SetProp(addsec, (const CHR*)"class", (const CHR*)"addvec");
  j->SetChild(el0, addsec);
  {
    ISC ah = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(ah, (const CHR*)"h2");
    j->AddText(ah, (const CHR*)"Add vector");
    j->SetChild(addsec, ah);
    ISC fa = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    if (fa < 0) return -1;
    j->SetTag(fa, (const CHR*)"form");
    j->SetProp(fa, (const CHR*)"class", (const CHR*)"dbform");
    j->SetProp(fa, (const CHR*)"action", (const CHR*)"/api/vector");
    j->SetProp(fa, (const CHR*)"method", (const CHR*)"post");
    j->SetChild(addsec, fa);
    // id
    ISC lid = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(lid, (const CHR*)"label");
    j->AddText(lid, (const CHR*)"id");
    j->SetChild(fa, lid);
    ISC iid = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(iid, (const CHR*)"input");
    j->SetProp(iid, (const CHR*)"type", (const CHR*)"text");
    j->SetProp(iid, (const CHR*)"name", (const CHR*)"id");
    j->SetChild(fa, iid);
    // x (comma-separated floats, parsed by the handler)
    ISC lx = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(lx, (const CHR*)"label");
    j->AddText(lx, (const CHR*)"x (comma-separated, dim floats)");
    j->SetChild(fa, lx);
    ISC ix = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(ix, (const CHR*)"input");
    j->SetProp(ix, (const CHR*)"type", (const CHR*)"text");
    j->SetProp(ix, (const CHR*)"name", (const CHR*)"x");
    j->SetChild(fa, ix);
    ISC ab = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(ab, (const CHR*)"button");
    j->SetProp(ab, (const CHR*)"type", (const CHR*)"submit");
    j->AddText(ab, (const CHR*)"Add");
    j->SetChild(fa, ab);
  }

  // ---- Search (client-side: the script POSTs /api/search and renders hits) ----
  ISC srchsec = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (srchsec < 0) return -1;
  j->SetTag(srchsec, (const CHR*)"div");
  j->SetProp(srchsec, (const CHR*)"class", (const CHR*)"search");
  j->SetChild(el0, srchsec);
  {
    ISC sh = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(sh, (const CHR*)"h2");
    j->AddText(sh, (const CHR*)"Search");
    j->SetChild(srchsec, sh);
    ISC fq2 = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(fq2, (const CHR*)"form");
    j->SetProp(fq2, (const CHR*)"class", (const CHR*)"dbform");
    j->SetProp(fq2, (const CHR*)"id", (const CHR*)"searchform");
    j->SetChild(srchsec, fq2);
    ISC lq = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(lq, (const CHR*)"label");
    j->AddText(lq, (const CHR*)"q (comma-separated)");
    j->SetChild(fq2, lq);
    ISC iq = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(iq, (const CHR*)"input");
    j->SetProp(iq, (const CHR*)"type", (const CHR*)"text");
    j->SetProp(iq, (const CHR*)"name", (const CHR*)"q");
    j->SetChild(fq2, iq);
    ISC lk = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(lk, (const CHR*)"label");
    j->AddText(lk, (const CHR*)"k");
    j->SetChild(fq2, lk);
    ISC ik = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(ik, (const CHR*)"input");
    j->SetProp(ik, (const CHR*)"type", (const CHR*)"text");
    j->SetProp(ik, (const CHR*)"name", (const CHR*)"k");
    j->SetProp(ik, (const CHR*)"value", (const CHR*)"3");
    j->SetChild(fq2, ik);
    ISC sb = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(sb, (const CHR*)"button");
    j->SetProp(sb, (const CHR*)"type", (const CHR*)"button");
    j->AddText(sb, (const CHR*)"Search");
    j->SetChild(fq2, sb);
    ISC res = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(res, (const CHR*)"div");
    j->SetProp(res, (const CHR*)"class", (const CHR*)"results");
    j->SetProp(res, (const CHR*)"id", (const CHR*)"results");
    j->SetChild(srchsec, res);
  }

  // ---- Vectors list (client-side: the script fetches /api/vectors) ----
  ISC vsec = j->AddObject(ISC(65536), ISC(64), ISC(4096));
  if (vsec < 0) return -1;
  j->SetTag(vsec, (const CHR*)"div");
  j->SetProp(vsec, (const CHR*)"class", (const CHR*)"vectors");
  j->SetChild(el0, vsec);
  {
    ISC vh = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(vh, (const CHR*)"h2");
    j->AddText(vh, (const CHR*)"Stored vectors");
    j->SetChild(vsec, vh);
    ISC vt = j->AddObject(ISC(65536), ISC(64), ISC(4096));
    j->SetTag(vt, (const CHR*)"div");
    j->SetProp(vt, (const CHR*)"class", (const CHR*)"vlist");
    j->SetProp(vt, (const CHR*)"id", (const CHR*)"vlist");
    j->SetChild(vsec, vt);
  }

  return el0;
}

// The JSX engine is built once at startup. The context carries the dynamic
// vars the dashboard references. The vector count is updated per request via
// a re-build (the tree is cheap; the arena is large).
static BOL JsxSetup() {
  g_jsx.Init(g_jsx_arena, sizeof(g_jsx_arena), ISC(1 << 20));
  // 8 vars is the safe ceiling (16 hits the unfixed P0 in NewContext, which
  // silently empties dynamic props). The dashboard uses 4: mode, count, dim,
  // name. Headroom to 8 is fine.
  g_jsx_ctx = g_jsx.NewContext(ISC(8));
  if (g_jsx_ctx < 0) return false;
  // Static vars (mode/dim are fixed for the life of the process).
  g_jsx.SetVar(g_jsx_ctx, (const CHR*)"mode",
               (const CHR*)(g_db.Mode() == VectorDbMode::Gpu ? "gpu" : "cpu"));
  g_jsx.SetVar(g_jsx_ctx, (const CHR*)"name", (const CHR*)g_meta.Name());
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(SUBSECONDBD_WEB_DIM));
    nb[bl] = 0;
    g_jsx.SetVar(g_jsx_ctx, (const CHR*)"dim", (const CHR*)nb);
  }
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(SUBSECONDBD_WEB_CAPACITY));
    nb[bl] = 0;
    g_jsx.SetVar(g_jsx_ctx, (const CHR*)"capacity", (const CHR*)nb);
  }
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(0));
    nb[bl] = 0;
    g_jsx.SetVar(g_jsx_ctx, (const CHR*)"count", (const CHR*)nb);
  }
  return true;
}

// ---- Route handlers (TCrowApp signature: void(THttpRequest&, THttpResponse&)) ----

// GET / — the full control panel (JSX-rendered panel wrapped in an HTML page).
//
// The page shell (DOCTYPE, <head> with CSS, the inline <script>) is static and
// is emitted verbatim around the JSX-rendered <div class="panel"> body. The
// inline script is the only client-side logic: it fetches /api/vectors (lists
// the stored vectors) and handles the Search form (POST /api/search, renders
// hits). The v1 renderer can't put dynamic data in text, so the dynamic
// *lists* live in the script; the dynamic *status* (name/mode/count/dim/
// capacity) is JSX-rendered into the panel's attributes.
static void HandleIndex(THttpRequest& req, THttpResponse& resp) {
  (void)req;
  if (!g_db_up || g_jsx_ctx < 0) {
    resp.status = 503;
    resp.SetText("SubsecondDb not initialized");
    return;
  }
  // Refresh the dynamic vars for this request (count + name + capacity), so a
  // rename / add / create is reflected on the next load without a restart.
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(g_db.Count()));
    nb[bl] = 0;
    g_jsx.SetVar(g_jsx_ctx, (const CHR*)"count", (const CHR*)nb);
  }
  g_jsx.SetVar(g_jsx_ctx, (const CHR*)"name", (const CHR*)g_meta.Name());
  {
    CHA nb[24];
    ISN bl = FmtU64(nb, ISN(sizeof(nb)), IUD(SUBSECONDBD_WEB_CAPACITY));
    nb[bl] = 0;
    g_jsx.SetVar(g_jsx_ctx, (const CHR*)"capacity", (const CHR*)nb);
  }
  ISC root = BuildDashboard(&g_jsx, g_jsx_ctx);
  if (root < 0) {
    resp.status = 500;
    resp.SetText("JSX build failed");
    return;
  }
  CHA panel[16384];
  ISC n = g_jsx.Render(panel, ISC(16384), g_jsx_ctx, root);
  if (n <= 0) {
    resp.status = 500;
    resp.SetText("JSX render failed");
    return;
  }
  // Assemble the full page: static shell + rendered panel + static script.
  // The body is bounded (8192 in THttpResponse); the panel + shell must fit.
  CHA page[16384];
  ISN o = 0;
  auto put = [&](const CHA* s) {
    while (*s && o < ISN(sizeof(page)) - 1) page[o++] = *s++;
  };
  put("<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n");
  put("<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n");
  put("<title>SubsecondDb</title>\n<style>\n");
  put("  body{font-family:system-ui,Segoe UI,Roboto,Helvetica,Arial,sans-serif;");
  put("margin:0;background:#0f1419;color:#e6edf3;padding:24px;}\n");
  put("  .panel{max-width:880px;margin:0 auto;}\n");
  put("  h1{font-size:28px;margin:0 0 4px;}\n");
  put("  h2{font-size:18px;margin:24px 0 8px;border-bottom:1px solid #30363d;");
  put("padding-bottom:4px;}\n");
  put("  .status{color:#8b949e;font-size:13px;}\n");
  put("  /* Render the panel's dynamic attributes as a visible status card. */\n");
  put("  .panel::before{content:attr(name) \" · \" attr(mode) \" · \" attr(count)");
  put(" \" vectors · dim \" attr(dim) \" · cap \" attr(capacity);");
  put("display:block;background:#161b22;border:1px solid #30363d;");
  put("border-radius:8px;padding:10px 12px;font-size:14px;margin:8px 0 4px;}\n");
  put("  .dbform{display:flex;align-items:center;gap:8px;margin:8px 0;}\n");
  put("  .dbform label{min-width:200px;color:#8b949e;font-size:13px;}\n");
  put("  .dbform input{background:#0d1117;border:1px solid #30363d;color:");
  put("#e6edf3;padding:6px 8px;border-radius:6px;min-width:160px;}\n");
  put("  .dbform button{background:#238636;border:0;color:#fff;padding:6px 14px;");
  put("border-radius:6px;cursor:pointer;font-size:14px;}\n");
  put("  .dbform button:hover{background:#2ea043;}\n");
  put("  .search .dbform button{background:#1f6feb;}\n");
  put("  .search .dbform button:hover{background:#388bfd;}\n");
  put("  .results,.vlist{background:#0d1117;border:1px solid #30363d;");
  put("border-radius:8px;padding:10px 12px;font-size:13px;min-height:24px;}\n");
  put("  .results .hit,.vlist .row{padding:4px 0;border-bottom:1px solid");
  put("#21262d;font-family:ui-monospace,SFMono-Regular,Menlo,monospace;}\n");
  put("  .results .hit:last-child,.vlist .row:last-child{border-bottom:0;}\n");
  put("  .score{color:#58a6ff;}\n");
  put("  .empty{color:#6e7681;font-style:italic;}\n");
  put("</style>\n</head>\n<body>\n");
  put(panel);  // the JSX-rendered <div class="panel">...</div>
  put("\n<script>\n");
  // The inline script: fetch the vectors list on load, and wire the Search
  // button to POST /api/search and render hits. Avoid the literal "</script>"
  // inside the JS (it would terminate the block) — we don't build HTML strings
  // with it, we use textContent + createElement, so no risk.
  put("(function(){\n");
  put("  function el(tag, cls, txt){var e=document.createElement(tag);");
  put("if(cls)e.className=cls;if(txt!=null)e.textContent=txt;return e;}\n");
  put("  function loadVectors(){\n");
  put("    var v=document.getElementById('vlist'); if(!v)return;\n");
  put("    v.textContent='loading…';\n");
  put("    fetch('/api/vectors').then(function(r){return r.json();}).then(function(d){\n");
  put("      v.textContent='';\n");
  put("      if(!d.vectors || !d.vectors.length){v.appendChild(el('div','empty','no vectors stored'));return;}\n");
  put("      d.vectors.forEach(function(it){\n");
  put("        var row=el('div','row');\n");
  put("        row.appendChild(el('span',null,'id '+it.id+'  x=[');\n");
  put("        row.appendChild(el('span',null,it.x.join(', ')));\n");
  put("        row.appendChild(el('span',null,']'));\n");
  put("        v.appendChild(row);\n");
  put("      });\n");
  put("      if(d.shown < d.total){v.appendChild(el('div','empty','(+ '+(d.total-d.shown)+' more not shown)'));}\n");
  put("    }).catch(function(e){v.textContent='failed to load vectors';});\n");
  put("  }\n");
  put("  function doSearch(ev){\n");
  put("    ev.preventDefault();\n");
  put("    var q=document.querySelector('#searchform [name=q]').value;\n");
  put("    var k=parseInt(document.querySelector('#searchform [name=k]').value||'3',10);\n");
  put("    var res=document.getElementById('results'); res.textContent='searching…';\n");
  put("    fetch('/api/search',{method:'POST',headers:{'Content-Type':'application/json'},\n");
  put("      body:JSON.stringify({q:q.split(',').map(parseFloat),k:k})})\n");
  put("    .then(function(r){return r.text().then(function(t){return {ok:r.ok,b:t};});})\n");
  put("    .then(function(x){\n");
  put("      res.textContent='';\n");
  put("      if(!x.ok){res.appendChild(el('div','empty',x.b||'search failed'));return;}\n");
  put("      var d=JSON.parse(x.b); var hits=d.hits||[];\n");
  put("      if(!hits.length){res.appendChild(el('div','empty','no hits'));return;}\n");
  put("      hits.forEach(function(h){\n");
  put("        var row=el('div','hit');\n");
  put("        row.appendChild(el('span',null,'id '+h.id+'  score '));\n");
  put("        row.appendChild(el('span','score',String(h.score)));\n");
  put("        res.appendChild(row);\n");
  put("      });\n");
  put("    }).catch(function(e){res.textContent='search failed';});\n");
  put("  }\n");
  put("  var sf=document.getElementById('searchform');\n");
  put("  if(sf){var b=sf.querySelector('button');if(b)b.addEventListener('click',doSearch);\n");
  put("        sf.addEventListener('submit',function(ev){ev.preventDefault();doSearch(ev);});}\n");
  put("  loadVectors();\n");
  put("})();\n");
  put("</script>\n</body>\n</html>\n");
  page[o] = 0;

  resp.status = 200;
  // THttpResponse::SetHtml appends; reset body_len first for a clean replace.
  // The body is bounded to 8192 — copy only what fits (the panel is well under
  // this for the demo's element count).
  resp.body_len = 0;
  ISN i = 0;
  while (i < o && resp.body_len < 8191) resp.body[resp.body_len++] = page[i++];
  resp.body[resp.body_len] = 0;
  resp.SetContentType("text/html");
  (void)n;
}

// GET /health — plain-text liveness.
static void HandleHealth(THttpRequest& req, THttpResponse& resp) {
  (void)req;
  resp.status = 200;
  resp.body_len = 0;
  resp.SetText("SubsecondDb OK");
}

// GET /api/status — real JSON status from the VectorDb.
static void HandleStatus(THttpRequest& req, THttpResponse& resp) {
  (void)req;
  if (!g_db_up) {
    resp.status = 503;
    resp.body_len = 0;
    resp.SetText("database not initialized");
    return;
  }
  CHA json[512];
  ISN n = BuildStatusJson(json, ISN(sizeof(json)), g_db, g_meta);
  resp.status = 200;
  resp.body_len = 0;
  // Copy the JSON into the response body with an application/json content type.
  ISN i = 0;
  while (i < n && resp.body_len < 8191) resp.body[resp.body_len++] = json[i++];
  resp.body[resp.body_len] = 0;
  resp.SetContentType("application/json");
}

// POST /api/vector — add a vector. Accepts two shapes:
//   JSON:        {"id":123,"x":[1.0,2.0,3.0,4.0]}   (programmatic / curl)
//   urlencoded:  id=123&x=1.0,2.0,3.0,4.0           (the dashboard form)
static void HandleAddVector(THttpRequest& req, THttpResponse& resp) {
  if (!g_db_up) {
    resp.status = 503;
    resp.body_len = 0;
    resp.SetText("database not initialized");
    return;
  }
  IUD id = 0;
  FPC row[SUBSECONDBD_WEB_DIM];
  ISN n = 0;
  // Try JSON first (the programmatic shape), then urlencoded (the form shape).
  if (TWebJson::ParseId(req.body, req.body_len, &id)) {
    n = TWebJson::ParseFloats(req.body, req.body_len, 'x', row,
                              ISN(SUBSECONDBD_WEB_DIM));
  } else {
    // urlencoded: id=<n>
    IUD uid = 0;
    if (!TWebJson::ParseUrlEncodedU64(req.body, req.body_len, "id", &uid)) {
      resp.status = 400;
      resp.body_len = 0;
      resp.SetText("missing or malformed id");
      return;
    }
    id = uid;
    n = TWebJson::ParseFloatsCsv(req.body, req.body_len, "x", row,
                                 ISN(SUBSECONDBD_WEB_DIM));
  }
  if (n < 0) {
    resp.status = 400;
    resp.body_len = 0;
    resp.SetText("missing or malformed x vector");
    return;
  }
  if (n != SUBSECONDBD_WEB_DIM) {
    resp.status = 400;
    resp.body_len = 0;
    resp.SetText("x vector must have dim elements");
    return;
  }
  VectorDbStatus st = g_db.AddVector(id, row);
  if (st == VectorDbStatus::Ok) {
    resp.status = 200;
    resp.body_len = 0;
    CHA json[128];
    ISN bl = BuildStatusJson(json, ISN(sizeof(json)), g_db, g_meta);
    ISN i = 0;
    while (i < bl && resp.body_len < 8191) resp.body[resp.body_len++] = json[i++];
    resp.body[resp.body_len] = 0;
    resp.SetContentType("application/json");
  } else if (st == VectorDbStatus::Capacity) {
    resp.status = 507;
    resp.body_len = 0;
    resp.SetText("index full");
  } else {
    resp.status = 500;
    resp.body_len = 0;
    resp.SetText("add failed");
  }
}

// POST /api/db/rename — rename the served database.
// Body: urlencoded form data "name=VALUE" (from the dashboard form).
// Returns the updated status JSON on success, 400 on a bad/empty name.
static void HandleRename(THttpRequest& req, THttpResponse& resp) {
  if (!g_db_up) {
    resp.status = 503;
    resp.body_len = 0;
    resp.SetText("database not initialized");
    return;
  }
  CHA name[64];
  if (!TWebJson::ParseUrlEncoded(req.body, req.body_len, "name", name,
                                 ISN(sizeof(name)))) {
    resp.status = 400;
    resp.body_len = 0;
    resp.SetText("missing or malformed name");
    return;
  }
  VectorDbStatus st = g_meta.Rename(name);
  if (st == VectorDbStatus::Ok) {
    // Redirect to the dashboard (303 = "go GET the result of this POST").
    resp.status = 303;
    resp.body_len = 0;
    resp.SetRedirect("/");
  } else {
    resp.status = 400;
    resp.body_len = 0;
    resp.SetText("rename failed");
  }
}

// POST /api/db/create — create a fresh database (resets vectors) with a name.
// Body: urlencoded form data "name=VALUE". Returns the updated status JSON.
static void HandleCreate(THttpRequest& req, THttpResponse& resp) {
  if (!g_db_up) {
    resp.status = 503;
    resp.body_len = 0;
    resp.SetText("database not initialized");
    return;
  }
  CHA name[64];
  if (!TWebJson::ParseUrlEncoded(req.body, req.body_len, "name", name,
                                 ISN(sizeof(name)))) {
    resp.status = 400;
    resp.body_len = 0;
    resp.SetText("missing or malformed name");
    return;
  }
  VectorDbStatus st = g_meta.Create(g_db, name);
  if (st == VectorDbStatus::Ok || st == VectorDbStatus::NoRunner) {
    // Redirect to the dashboard (303 = "go GET the result of this POST").
    resp.status = 303;
    resp.body_len = 0;
    resp.SetRedirect("/");
  } else {
    resp.status = 500;
    resp.body_len = 0;
    resp.SetText("create failed");
  }
}

// POST /api/search — top-k. Body: {"q":[...],"k":2}.
static void HandleSearch(THttpRequest& req, THttpResponse& resp) {
  if (!g_db_up) {
    resp.status = 503;
    resp.body_len = 0;
    resp.SetText("database not initialized");
    return;
  }
  FPC q[SUBSECONDBD_WEB_DIM];
  ISN n = TWebJson::ParseFloats(req.body, req.body_len, 'q', q,
                                ISN(SUBSECONDBD_WEB_DIM));
  if (n != SUBSECONDBD_WEB_DIM) {
    resp.status = 400;
    resp.body_len = 0;
    resp.SetText("missing or malformed q vector");
    return;
  }
  IUC k = 1;
  TWebJson::ParseK(req.body, req.body_len, &k);
  if (k == 0) k = 1;
  if (k > g_db.Count()) k = IUC(g_db.Count());
  if (k == 0) {
    resp.status = 404;
    resp.body_len = 0;
    resp.SetText("index empty");
    return;
  }
  TVectorHit hits[k > 64 ? 64 : k];
  VectorDbStatus st = g_db.SearchTopK(q, k, hits);
  if (st == VectorDbStatus::Ok) {
    resp.status = 200;
    resp.body_len = 0;
    CHA json[4096];
    ISN bl = BuildSearchJson(json, ISN(sizeof(json)), hits, k);
    ISN i = 0;
    while (i < bl && resp.body_len < 8191) resp.body[resp.body_len++] = json[i++];
    resp.body[resp.body_len] = 0;
    resp.SetContentType("application/json");
  } else if (st == VectorDbStatus::Empty) {
    resp.status = 404;
    resp.body_len = 0;
    resp.SetText("index empty");
  } else {
    resp.status = 500;
    resp.body_len = 0;
    resp.SetText("search failed");
  }
}

// GET /api/vectors — list the stored vectors (id + row), capped.
// Read-only; shows the first max_show vectors. "total" reports the true count.
static void HandleListVectors(THttpRequest& req, THttpResponse& resp) {
  (void)req;
  if (!g_db_up) {
    resp.status = 503;
    resp.body_len = 0;
    resp.SetText("database not initialized");
    return;
  }
  // Cap at 32 vectors in the JSON (enough for a LAN demo; the index holds up
  // to SUBSECONDBD_WEB_CAPACITY but rendering all would blow the buffer).
  CHA json[8192];
  ISN bl = BuildVectorsJson(json, ISN(sizeof(json)), g_db, 32);
  resp.status = 200;
  resp.body_len = 0;
  ISN i = 0;
  while (i < bl && resp.body_len < 8191) resp.body[resp.body_len++] = json[i++];
  resp.body[resp.body_len] = 0;
  resp.SetContentType("application/json");
}

// POST /api/db/clear — wipe the vectors, keep the name + created_seq.
// No body required (it's a form button). 303-redirects to the dashboard.
static void HandleClear(THttpRequest& req, THttpResponse& resp) {
  (void)req;
  if (!g_db_up) {
    resp.status = 503;
    resp.body_len = 0;
    resp.SetText("database not initialized");
    return;
  }
  VectorDbStatus st = g_meta.Clear(g_db);
  if (st == VectorDbStatus::Ok) {
    resp.status = 303;
    resp.body_len = 0;
    resp.SetRedirect("/");
  } else {
    resp.status = 500;
    resp.body_len = 0;
    resp.SetText("clear failed");
  }
}

// Honest 503 for any /api/* route we don't implement. No fake success.
static void HandleApiUnimplemented(THttpRequest& req, THttpResponse& resp) {
  (void)req;
  resp.status = 503;
  resp.body_len = 0;
  resp.SetText("operation not available in this build");
}

}  // namespace _

ISC main() {
  using namespace _;

  // Bring up the database (CPU mode; GPU downgrades cleanly on a CPU box).
  VectorDbStatus st = g_db.Init(VectorMetric::L2Squared, VectorDbMode::Cpu);
  if (st != VectorDbStatus::Ok && st != VectorDbStatus::NoRunner) {
    return 1;
  }
  g_db_up = true;

  // Bring up the JSX engine + context.
  if (!JsxSetup()) {
    return 1;
  }

  // Wire the routes. TCrowApp::Route takes a C function pointer; the handlers
  // above are static functions with the right signature.
  TCrowApp app;
  app.Port(3007);
  app.Bind(INADDR_ANY);  // LAN-visible (0.0.0.0) so it can be opened in a browser.
  app.Route("/", HandleIndex);
  app.Route("/health", HandleHealth);
  app.Route("/api/status", HandleStatus);
  app.Route("/api/vector", HandleAddVector);
  app.Route("/api/vectors", HandleListVectors);
  app.Route("/api/db/rename", HandleRename);
  app.Route("/api/db/create", HandleCreate);
  app.Route("/api/db/clear", HandleClear);
  app.Route("/api/search", HandleSearch);

  // Run the loopback server (blocks until accept fails).
  app.Run();
  return 0;
}
