"""lodlite regression harness.

Builds every world into out\regress\world (incremental: the folder is reused, so incremental
runs are tested too), times a no-change run, cold-builds a scratch copy (out\regress\det) and
checks it matches byte for byte, then measures the output and compares it with a stored baseline:

  object chunks per world and level (files, bytes, shapes, vertices, triangles: lodlite_cli outstats)
  BTO structure problems (outstats)
  lodcompare against a DynDOLOD output on fixed sample chunks (score, only theirs, only ours)
  audit counts (Tamriel level 4)
  cold time, incremental build time, no-change time

Usage:
  set LODLITE_INSTANCE=<MO2 instance> & set LODLITE_PROFILE=<profile>
  python -I tools\regress.py [--skip-cold] [--skip-audit] [--accept [--accept-partial]] [--note TEXT]
Results go to reports\regress\last.json (baseline: reports\regress\baseline.json). Exit 1 when a
number is worse than the baseline beyond its tolerance; --accept stores this run as the baseline.
"""
import argparse
import hashlib
import json
import re
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CLI = ROOT / "build" / "Release" / "lodlite_cli.exe"
INSTANCE = Path(os.environ.get("LODLITE_INSTANCE", ""))
PROFILE = os.environ.get("LODLITE_PROFILE", "Default")
ORACLE = Path(os.environ.get("LODLITE_ORACLE", str(INSTANCE / "mods" / "DynDOLOD Output")))
OUT = ROOT / "out" / "regress"
WORLD_OUT = OUT / "world"
DET_OUT = OUT / "det"
LOGS = OUT / "logs"
REPORTS = ROOT / "reports" / "regress"
BASELINE = REPORTS / "baseline.json"
LAST = REPORTS / "last.json"

# name: (world, level, x, y)
SAMPLES = {
    "whiterun": ("Tamriel", 4, 4, -4),
    "mountain": ("Tamriel", 4, 28, 20),
    "coast": ("Tamriel", 4, 32, 24),
    "l8": ("Tamriel", 8, 0, -8),
    "l16": ("Tamriel", 16, 0, -16),
    "solstheim": ("DLC2SolstheimWorld", 4, 16, 16),
}

STALL_SECONDS = 120  # no new output and no CPU time for this long: the job is killed (charter: heavy jobs)


def cpu_seconds(pid):
    """User + kernel CPU time of a process (Windows), or None. Silent phases of a cold build (texture
    and atlas work) print nothing for minutes; CPU time tells them from a hang."""
    import ctypes
    from ctypes import wintypes
    k32 = ctypes.windll.kernel32
    h = k32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not h:
        return None
    try:
        t = [wintypes.FILETIME() for _ in range(4)]
        if not k32.GetProcessTimes(h, *[ctypes.byref(x) for x in t]):
            return None
        return sum((x.dwHighDateTime << 32 | x.dwLowDateTime) for x in t[2:]) / 1e7
    finally:
        k32.CloseHandle(h)


def run(args, log_name, timeout):
    """Runs the CLI with output to logs\<log_name>.log; kills it when it stalls or times out."""
    LOGS.mkdir(parents=True, exist_ok=True)
    log = LOGS / f"{log_name}.log"
    t0 = time.monotonic()
    with open(log, "wb") as f:
        p = subprocess.Popen([str(CLI)] + [str(a) for a in args], stdout=f, stderr=subprocess.STDOUT)
        size, cpu, last_growth = 0, 0.0, t0
        while True:
            try:
                p.wait(timeout=2)  # returns as soon as it ends: times are not rounded up to the poll
                break
            except subprocess.TimeoutExpired:
                pass
            now = time.monotonic()
            s, c = log.stat().st_size, cpu_seconds(p.pid)
            if s != size or (c is not None and c > cpu + 1):
                size, cpu, last_growth = s, c if c is not None else cpu, now
            if now - last_growth > STALL_SECONDS or now - t0 > timeout:
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(p.pid)], capture_output=True)
                p.wait()
                why = "stalled" if now - last_growth > STALL_SECONDS else "timed out"
                raise RuntimeError(f"{log_name}: {why} after {now - t0:.0f} s, killed (log {log})")
    seconds = time.monotonic() - t0
    text = log.read_text(encoding="utf-8", errors="replace")
    if p.returncode != 0:
        raise RuntimeError(f"{log_name}: exit {p.returncode} (log {log})\n" + text[-2000:])
    return seconds, text


