// ThreadWarden dashboard: a viewer for real QNX runs. Every number comes from data/index.json
// (host-verified) or from the run JSONL files. Nothing here is hardcoded.
"use strict";

const $ = (id) => document.getElementById(id);
const css = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
const C = {};
const MODES = ["baseline", "uncontained", "warden", "sporadic_static", "naive_demote"];

const state = { index: null, cache: new Map(), sel: null, lanes: [], t: 0, playing: false, local: null };

function colors() {
  for (const k of ["bg", "surface", "line", "text", "muted", "nominal", "rogue", "miss", "contained"]) C[k] = css("--" + k);
}

const ms = (ns, d = 2) => (ns / 1e6).toFixed(d);
const pct = (x, d = 1) => (x * 100).toFixed(d) + "%";
const fmtSigned = (v, d = 3) => (v >= 0 ? "+" : "") + v.toFixed(d);
function el(tag, attrs = {}, ...kids) {
  const e = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === "class") e.className = v; else if (k === "text") e.textContent = v; else e.setAttribute(k, v);
  }
  for (const k of kids) e.append(k);
  return e;
}

// ---------- data loading ----------
async function loadIndex() {
  let res;
  try {
    res = await fetch("data/index.json", { cache: "no-cache" });
    if (!res.ok) throw new Error(res.status + " " + res.statusText);
  } catch (e) {
    return emptyState(`Could not load data/index.json (${e.message}).`);
  }
  state.index = await res.json();
  if (!state.index.runs.length) return emptyState("data/index.json lists no runs.");
}

function emptyState(msg) {
  $("main").replaceChildren(el("div", { class: "empty" },
    el("p", { text: msg }),
    el("p", { class: "mono", text: "Generate runs on a QNX 8.0 target with scripts/run_suite.sh, verify them with python tools/import_runs.py, then copy data/runs/* to dashboard/data/." })));
  $("targetBadge").textContent = "no data";
  return false;
}

function parseJsonl(text) {
  const events = [];
  for (const line of text.split("\n")) if (line.trim()) events.push(JSON.parse(line));
  return events;
}

function derive(events, meta) {
  const by = (n) => events.filter((e) => e.event === n);
  const started = events.find((e) => e.event === "run_started");
  const cycles = by("cycle").sort((a, b) => a.release_ns - b.release_ns);
  const last = events[events.length - 1];
  return {
    meta, events, started, cfg: started ? started.config : null, info: started ? started.target_info : null,
    cycles, bug: by("bug_injected")[0], detect: by("runaway_detected")[0],
    applied: by("containment_applied")[0], failed: by("containment_failed")[0],
    completed: last && last.event === "run_completed" ? last : null,
  };
}

async function getRun(meta) {
  if (state.cache.has(meta.file)) return state.cache.get(meta.file);
  const res = await fetch("data/" + meta.file);
  if (!res.ok) throw new Error(`data/${meta.file}: ${res.status}`);
  const run = derive(parseJsonl(await res.text()), meta);
  state.cache.set(meta.file, run);
  return run;
}

// ---------- picker and pairing ----------
const repOf = (id) => (id.match(/_r(\d+)$/) || [])[1];
const suiteOf = (id) => id.split("_")[0];

function buildPicker() {
  const sel = $("runSelect");
  sel.replaceChildren();
  for (const mode of MODES) {
    const runs = state.index.runs.filter((r) => r.mode === mode);
    if (!runs.length) continue;
    const g = el("optgroup", { label: mode });
    for (const r of runs) {
      const flag = r.verified ? "" : r.status === "incomplete" ? "  [run incomplete]" : `  [${r.status}]`;
      g.append(el("option", { value: r.file, text: `${mode} r${repOf(r.run_id) || "?"}  ${r.run_id}${flag}` }));
    }
    sel.append(g);
  }
  const bad = state.index.runs.filter((r) => !MODES.includes(r.mode));
  if (bad.length) {
    const g = el("optgroup", { label: "invalid" });
    for (const r of bad) g.append(el("option", { value: r.file, text: `${r.run_id}  [invalid]` }));
    sel.append(g);
  }
  const def = state.index.runs.find((r) => r.mode === "warden" && r.verified) || state.index.runs[0];
  sel.value = def.file;
  sel.addEventListener("change", () => select(state.index.runs.find((r) => r.file === sel.value)));
}

