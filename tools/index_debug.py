#!/usr/bin/env python3
"""Indexador incremental de prints em debug/ -> debug/index.json."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from collections import Counter
from datetime import datetime
from pathlib import Path

try:
    import cv2  # type: ignore
    import numpy as np  # type: ignore
    HAS_CV2 = True
except ImportError:
    HAS_CV2 = False

ROOT = Path(__file__).resolve().parent.parent
DEBUG_DIR = ROOT / "debug"
INDEX_PATH = DEBUG_DIR / "index.json"
ROUTINE_PATH = ROOT / "config" / "routines" / "full_run.json"
TEMPLATES_DIR = ROOT / "assets" / "templates"
EXE_PATH = ROOT / "build" / "Release" / "tgbot.exe"


def list_target_pngs() -> list[Path]:
    files: list[Path] = []
    for base in (DEBUG_DIR, DEBUG_DIR / "anomalies"):
        if not base.exists():
            continue
        for p in sorted(base.glob("*.png")):
            name = p.name.lower()
            if name.startswith("inspect_") or name.startswith("inspect_battle_"):
                continue
            files.append(p)
    return files


def read_png_gray_and_size(path: Path) -> tuple[int, int, bytes]:
    with open(path, "rb") as f:
        data = f.read()
    pos = 8
    idat = bytearray()
    w = h = ct = 0
    while pos < len(data):
        ln, typ = struct.unpack(">I4s", data[pos : pos + 8])
        chunk = data[pos + 8 : pos + 8 + ln]
        pos += 12 + ln
        if typ == b"IHDR":
            w, h, _, ct = struct.unpack(">IIBB", chunk[:10])
        elif typ == b"IDAT":
            idat.extend(chunk)
    raw = zlib.decompress(bytes(idat))
    bpp = 4 if ct == 6 else (3 if ct == 2 else 1)
    stride = w * bpp
    out = bytearray(h * stride)
    for y in range(h):
        ft = raw[y * (stride + 1)]
        row = raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)]
        base = y * stride
        for i in range(stride):
            a = out[base + i - bpp] if i >= bpp else 0
            b = out[base - stride + i] if y > 0 else 0
            c = out[base - stride + i - bpp] if (y > 0 and i >= bpp) else 0
            v = row[i]
            if ft == 1:
                v = (v + a) & 0xFF
            elif ft == 2:
                v = (v + b) & 0xFF
            elif ft == 3:
                v = (v + ((a + b) >> 1)) & 0xFF
            elif ft == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                v = (v + pr) & 0xFF
            out[base + i] = v
    # Sample 9x8 grid for dHash
    grid = bytearray(72)
    for gy in range(8):
        sy = int((gy + 0.5) * h / 8.0)
        for gx in range(9):
            sx = int((gx + 0.5) * w / 9.0)
            idx = (sy * w + sx) * bpp
            if bpp >= 3:
                g = int(0.299 * out[idx] + 0.587 * out[idx + 1] + 0.114 * out[idx + 2])
            else:
                g = out[idx]
            grid[gy * 9 + gx] = g
    return w, h, bytes(grid)


def compute_dhash_from_grid(grid9x8: bytes) -> str:
    bits = 0
    for y in range(8):
        for x in range(8):
            bits = (bits << 1) | (1 if grid9x8[y * 9 + x] > grid9x8[y * 9 + x + 1] else 0)
    return f"{bits:016x}"


def compute_dhash_cv2(img_bgr) -> str:
    gray = cv2.cvtColor(img_bgr, cv2.COLOR_BGR2GRAY)
    small = cv2.resize(gray, (9, 8), interpolation=cv2.INTER_AREA)
    diff = small[:, :-1] > small[:, 1:]
    bits = 0
    for val in diff.flatten():
        bits = (bits << 1) | int(val)
    return f"{bits:016x}"


def hamming_hex(h1: str, h2: str) -> int:
    return (int(h1, 16) ^ int(h2, 16)).bit_count()


def load_routine_templates():
    routine = json.loads(ROUTINE_PATH.read_text(encoding="utf-8"))
    default_th = float(routine.get("default_threshold", 0.85))
    ordered = []
    for group in ("global_handlers", "states"):
        for st in routine.get(group, []):
            tpl_rel = st.get("detect_template", "")
            if not tpl_rel or tpl_rel == "@red_alert":
                continue
            ordered.append({
                "id": st["id"],
                "display_name": st.get("display_name", ""),
                "tpl_rel": tpl_rel,
                "threshold": float(st.get("threshold", default_th)),
                "roi": st.get("roi"),
            })
    cache = {}
    if HAS_CV2:
        for item in ordered:
            rel = item["tpl_rel"]
            if rel in cache:
                continue
            p = TEMPLATES_DIR / rel
            if not p.exists():
                continue
            raw = cv2.imread(str(p), cv2.IMREAD_UNCHANGED)
            if raw is None:
                continue
            if raw.ndim == 3 and raw.shape[2] == 4:
                bgr = raw[:, :, :3]
                alpha = raw[:, :, 3]
                mask = alpha if np.any(alpha < 255) else None
                cache[rel] = (bgr, mask)
            else:
                cache[rel] = (raw, None)
    return ordered, cache


def classify_cv2(img_bgr, ordered, cache) -> tuple[str, str, float, list[dict]]:
    h, w = img_bgr.shape[:2]
    cands = []
    for st in ordered:
        entry = cache.get(st["tpl_rel"])
        if entry is None:
            continue
        tpl, mask = entry
        th, tw = tpl.shape[:2]
        roi = st["roi"]
        if roi and len(roi) == 4:
            rx, ry, rw, rh = roi
            rx = max(0, min(rx, w))
            ry = max(0, min(ry, h))
            rw = min(rw, w - rx)
            rh = min(rh, h - ry)
            search = img_bgr[ry : ry + rh, rx : rx + rw]
        else:
            search = img_bgr
        if search.shape[0] < th or search.shape[1] < tw:
            continue
        if mask is not None:
            res = cv2.matchTemplate(search, tpl, cv2.TM_CCOEFF_NORMED, mask=mask)
        else:
            res = cv2.matchTemplate(search, tpl, cv2.TM_CCOEFF_NORMED)
        _, max_val, _, _ = cv2.minMaxLoc(res)
        conf = float(max_val) if np.isfinite(max_val) else 0.0
        if conf >= st["threshold"]:
            return st["id"], st["display_name"], round(conf, 4), []
        cands.append((conf, st["id"]))
    cands.sort(reverse=True)
    top3 = [{"state": sid, "conf": round(c, 4)} for c, sid in cands[:3]]
    return "UNKNOWN", "", round(cands[0][0], 4) if cands else 0.0, top3


def classify_via_exe(path: Path, display_map: dict[str, str], tmp_out: Path) -> tuple[str, str, float, list[dict]]:
    proc = subprocess.run(
        [str(EXE_PATH), "--routine", "full_run", "--inspect", str(path), "--inspect-out", str(tmp_out)],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    out = proc.stdout
    m = re.search(r"Estado vencedor:\s+([A-Z0-9_]+)\s+\(conf=([\-0-9.]+)", out)
    if m:
        sid = m.group(1)
        conf = round(float(m.group(2)), 4)
        return sid, display_map.get(sid, ""), conf, []
    top3 = []
    for tm in re.finditer(r"\d+\.\s+(?:\[G\]\s+)?([A-Z0-9_]+)\s+\|.*conf=([\-0-9.]+)", out):
        top3.append({"state": tm.group(1), "conf": round(float(tm.group(2)), 4)})
        if len(top3) == 3:
            break
    best_c = top3[0]["conf"] if top3 else 0.0
    return "UNKNOWN", "", best_c, top3


def load_index() -> dict:
    if INDEX_PATH.exists():
        try:
            return json.loads(INDEX_PATH.read_text(encoding="utf-8"))
        except Exception:
            pass
    return {"schema_version": 1, "routine_mtime_ns": 0, "entries": {}}


def save_index(idx: dict) -> None:
    DEBUG_DIR.mkdir(parents=True, exist_ok=True)
    INDEX_PATH.write_text(json.dumps(idx, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def update_similar_to(entries: dict[str, dict]) -> None:
    items = [(k, v["dhash"]) for k, v in entries.items() if v.get("dhash")]
    for k, h1 in items:
        sims = []
        for k2, h2 in items:
            if k2 == k:
                continue
            dist = hamming_hex(h1, h2)
            if dist <= 6:
                sims.append((dist, k2))
        sims.sort()
        entries[k]["similar_to"] = [{"file": f, "dist": d} for d, f in sims[:5]]


def scan_single_png(
    p: Path,
    rel: str,
    prev: dict | None,
    ordered: list,
    cache: dict,
    display_map: dict[str, str],
    tmp_out: Path,
) -> tuple[str, dict | None]:
    st = p.stat()
    if HAS_CV2:
        img = cv2.imread(str(p), cv2.IMREAD_COLOR)
        if img is None:
            return rel, None
        h, w = img.shape[:2]
        dhash = compute_dhash_cv2(img)
        if (w, h) == (1280, 720):
            state, disp, conf, top3 = classify_cv2(img, ordered, cache)
        else:
            state, disp, conf, top3 = "UNKNOWN", "", 0.0, []
    else:
        w, h, grid = read_png_gray_and_size(p)
        dhash = compute_dhash_from_grid(grid)
        if (w, h) == (1280, 720):
            state, disp, conf, top3 = classify_via_exe(p, display_map, tmp_out)
        else:
            state, disp, conf, top3 = "UNKNOWN", "", 0.0, []

    entry = {
        "file": rel,
        "width": w,
        "height": h,
        "size": st.st_size,
        "mtime_ns": st.st_mtime_ns,
        "mtime": datetime.fromtimestamp(st.st_mtime).strftime("%Y-%m-%d %H:%M:%S"),
        "state": state,
        "display_name": disp,
        "conf": conf,
        "dhash": dhash,
        "similar_to": [],
        "note": prev.get("note", "") if prev else "",
        "tags": prev.get("tags", []) if prev else [],
    }
    if state == "UNKNOWN":
        entry["top_candidates"] = top3
    return rel, entry


def cmd_update(rebuild: bool, rescan_unknown: bool, workers: int) -> int:
    t0 = time.perf_counter()
    idx = load_index()
    old_entries: dict[str, dict] = idx.get("entries", {})
    routine_mtime_ns = ROUTINE_PATH.stat().st_mtime_ns if ROUTINE_PATH.exists() else 0

    pngs = list_target_pngs()
    ordered, cache = load_routine_templates()
    display_map = {st["id"]: st["display_name"] for st in ordered}

    new_entries: dict[str, dict] = {}
    to_scan: list[tuple[Path, str, dict | None]] = []

    for p in pngs:
        rel = p.relative_to(ROOT).as_posix()
        st = p.stat()
        prev = old_entries.get(rel)
        file_changed = (
            prev is None
            or prev.get("size") != st.st_size
            or prev.get("mtime_ns") != st.st_mtime_ns
        )
        needs_scan = (
            rebuild
            or file_changed
            or (rescan_unknown and prev is not None and prev.get("state") == "UNKNOWN")
        )
        if not needs_scan and prev is not None:
            new_entries[rel] = prev
        else:
            to_scan.append((p, rel, prev))

    scanned = len(to_scan)
    if scanned > 0:
        with tempfile.TemporaryDirectory() as tmpdir:
            tmp_root = Path(tmpdir)
            use_pool = (not HAS_CV2) and workers > 1 and scanned > 1
            if use_pool:
                with ThreadPoolExecutor(max_workers=workers) as pool:
                    futures = [
                        pool.submit(
                            scan_single_png,
                            p, rel, prev, ordered, cache, display_map,
                            tmp_root / f"ins_{i}.png",
                        )
                        for i, (p, rel, prev) in enumerate(to_scan)
                    ]
                    for fut in futures:
                        rel, entry = fut.result()
                        if entry is not None:
                            new_entries[rel] = entry
            else:
                tmp_out = tmp_root / "ins.png"
                for p, rel, prev in to_scan:
                    rel, entry = scan_single_png(p, rel, prev, ordered, cache, display_map, tmp_out)
                    if entry is not None:
                        new_entries[rel] = entry

    if scanned > 0 or len(new_entries) != len(old_entries):
        update_similar_to(new_entries)
        idx["routine_mtime_ns"] = routine_mtime_ns
        idx["entries"] = new_entries
        save_index(idx)

    elapsed = time.perf_counter() - t0
    total = len(new_entries)
    unknown = sum(1 for e in new_entries.values() if e["state"] == "UNKNOWN")
    classified = total - unknown
    counts = Counter(e["state"] for e in new_entries.values())

    print(f"Index atualizado ({'cv2' if HAS_CV2 else 'tgbot.exe'}): total={total} | escaneados={scanned} | classificados={classified} | UNKNOWN={unknown} | tempo={elapsed:.2f}s")
    print("Top 10 estados:")
    for sid, cnt in counts.most_common(10):
        print(f"  {sid}: {cnt}")
    return 0


def cmd_search(term: str) -> int:
    idx = load_index()
    q = term.lower()
    hits = []
    for e in idx.get("entries", {}).values():
        hay = " ".join([
            e.get("file", ""),
            e.get("state", ""),
            e.get("display_name", ""),
            e.get("note", ""),
            " ".join(e.get("tags", [])),
        ]).lower()
        if q in hay:
            hits.append(e)
    print(f"Resultados para '{term}': {len(hits)}")
    for e in hits:
        print(f"  {e['file']} | state={e['state']} (conf={e['conf']}) | note={e.get('note', '')}")
    return 0


def cmd_state(state_id: str) -> int:
    idx = load_index()
    target = state_id.upper()
    hits = [e for e in idx.get("entries", {}).values() if e.get("state", "").upper() == target]
    print(f"Prints do estado '{target}': {len(hits)}")
    for e in hits:
        print(f"  {e['file']} | conf={e['conf']} | mtime={e.get('mtime', '')}")
    return 0


def cmd_add_note(file_arg: str, note: str, tags_csv: str) -> int:
    idx = load_index()
    entries = idx.get("entries", {})
    norm = file_arg.replace("\\", "/")
    if norm not in entries and f"debug/{norm}" in entries:
        norm = f"debug/{norm}"
    if norm not in entries:
        print(f"[ERRO] Arquivo nao encontrado no indice: {file_arg}")
        return 1
    entries[norm]["note"] = note
    if tags_csv:
        entries[norm]["tags"] = [t.strip() for t in tags_csv.split(",") if t.strip()]
    save_index(idx)
    print(f"Nota atualizada em {norm}.")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Indexador incremental de prints em debug/")
    parser.add_argument("--rebuild", action="store_true", help="Forca reclassificacao completa")
    parser.add_argument("--rescan-unknown", action="store_true", help="Reclassifica apenas entradas UNKNOWN")
    parser.add_argument(
        "--workers",
        type=int,
        default=min(4, os.cpu_count() or 1),
        help="Numero de threads no fallback tgbot.exe --inspect",
    )
    parser.add_argument("--search", default="", help="Busca case-insensitive no indice")
    parser.add_argument("--state", default="", help="Lista prints de um estado especifico")
    parser.add_argument("--add-note", default="", help="Arquivo para adicionar/atualizar nota")
    parser.add_argument("--note", default="", help="Texto da nota")
    parser.add_argument("--tags", default="", help="Tags separadas por virgula")
    args = parser.parse_args()

    if args.search:
        return cmd_search(args.search)
    if args.state:
        return cmd_state(args.state)
    if args.add_note:
        return cmd_add_note(args.add_note, args.note, args.tags)
    return cmd_update(args.rebuild, args.rescan_unknown, max(1, args.workers))


if __name__ == "__main__":
    sys.exit(main())