def world_build(out, log_name, timeout, *extra):
    return run(["world", "--instance", INSTANCE, "--profile", PROFILE, "--out", out, "--world", "all", *extra], log_name, timeout)


def chunks_built(text):
    """Chunks a world build rebuilt, from its "level  4: N chunks: X built, ..." lines."""
    return sum(int(l.split("chunks:")[1].split("built")[0]) for l in text.splitlines()
               if l.startswith("level") and "chunks:" in l)


def _sha1(p):
    h = hashlib.sha1()
    with open(p, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def file_hashes(root):
    files = [Path(d) / n for d, _, names in os.walk(root) for n in names]
    with ThreadPoolExecutor(8) as pool:  # hashlib releases the GIL on large blocks
        digests = pool.map(_sha1, files)
    return {p.relative_to(root).as_posix().lower(): d for p, d in zip(files, digests)}


def summary_hash(hashes):
    h = hashlib.sha1()
    for k in sorted(hashes):
        h.update(f"{k} {hashes[k]}\n".encode())
    return h.hexdigest()


def outstats(out, name):
    report = OUT / f"{name}.outstats.json"
    run(["outstats", "--file", out, "--report", report], f"outstats_{name}", 600)
    return json.loads(report.read_text(encoding="utf-8"))


# Files whose bytes depend on where atlas slots sit: the object atlas pages and what points into
# them (chunks, stand-ins). Slots stay where earlier runs placed them, so an incremental build lays
# them out otherwise than a fresh one.
ATLAS_PAGE = re.compile(r"^textures/lodlite/atlas/[^/]+\.\d+(_n)?\.dds$")
ATLAS_USER = re.compile(r"^(meshes/terrain/[^/]+/objects/[^/]+\.bto|meshes/lodlite/standins/.+)$")


def determinism(incremental, cold, inc_stats, cold_stats):
    """Incremental output against a cold build of the same inputs. Must match: the file set (atlas
    pages aside), the bytes of every file that does not depend on the atlas layout, and the vertices
    and triangles of every chunk. lodlite\\ is build state (generations, stamps): counted only."""
    out = lambda h: {k for k in h if not k.startswith("lodlite/") and not ATLAS_PAGE.match(k)}
    file_set = sorted(out(incremental) ^ out(cold))
    both = out(incremental) & out(cold)
    differ = [k for k in both if incremental[k] != cold[k]]
    nbytes = sorted(k for k in differ if not ATLAS_USER.match(k))
    a, b = inc_stats["chunks"], cold_stats["chunks"]
    geometry = sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))
    pages = lambda h: sum(1 for k in h if ATLAS_PAGE.match(k))
    state = [k for k in set(incremental) | set(cold) if k.startswith("lodlite/") and incremental.get(k) != cold.get(k)]
    return {"file_set": file_set, "bytes": nbytes, "geometry": geometry, "layout_files": len(differ) - len(nbytes),
            "atlas_pages": [pages(incremental), pages(cold)], "state_files": len(state)}


def lodcompare(name, world, level, x, y):
    dest = OUT / "lodcompare" / name
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    ours = WORLD_OUT / "meshes" / "terrain" / world.lower() / "objects"
    theirs = ORACLE / "meshes" / "terrain" / world.lower() / "objects"
    report = dest / "lodcompare.tsv"
    run(["lodcompare", "--instance", INSTANCE, "--profile", PROFILE, "--world", world, "--level", level, "--x", x, "--y", y,
         "--ours", ours, "--compare", theirs, "--out", dest, "--top", 1, "--report", report], f"lodcompare_{name}", 900)
    lines = report.read_text(encoding="utf-8").splitlines()
    if len(lines) < 2:
        return {"missing": 1}
    head, row = lines[0].split("\t"), lines[1].split("\t")
    v = dict(zip(head, row))
    return {"score": float(v["score"]), "only_theirs": int(v["only theirs"]), "only_ours": int(v["only ours"]),
            "darker": int(v["darker"]), "brighter": int(v["brighter"])}