function pairFor(meta, mode) {
  const runs = state.index.runs.filter((r) => r.mode === mode && r.verified);
  return runs.find((r) => suiteOf(r.run_id) === suiteOf(meta.run_id) && repOf(r.run_id) === repOf(meta.run_id)) || runs[0];
}

let selectSeq = 0;
async function select(meta) {
  const seq = ++selectSeq;
  try {
    await loadSelection(meta, seq);
  } catch (e) {
    if (seq !== selectSeq) return;
    if (!state.sel) throw e;
    showBanner(`Could not load ${meta.file}: ${e.message}. Still showing ${state.sel.meta.run_id}.`);
    if (!state.local) $("runSelect").value = state.sel.meta.file;
  }
}

async function loadSelection(meta, seq) {
  const run = await getRun(meta);
  if (!run.cfg) throw new Error("no valid run_started event");
  const lanes = [];
  for (const mode of ["uncontained", "warden"]) {
    const m = meta.mode === mode ? meta : pairFor(meta, mode);
    if (m) lanes.push(await getRun(m));
  }
  if (!["uncontained", "warden"].includes(meta.mode)) lanes.push(run);
  if (seq !== selectSeq) return; // a newer selection won
  state.local = null;
  state.sel = run;
  state.lanes = lanes;
  renderAll();
}

// ---------- header, banners ----------
function showBanner(msg) {
  $("banner").hidden = !msg;
  $("banner").textContent = msg;
}

function renderHeader() {
  const r = state.sel;
  const i = r.info || {};
  $("targetBadge").textContent = `${i.sysname || "?"} ${i.release || "?"} · ${i.virtualized || "unlabeled"} · ${i.num_cpu || "?"} CPU · virtualized timing`;
  $("tlMode").textContent = r.meta.mode + " · " + r.meta.run_id;
  if (state.local) {
    $("runSha").textContent = "sha256 " + state.local.sha.slice(0, 12);
    $("rawLink").hidden = true;
  } else {
    $("runSha").textContent = "sha256 " + r.meta.sha256.slice(0, 12);
    $("rawLink").hidden = false;
    $("rawLink").href = "data/" + r.meta.file;
  }
  const msgs = [];
  if (state.local) msgs.push("Local file: shown as recorded, not host-verified.");
  if (!r.completed) msgs.push("Run incomplete: no run_completed event. Never averaged in.");
  if (r.meta.status === "mismatch") msgs.push("Mismatch: host recomputation disagrees with the on-target summary: " + r.meta.problems.slice(0, 3).join("; "));
  if (r.meta.status === "invalid") msgs.push("Invalid file: " + r.meta.problems.slice(0, 3).join("; "));
  showBanner(msgs.join("  "));
}

// ---------- canvas helpers ----------
function setupCanvas(cv) {
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth, h = cv.clientHeight;
  if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(h * dpr)) {
    cv.width = Math.round(w * dpr);
    cv.height = Math.round(h * dpr);
  }
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  return { g, w, h };
}

function containedVerified(run) {
  const hs = run.meta && run.meta.host_summary;
  const pc = hs && hs.controller.post_containment;
  return !!(run.meta && run.meta.verified && pc && pc.releases > 0 && pc.misses === 0);
}