def audit():
    """Refs per audit kind (all but ok), counted from the per-ref section of audit's report."""
    report = OUT / "audit_tamriel_4.tsv"
    seconds, _ = run(["audit", "--instance", INSTANCE, "--profile", PROFILE, "--world", "Tamriel", "--level", 4,
                      "--report", report], "audit", 1800)
    counts = {}
    head = None
    for line in report.read_text(encoding="utf-8", errors="replace").splitlines():
        cols = line.split("\t")
        if cols[0] == "FormID":
            head = cols
        elif head and len(cols) == len(head):
            kind = cols[head.index("kind")]
            counts[kind] = counts.get(kind, 0) + 1
    return counts, seconds


def flatten(m):
    """Metric key -> value, for the comparison."""
    flat = {}
    for w, levels in m["outstats"]["worlds"].items():
        for lv, s in levels.items():
            for k in ("files", "bytes", "shapes", "vertices", "triangles"):
                flat[f"chunks.{w}.{lv}.{k}"] = s[k]
    for folder, s in m["outstats"]["other"].items():
        flat[f"other.{folder}.bytes"] = s["bytes"]
        flat[f"other.{folder}.files"] = s["files"]
    flat["chunks.problems"] = m["outstats"]["problemCount"]
    flat["worlds"] = len(m["outstats"]["worlds"])
    flat["nochange.rebuilt_worlds"] = len(m["nochange_rebuilt"])
    for k, v in (m.get("force") or {}).items():
        if k != "examples":
            flat[f"force.{k}"] = v
    for name, s in m["samples"].items():
        for k, v in s.items():
            flat[f"sample.{name}.{k}"] = v
    for k, v in m.get("audit", {}).items():
        flat[f"audit.{k}"] = v
    for k, v in m["times"].items():
        flat[f"time.{k}"] = v
    if m["determinism"]:
        for k in ("file_set", "bytes", "geometry"):
            flat[f"determinism.{k}"] = len(m["determinism"][k])
    return flat


# Worse-than-baseline rules: (key predicate, check(base, now) -> failure text or None).
def _more(tol_rel=0.0, tol_abs=0.0):
    def check(b, n):
        if n > b * (1 + tol_rel) + tol_abs:
            return f"{b} -> {n}"
    return check


def _is_count(k):
    """Keys only present when non-zero: refs per audit kind, a sample whose lodcompare found no rows."""
    return k.startswith("audit.") or k.endswith(".missing")


RULES = [
    (lambda k: k.endswith(".missing"), _more()),
    (lambda k: k == "chunks.problems", _more()),
    (lambda k: k == "worlds", lambda b, n: f"{b} -> {n}" if n != b else None),
    (lambda k: k.startswith("chunks.") and k.endswith((".shapes", ".triangles", ".bytes")), _more(0.005)),
    (lambda k: k.startswith("chunks.") and k.endswith(".files"), lambda b, n: f"{b} -> {n} files" if n < b else None),
    (lambda k: k.startswith("sample.") and k.endswith(".score"), _more(0, 0.005)),
    (lambda k: k.startswith("sample.") and k.endswith(".only_theirs"), _more(0.02, 100)),
    (lambda k: k.startswith("audit.") and any(s in k for s in ("does not match", "only part", "visible, no LOD", "missing or unreadable")), _more()),
    (lambda k: k == "time.nochange", lambda b, n: f"{b:.1f} -> {n:.1f} s" if n > max(3.0, 2 * b) else None),
    (lambda k: k == "time.cold", lambda b, n: f"{b:.0f} -> {n:.0f} s" if n > 1.5 * b + 10 else None),
]


# Parts a run can skip, and the flat keys they produce (flatten): a new key of a skippable part goes here too.
PARTS = {"cold": ("time.cold", "time.force", "determinism.", "force."), "audit": ("audit.", "time.audit")}