// ---------- timeline ----------
function drawTimeline() {
  const r = state.sel;
  const { g, w, h } = setupCanvas($("timeline"));
  if (!r.cfg) return;
  const P = r.cfg.period_ns, D = r.cfg.deadline_ns;
  const T = r.cfg.duration_ns + 100e6;
  const L = 38, R = 8, Tp = 22, B = 22;
  const yMax = 15e6;
  const X = (t) => L + (t / T) * (w - L - R);
  const Y = (v) => Tp + (1 - Math.min(v, yMax) / yMax) * (h - Tp - B);
  const bw = Math.max(1, ((w - L - R) * P) / T - 0.4);

  g.font = "11px " + css("--mono");
  g.fillStyle = C.muted;
  g.strokeStyle = C.line;
  g.lineWidth = 1;
  for (let v = 0; v <= 15; v += 5) {
    g.beginPath(); g.moveTo(L, Y(v * 1e6)); g.lineTo(w - R, Y(v * 1e6)); g.stroke();
    g.fillText(v + "ms", 2, Y(v * 1e6) + 4);
  }
  for (let s = 0; s * 1e9 <= T; s++) g.fillText(s + "s", X(s * 1e9) - 6, h - 6);

  if (r.bug) { g.fillStyle = "rgba(232,163,61,0.08)"; g.fillRect(X(r.bug.t_ns), Tp, w - R - X(r.bug.t_ns), h - Tp - B); }

  for (const c of r.cycles) {
    for (let j = c.missed_releases; j >= 1; j--) {
      g.fillStyle = C.miss;
      g.fillRect(X(c.release_ns - j * P), Tp, bw, h - Tp - B);
    }
    const resp = c.end_ns - c.release_ns;
    g.fillStyle = c.deadline_miss ? C.miss : C.nominal;
    g.fillRect(X(c.release_ns), Y(resp), bw, Y(0) - Y(resp));
  }

  g.setLineDash([4, 4]);
  g.strokeStyle = C.text;
  g.beginPath(); g.moveTo(L, Y(D)); g.lineTo(w - R, Y(D)); g.stroke();
  g.setLineDash([]);
  g.fillStyle = C.text;
  g.fillText("deadline", w - R - 56, Y(D) - 4);

  const marker = (t, color, label, row) => {
    g.strokeStyle = color; g.lineWidth = 2;
    g.beginPath(); g.moveTo(X(t), Tp - 4); g.lineTo(X(t), h - B); g.stroke();
    g.lineWidth = 1;
    g.fillStyle = color;
    const tx = Math.min(X(t) + 4, w - R - g.measureText(label).width);
    g.fillText(label, tx, 10 + row * 12);
  };
  if (r.bug) marker(r.bug.t_ns, C.rogue, "bug injected", 0);
  if (r.applied) {
    const ok = containedVerified(r);
    marker(r.applied.t_ns, ok ? C.contained : state.local ? C.text : C.miss,
      `contained ${ms(r.applied.containment_latency_ns, 1)} ms after injection` + (ok || state.local ? "" : " (misses after)"), 1);
    // At full-run scale these misses sit behind the two markers, so say how many there were.
    const c = r.meta.host_summary && r.meta.host_summary.controller;
    if (c && c.post_injection && c.post_containment) {
      const n = c.post_injection.misses - c.post_containment.misses;
      if (n > 0) {
        g.fillStyle = C.miss;
        const label = `${n} missed before containment`;
        g.fillText(label, Math.min(X(r.applied.t_ns) + 6, w - R - g.measureText(label).width), Tp + 14);
      }
    }
  } else if (r.detect) {
    marker(r.detect.t_ns, C.rogue, `runaway detected +${ms(r.detect.detection_latency_ns, 1)} ms, not contained`, 1);
  }

  const cx = X(Math.min(state.t * 1e6, T));
  g.strokeStyle = C.text; g.globalAlpha = 0.5;
  g.beginPath(); g.moveTo(cx, Tp); g.lineTo(cx, h - B); g.stroke();
  g.globalAlpha = 1;
}

// ---------- robot replay ----------
function robotAt(run, tNs) {
  const cfg = run.cfg;
  let c = null;
  for (const k of run.cycles) { if (k.start_ns <= tNs) c = k; else break; }
  if (!c) return { x: cfg.cruise_mps * Math.max(0, tNs) / 1e9, v: cfg.cruise_mps, brake: false };
  // zero-order hold from the last recorded controller execution, same model as on target
  const dt = Math.max(0, (tNs - c.start_ns) / 1e9), a = cfg.brake_mps2;
  if (c.brake) {
    const ts = c.robot_v_mps / a;
    if (dt >= ts) return { x: c.robot_x_m + (c.robot_v_mps ** 2) / (2 * a), v: 0, brake: true };
    return { x: c.robot_x_m + c.robot_v_mps * dt - 0.5 * a * dt * dt, v: c.robot_v_mps - a * dt, brake: true };
  }
  return { x: c.robot_x_m + c.robot_v_mps * dt, v: c.robot_v_mps, brake: false };
}