def parts_run(m):
    """The optional parts a run (or a stored baseline) has: a part's time is recorded only when it ran."""
    return {p for p in PARTS if p in m["times"]}


def verdict(base, m):
    """fails, changes against the baseline. A part missing on either side is not compared: a baseline
    accepted without the audit would otherwise read every audit count as 0 -> N, WORSE."""
    now_parts, base_parts = parts_run(m), parts_run(base)
    skipped = tuple(k for p in PARTS if p not in now_parts or p not in base_parts for k in PARTS[p])
    keep = lambda d: {k: v for k, v in d.items() if not k.startswith(skipped)}
    fails, changes = compare(keep(base["flat"]), keep(m["flat"]))
    changes += [f"{p}: not in the baseline, not compared (--accept a full run)" for p in sorted(now_parts - base_parts)]
    return fails, changes


def compare(base, now):
    fails, changes = [], []
    for k in sorted(set(base) | set(now)):
        b, n = base.get(k), now.get(k)
        if b == n:
            continue
        if _is_count(k):
            # a count with nothing to count has no key: 0 on either side
            b, n = b or 0, n or 0
        elif n is None:
            # a sample, world or level the baseline had is gone; other keys (folders, times) just changed
            (fails if k.startswith(("chunks.", "sample.")) else changes).append(f"{k}: {b} -> gone")
            continue
        elif b is None:
            changes.append(f"{k}: new, {n}")
            continue
        if not k.startswith("time."):
            changes.append(f"{k}: {b} -> {n}")
        for pred, check in RULES:
            if pred(k):
                why = check(b, n)
                if why:
                    fails.append(f"{k}: {why}")
                break
    return fails, changes


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--skip-cold", action="store_true", help="no cold build of the scratch copy (no determinism, no cold time)")
    ap.add_argument("--skip-audit", action="store_true")
    ap.add_argument("--accept", action="store_true", help="store this run as the baseline")
    ap.add_argument("--accept-partial", action="store_true", help="--accept a run with skipped parts (the stored baseline then has no numbers for them)")
    ap.add_argument("--note", default="")
    args = ap.parse_args()
    args.accept |= args.accept_partial
    if args.accept and (args.skip_cold or args.skip_audit) and not args.accept_partial:
        sys.exit("--accept with a skipped part: later full runs could not compare that part. Run it whole, or add --accept-partial.")
    if not os.environ.get("LODLITE_INSTANCE", "").strip():
        sys.exit("Set LODLITE_INSTANCE=<MO2 instance path> (and optionally LODLITE_PROFILE) before running tools\\regress.py")
    if not CLI.exists():
        sys.exit(f"no {CLI}: build first")
    REPORTS.mkdir(parents=True, exist_ok=True)
    m = {"date": time.strftime("%Y-%m-%d %H:%M"), "note": args.note, "times": {}, "samples": {}, "determinism": None}
    base = json.loads(BASELINE.read_text(encoding="utf-8")) if BASELINE.exists() else None
    cold_ref = base["times"].get("cold", 900) if base else 900

    print("world build (incremental) ...", flush=True)
    m["times"]["build"], _ = world_build(WORLD_OUT, "world", 3 * cold_ref + 600)
    print(f"  {m['times']['build']:.1f} s", flush=True)
    print("no-change run ...", flush=True)
    m["times"]["nochange"], text = world_build(WORLD_OUT, "world_nochange", 300)
    built = [l for l in text.splitlines() if l.startswith("--- ")]
    m["nochange_rebuilt"] = [l[4:] for l in built]
    print(f"  {m['times']['nochange']:.1f} s, {len(built)} worlds rebuilt", flush=True)

    hashes = file_hashes(WORLD_OUT)
    m["output_hash"] = summary_hash(hashes)
    (OUT / "world.hashes.json").write_text(json.dumps(hashes, indent=0, sort_keys=True), encoding="utf-8")

    print("outstats ...", flush=True)
    m["outstats"] = outstats(WORLD_OUT, "world")

    if not args.skip_cold:
        print("cold build of a scratch copy (determinism) ...", flush=True)
        if DET_OUT.exists():
            shutil.rmtree(DET_OUT)
        m["times"]["cold"], _ = world_build(DET_OUT, "world_cold", 2 * cold_ref + 600)
        det = file_hashes(DET_OUT)
        m["determinism"] = determinism(hashes, det, m["outstats"], outstats(DET_OUT, "det"))
        d = m["determinism"]
        print(f"  {m['times']['cold']:.1f} s; vs the incremental output: {len(d['file_set'])} files only in one,"
              f" {len(d['bytes'])} other bytes, {len(d['geometry'])} chunks with other geometry; {d['layout_files']}"
              f" files laid out otherwise (atlas pages {d['atlas_pages'][0]} vs {d['atlas_pages'][1]}),"
              f" {d['state_files']} state files in lodlite\\", flush=True)

        # The chunk check of a run with nothing changed (--force 1) must rebuild and change nothing.
        # On the scratch copy: the reused folder stays what incremental runs made it.
        print("forced chunk check on the cold copy (--force 1) ...", flush=True)
        m["times"]["force"], text = world_build(DET_OUT, "world_force", 600, "--force", 1)
        forced = file_hashes(DET_OUT)
        changed = sorted(k for k in set(det) | set(forced) if det.get(k) != forced.get(k) and not k.startswith("lodlite/"))
        m["force"] = {"rebuilt_chunks": chunks_built(text), "changed_files": len(changed), "examples": changed[:20]}
        print(f"  {m['times']['force']:.1f} s, {m['force']['rebuilt_chunks']} chunks rebuilt, {len(changed)} output files changed", flush=True)

    for name, (world, level, x, y) in SAMPLES.items():
        print(f"lodcompare {name} ...", flush=True)
        m["samples"][name] = lodcompare(name, world, level, x, y)
    if not args.skip_audit:
        print("audit ...", flush=True)
        m["audit"], m["times"]["audit"] = audit()

    flat = flatten(m)
    m["flat"] = flat
    m["verdict"] = {"fails": [], "changes": [], "same_output": None, "baseline_date": None}
    if base:
        fails, changes = verdict(base, m)
        m["verdict"].update(fails=fails, changes=changes, same_output=m["output_hash"] == base.get("output_hash"),
                            baseline_date=base["date"])
    # Absolute rules, whatever the baseline holds: a run with nothing changed rebuilds and changes nothing.
    if m["nochange_rebuilt"]:
        m["verdict"]["fails"].append(f"rebuilt with nothing changed: {m['nochange_rebuilt']}")
    force = m.get("force") or {}
    if force.get("rebuilt_chunks") or force.get("changed_files"):
        m["verdict"]["fails"].append(f"forced chunk check: {force['rebuilt_chunks']} chunks rebuilt, {force['changed_files']} files changed, e.g. {force['examples'][:3]}")
    if m["determinism"]:
        d = m["determinism"]
        for k, what in (("file_set", "files only in one"), ("bytes", "other bytes"), ("geometry", "chunks with other geometry")):
            if d[k]:
                m["verdict"]["fails"].append(f"determinism: {len(d[k])} {what}, e.g. {d[k][:3]}")
    LAST.write_text(json.dumps(m, indent=1), encoding="utf-8")

    v = m["verdict"]
    print(f"\nbaseline {v['baseline_date']}; output identical to the baseline's: {v['same_output']}")
    for c in v["changes"][:80]:
        print("  changed", c)
    if len(v["changes"]) > 80:
        print(f"  ... {len(v['changes']) - 80} more changes in {LAST}")
    for f in v["fails"]:
        print("  WORSE  ", f)
    print("times: " + ", ".join(f"{k} {t:.1f} s" for k, t in m["times"].items()))
    if args.accept:
        shutil.copyfile(LAST, BASELINE)
        print(f"baseline stored: {BASELINE}")
    print("RESULT:", "FAIL" if v["fails"] else "PASS")
    return 1 if v["fails"] else 0


if __name__ == "__main__":
    sys.exit(main())