function buildLanes() {
  const box = $("lanes");
  box.replaceChildren();
  for (const run of state.lanes) {
    const hs = run.meta.host_summary;
    const robot = hs ? hs.robot : null;
    const foot = el("div", { class: "lane-foot" });
    if (robot && robot.braked) {
      foot.textContent = `final x ${robot.final_x_m.toFixed(3)} m · overshoot ${fmtSigned(robot.overshoot_m)} m`;
      foot.className = "lane-foot " + (robot.overshoot_m > 0 ? "c-miss" : "c-nominal");
    } else if (robot) {
      foot.textContent = "never braked"; foot.className = "lane-foot c-miss";
    } else {
      foot.textContent = "unverified local run"; foot.className = "lane-foot muted";
    }
    const cv = el("canvas");
    box.append(el("div", { class: "lane" },
      el("div", { class: "lane-head" }, el("span", { class: "mono", text: run.meta.mode }), el("span", { class: "mono muted", text: run.meta.run_id })),
      cv, foot));
    run._cv = cv;
  }
}

function drawLanes() {
  const tNs = state.t * 1e6;
  let xMax = 10;
  for (const run of state.lanes) {
    const r = run.meta.host_summary && run.meta.host_summary.robot;
    if (r && r.final_x_m) xMax = Math.max(xMax, r.final_x_m + 1);
    if (run.cfg) xMax = Math.max(xMax, run.cfg.stop_line_m + 1.5);
  }
  for (const run of state.lanes) {
    if (!run._cv) continue;
    const { g, w, h } = setupCanvas(run._cv);
    const X = (x) => 10 + (x / xMax) * (w - 20);
    g.fillStyle = C.line;
    g.fillRect(10, h / 2 + 14, w - 20, 1);
    g.font = "10px " + css("--mono");
    g.fillStyle = C.muted;
    for (let m = 0; m <= xMax; m += 2) { g.fillRect(X(m), h / 2 + 12, 1, 5); g.fillText(m + "m", X(m) - 6, h - 4); }
    const line = run.cfg.stop_line_m;
    g.fillStyle = C.text;
    g.fillRect(X(line) - 1, 8, 2, h - 26);
    g.fillText(`stop line ${line.toFixed(2)} m`, Math.min(X(line) + 4, w - 100), 14);

    const st = robotAt(run, Math.min(tNs, run.cfg.duration_ns + 2e9));
    const past = st.x > line;
    const rx = X(st.x);
    g.fillStyle = past ? C.miss : C.nominal;
    g.fillRect(rx - 14, h / 2 - 6, 14, 16);
    g.fillStyle = C.bg;
    g.fillRect(rx - 3, h / 2 - 3, 2, 10);
    g.font = "10px " + css("--mono");
    g.fillStyle = st.brake ? C.text : C.muted;
    g.fillText(st.brake ? "BRAKE" : "cruise", Math.max(4, rx - 40), h / 2 - 10);
  }
  $("replayClock").textContent = `t = ${(state.t / 1000).toFixed(3)} s`;
}

function setT(t) {
  state.t = t;
  $("scrub").value = String(Math.round(t));
  drawTimeline();
  drawLanes();
}

let lastFrame = 0;
function frame(now) {
  if (!state.playing) return;
  if (lastFrame) state.t += now - lastFrame;
  lastFrame = now;
  const max = Number($("scrub").max);
  if (state.t >= max) { state.t = max; togglePlay(false); }
  setT(state.t);
  if (state.playing) requestAnimationFrame(frame);
}
function togglePlay(on = !state.playing) {
  state.playing = on;
  $("playBtn").textContent = on ? "Pause" : "Play";
  if (on) {
    if (state.t >= Number($("scrub").max)) state.t = 0;
    lastFrame = 0;
    requestAnimationFrame(frame);
  }
}

// ---------- proof strip ----------
function renderProof() {
  const box = $("proof");
  box.replaceChildren();
  const bm = state.index ? state.index.by_mode : {};
  const U = bm.uncontained, W = bm.warden, B = bm.baseline, N = bm.naive_demote;
  const stat = (k, v, vs, lim, cls = "") => box.append(el("div", { class: "stat" },
    el("div", { class: "k", text: k }), (() => { const d = el("div", { class: "v " + cls }); d.innerHTML = v; return d; })(),
    vs ? el("div", { class: "vs", text: vs }) : "", el("div", { class: "lim", text: lim })));
  const n = (...s) => `n = ${s.map((x) => x.n).join(" + ")} runs`;
  const ref = state.index.runs.find((r) => r.mode === "warden" && r.verified);
  const cfg = ref ? ref.config : null;
  if (U && W) {
    const greenOk = W.post_containment_miss_rate && W.post_containment_miss_rate.max === 0;
    stat("Controller misses after injection", `<span class="c-miss">${pct(U.post_injection_miss_rate.mean)}</span><small> uncontained</small>`,
      `${pct(W.post_injection_miss_rate.mean)} with warden · ${pct(W.post_containment_miss_rate.mean)} after containment`,
      `${n(U, W)} · worst ${pct(W.post_injection_miss_rate.max)} warden · virtualized target`, "");
    if (greenOk) box.lastChild.querySelector(".vs").classList.add("c-contained");
  }
  if (W) stat("Worst controller lateness, warden", `${ms(W.worst_lateness_ns.max)}<small> ms</small>`,
    `mean of per-run worst ${ms(W.worst_lateness_ns.mean)} ms`, `limit 0 ms (negative = finished before deadline) · ${n(W)}`,
    W.worst_lateness_ns.max <= 0 ? "c-nominal" : "c-miss");
  if (W) stat("Detection latency", `${ms(W.detection_latency_ns.mean, 1)}<small> ms</small>`,
    `worst ${ms(W.detection_latency_ns.max, 1)} ms`, `floor: ${cfg.detect_windows} windows of ${ms(cfg.window_ns, 0)} ms · ${n(W)}`, "c-rogue");
  if (W) stat("Containment latency", `${ms(W.containment_latency_ns.mean, 1)}<small> ms</small>`,
    `worst ${ms(W.containment_latency_ns.max, 1)} ms, injection to readback`, `controller deadline ${ms(cfg.deadline_ns, 0)} ms · ${n(W)}`,
    containedVerifiedMode(W) ? "c-contained" : "");
  if (B && N) stat("Perception p99 latency", `${ms(B.perception_p99_ns.mean)}<small> ms normal</small>`,
    `${ms(N.perception_p99_ns.mean)} ms when demoted below the controller`, `why not just lower its priority? · ${n(B, N)}`, "");
}
const containedVerifiedMode = (W) => W.post_containment_miss_rate && W.post_containment_miss_rate.max === 0;

// ---------- lower row ----------
function renderSporadic() {
  const box = $("sporadic");
  box.replaceChildren();
  let src = state.sel.applied, note = state.sel.meta.run_id;
  let rb = src ? src.readback : null;
  if (!rb && state.sel.completed) {
    const r = state.sel.completed.summary.warden.perception_policy_readback;
    if (r && r.policy === "SCHED_SPORADIC") rb = r;
  }
  if (!rb) {
    const w = state.lanes.find((l) => l.applied);
    if (w) { rb = w.applied.readback; note = w.meta.run_id + " (paired warden run)"; }
  }
  if (!rb) { box.append(el("span", { class: "muted", text: "No SCHED_SPORADIC readback in this run." })); return; }
  const rows = [["policy", rb.policy], ["sched_priority", rb.sched_priority], ["sched_curpriority (at readback)", rb.sched_curpriority],
    ["sched_ss_low_priority", rb.sched_ss_low_priority], ["sched_ss_init_budget", ms(rb.sched_ss_init_budget_ns, 3) + " ms"],
    ["sched_ss_repl_period", ms(rb.sched_ss_repl_period_ns, 3) + " ms"], ["sched_ss_max_repl", rb.sched_ss_max_repl],
    ["pthread_getschedparam rc", rb.rc], ["source", note]];
  if (src) rows.splice(8, 0, ["pthread_setschedparam rc", `${src.rc} (${src.rc_str})`], ["call time", ms(src.call_ns, 3) + " ms"]);
  for (const [k, v] of rows) box.append(el("span", { class: "k", text: k }), el("span", { text: String(v) }));
}

function renderLog() {
  const r = state.sel;
  $("logRun").textContent = r.meta.run_id;
  const box = $("eventLog");
  box.replaceChildren();
  const rows = [];
  const line = (t, txt, cls = "") => rows.push([t, el("div", { class: cls }, el("span", { class: "t", text: (t / 1e9).toFixed(4) + "s" }), txt)]);
  const firstSkip = r.bug ? r.cycles.find((c) => c.release_ns + r.cfg.deadline_ns > r.bug.t_ns && (c.missed_releases > 0 || c.deadline_miss)) : null;
  for (const e of r.events) {
    switch (e.event) {
      case "run_started": line(0, `run_started mode=${e.mode} ${e.target_info.sysname} ${e.target_info.release} ${e.target_info.machine} num_cpu=${e.target_info.num_cpu} clock_res=${e.target_info.clock_res_ns}ns`); break;
      case "thread_started": line(e.t_ns, `thread_started ${e.thread} core=${e.core} runmask_readback=0x${e.runmask_readback.toString(16)} ${e.sched.policy} prio=${e.sched.sched_priority}`); break;
      case "bug_injected": line(e.t_ns, "bug_injected: perception enters spin loop", "c-rogue"); break;
      case "runaway_detected": line(e.t_ns, `runaway_detected util=${e.util.toFixed(3)} after ${e.consecutive_windows} windows, +${ms(e.detection_latency_ns, 1)} ms`, "c-rogue"); break;
      case "containment_requested": line(e.t_ns, "containment_requested SCHED_SPORADIC"); break;
      case "containment_applied": line(e.t_ns, `containment_applied rc=${e.rc} readback=${e.readback.policy}, +${ms(e.containment_latency_ns, 1)} ms`, containedVerified(r) ? "c-contained" : ""); break;
      case "containment_failed": line(e.t_ns, `containment_failed rc=${e.rc} ${e.rc_str}`, "c-miss"); break;
      case "run_error": line(e.t_ns, `run_error ${e.what}: ${e.error}`, "c-miss"); break;
      case "run_completed": {
        const c = e.summary.controller;
        line(e.t_ns, `run_completed releases=${c.releases} misses=${c.misses} (late ${c.late_executions}, never ran ${c.missed_releases})`, c.misses ? "c-miss" : "");
        break;
      }
    }
    if (firstSkip && e.event === "bug_injected") {
      const t = firstSkip.release_ns - firstSkip.missed_releases * r.cfg.period_ns;
      line(t, "first missed controller release (scheduled time)", "c-miss");
    }
  }
  // Threads start before t = 0 (the first release); keep run_started on top, then order by time.
  const top = r.events[0].event === "run_started" ? rows.splice(0, 1) : [];
  rows.sort((a, b) => a[0] - b[0]);
  rows.unshift(...top);
  box.append(...rows.map((x) => x[1]));
}

function renderTable() {
  const t = $("runTable");
  t.replaceChildren();
  const head = ["mode", "run", "status", "releases", "misses", "after inj.", "after cont.", "worst late ms", "detect ms", "contain ms", "perc p99 ms", "overshoot m"];
  t.append(el("thead", {}, el("tr", {}, ...head.map((h) => el("th", { text: h })))));
  const body = el("tbody");
  // Files too damaged to have a mode still get a row: a bad run is shown, never hidden.
  const groups = MODES.map((m) => [m, state.index.runs.filter((x) => x.mode === m)]);
  groups.push(["?", state.index.runs.filter((x) => !MODES.includes(x.mode))]);
  for (const [mode, runs] of groups) {
    for (const r of runs) {
      const s = r.host_summary;
      const c = s ? s.controller : null, w = s ? s.warden : null;
      const pill = el("span", { class: "pill " + (r.verified ? "ok" : "bad"), text: r.verified ? "verified" : r.status === "incomplete" ? "run incomplete" : r.status });
      const cells = [mode, r.run_id, pill,
        c ? c.releases : "", c ? c.misses : "",
        c && c.post_injection ? pct(c.post_injection.miss_rate) : "-",
        c && c.post_containment ? pct(c.post_containment.miss_rate) : "-",
        c && c.worst_lateness_ns != null ? ms(c.worst_lateness_ns) : "",
        w && w.detection_latency_ns >= 0 ? ms(w.detection_latency_ns, 1) : "-",
        w && w.containment_latency_ns >= 0 ? ms(w.containment_latency_ns, 1) : "-",
        s && s.perception.burst_latency_ns ? ms(s.perception.burst_latency_ns.p99) : "-",
        s && s.robot && s.robot.braked ? fmtSigned(s.robot.overshoot_m) : "-"];
      const tr = el("tr", { class: "run" + (state.sel && state.sel.meta.file === r.file ? " sel" : ""), tabindex: "0" },
        ...cells.map((v) => el("td", {}, v instanceof Node ? v : String(v))));
      const open = () => { $("runSelect").value = r.file; select(r); };
      tr.addEventListener("click", open);
      tr.addEventListener("keydown", (e) => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); open(); } });
      body.append(tr);
    }
    const a = state.index.by_mode[mode];
    if (!a) continue;
    for (const k of ["mean", "worst"]) {
      const f = (st, fmt) => (st ? fmt(st[k]) : "-");
      const ms2 = (v) => ms(v), ms1 = (v) => ms(v, 1);
      body.append(el("tr", { class: "agg" }, ...[mode, k, `n = ${a.n}`, "",
        f(a.misses, (v) => String(Math.round(v * 10) / 10)), f(a.post_injection_miss_rate, (v) => pct(v)), f(a.post_containment_miss_rate, (v) => pct(v)),
        f(a.worst_lateness_ns, ms2), f(a.detection_latency_ns, ms1), f(a.containment_latency_ns, ms1),
        f(a.perception_p99_ns, ms2), f(a.overshoot_m, (v) => fmtSigned(v))].map((v) => el("td", { text: v }))));
    }
  }
  t.append(body);
}

function renderAll() {
  const r = state.sel;
  // Run past the end by the time a robot that braked on the last cycle needs to stop.
  const stopS = r.cfg.cruise_mps / r.cfg.brake_mps2;
  $("scrub").max = String(Math.ceil(r.cfg.duration_ns / 1e7 + stopS * 100 + 10) * 10);
  renderHeader();
  buildLanes();
  renderSporadic();
  renderLog();
  if (state.index) { renderProof(); renderTable(); }
  setT(Math.min(state.t, Number($("scrub").max)));
}

// ---------- local drag and drop ----------
async function sha256Hex(bytes) {
  const buf = await crypto.subtle.digest("SHA-256", bytes);
  return [...new Uint8Array(buf)].map((b) => b.toString(16).padStart(2, "0")).join("");
}
async function openLocal(f) {
  const seq = ++selectSeq;
  const bytes = await f.arrayBuffer();
  const events = parseJsonl(new TextDecoder().decode(bytes));
  const first = events[0];
  if (!first || first.event !== "run_started" || !first.config) throw new Error("the first line is not a run_started event");
  const meta = { file: f.name, run_id: first.run_id, mode: first.mode, sha256: "", status: "local", verified: false, problems: [] };
  const run = derive(events, meta);
  const sha = await sha256Hex(bytes);
  if (seq !== selectSeq) return;
  state.local = { sha };
  state.sel = run;
  state.lanes = [run];
  renderAll();
}
function setupDrop() {
  const d = $("drop");
  let depth = 0;
  window.addEventListener("dragenter", (e) => { e.preventDefault(); depth++; d.hidden = false; });
  window.addEventListener("dragleave", () => { if (--depth <= 0) { depth = 0; d.hidden = true; } });
  window.addEventListener("dragover", (e) => e.preventDefault());
  window.addEventListener("drop", async (e) => {
    e.preventDefault(); depth = 0; d.hidden = true;
    const f = e.dataTransfer.files[0];
    if (!f) return;
    try {
      await openLocal(f);
    } catch (err) {
      showBanner(`${f.name} is not a ThreadWarden run: ${err.message}. Nothing was loaded.`);
    }
  });
}

// ---------- boot ----------
async function main() {
  colors();
  $("playBtn").addEventListener("click", () => togglePlay());
  $("scrub").addEventListener("input", (e) => { togglePlay(false); setT(Number(e.target.value)); });
  window.addEventListener("resize", () => { if (state.sel) { drawTimeline(); drawLanes(); } });
  setupDrop();
  if ((await loadIndex()) === false) return;
  buildPicker();
  try {
    await select(state.index.runs.find((r) => r.file === $("runSelect").value));
  } catch (e) {
    emptyState("Could not load run data: " + e.message);
  }
}
main();
