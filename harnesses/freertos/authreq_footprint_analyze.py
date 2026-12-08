#!/usr/bin/env python3
"""Static memory / Secure RAM footprint for AuthReq builds (Modes 0/1/2 at B=1024).

Reads artifacts produced by authreq_step5_footprint.ps1 under
authreq_256k_sweep/footprint/builds/<cell>/ and writes
authreq_256k_sweep/footprint/authreq_footprint_B1024_comparison.csv

Peak model (same as the earlier NS256 footprint report, kept for comparability):
  peak_prior_definition = hmac + permutation_or_FPE_object + aes_sbox_sram(Orig/PRNG)
                          + worst_case_stack(call graph from SECURE_ShuffledHMAC_secure, -fstack-usage)
                          + preemption_frame(72)
New AuthReq persistent Secure state is reported separately and added in
peak_with_auth_state:  s_k_prp(32) + s_k_mac(32) + s_k_req(32) + s_attest_ctr(8) + s_attest_keys_ready(4)
The earlier footprint_final CSV is read (never written) for the pre-AuthReq delta.
"""
import collections, csv, re, sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BASE = HERE.parent / "authreq_256k_sweep" / "footprint"
BUILDS = BASE / "builds"
PREV = HERE.parent / "key_separation" / "ns256" / "footprint_final" / "footprint_summary.csv"
ENTRY = "SECURE_ShuffledHMAC_secure"
PREEMPTION_FRAME = 72


def lines_of(p: Path):
    raw = p.read_bytes()
    txt = raw.decode("utf-16", errors="ignore") if raw[:2] in (b"\xff\xfe", b"\xfe\xff") else raw.decode("utf-8", errors="ignore")
    return txt.splitlines()


def parse_nm(p):
    size, kind, addr = {}, {}, {}
    for line in lines_of(p):
        t = line.split()
        if len(t) == 4 and re.fullmatch(r"[0-9a-fA-F]+", t[0]) and re.fullmatch(r"[0-9a-fA-F]+", t[1]):
            size[t[3]] = int(t[1], 16); kind[t[3]] = t[2]; addr[t[3]] = int(t[0], 16)
        elif len(t) == 3 and re.fullmatch(r"[0-9a-fA-F]+", t[0]):
            kind[t[2]] = t[1]; addr[t[2]] = int(t[0], 16)
    text = sorted((a, n) for n, a in addr.items() if kind.get(n, "") in "Tt" and a < 0x0C03E000)
    for (a, n), (a2, _) in zip(text, text[1:]):
        size.setdefault(n, a2 - a)
    return size, kind, addr


def parse_su(p):
    su = {}
    for line in lines_of(p):
        t = line.split("\t")
        if len(t) < 3:
            continue
        try:
            su[t[0].split(":")[-1]] = max(su.get(t[0].split(":")[-1], 0), int(t[1]))
        except ValueError:
            pass
    su.setdefault("memcpy", 8); su.setdefault("memset", 0)
    return su


def parse_calls(p):
    calls = collections.defaultdict(set); cur = None
    hdr = re.compile(r"^([0-9a-f]{8}) <([^>]+)>:$")
    call = re.compile(r"\t(bl|blx|b\.w|b)\s+[0-9a-f]+ <([^>+]+)")
    for line in lines_of(p):
        m = hdr.match(line.strip())
        if m:
            cur = m.group(2); continue
        m = call.search(line)
        if m and cur and m.group(2) != cur:
            calls[cur].add(m.group(2))
    return calls


def worst(fn, su, calls, stack=()):
    if fn in stack:
        return 0, [fn + "(rec)"]
    best, path = 0, []
    for c in calls.get(fn, ()):
        s, pth = worst(c, su, calls, stack + (fn,))
        if s > best:
            best, path = s, pth
    return su.get(fn, 0) + best, [f"{fn}({su.get(fn, '?')})"] + path


def reach(fn, calls):
    seen, st = set(), [fn]
    while st:
        f = st.pop()
        if f in seen:
            continue
        seen.add(f); st.extend(calls.get(f, ()))
    return seen


def find(size, kind, pats, kinds):
    for n, sz in size.items():
        if kind.get(n) in kinds and any(re.search(p, n) for p in pats):
            return n, sz
    return "", 0


def sum_matching(size, kind, pats, kinds):
    tot, names = 0, []
    for n, sz in size.items():
        if kind.get(n) in kinds and any(re.fullmatch(p, n) for p in pats):
            tot += sz; names.append(f"{n}:{sz}")
    return tot, names


def read_size(p):
    for line in lines_of(p):
        t = line.split()
        if len(t) >= 4 and t[0].isdigit():
            return int(t[0]), int(t[1]), int(t[2])
    return 0, 0, 0


def meta_of(p):
    m = {}
    for line in lines_of(p):
        if "=" in line:
            k, v = line.split("=", 1); m[k.strip()] = v.strip()
    return m


def prev_peaks():
    out = {}
    if PREV.exists():
        with PREV.open(newline="", encoding="utf-8") as f:
            for r in csv.DictReader(f):
                out[(r["scheme"], int(r["B"]))] = int(r["peak_ram_bytes"])
    return out


def main():
    cells = sorted(BUILDS.glob("m*_B1024"))
    if len(cells) != 3:
        print(f"ERROR: expected 3 cells, found {len(cells)}", file=sys.stderr); sys.exit(1)
    prev = prev_peaks()
    rows = []
    for c in cells:
        meta = meta_of(c / "run_meta.txt")
        mode = int(meta["ATTEST_SHUFFLE_MODE"]); B = int(meta["ATTEST_BLOCK_SIZE"])
        name = {0: "original", 1: "prng", 2: "fpe"}[mode]
        size, kind, addr = parse_nm(c / "secure_nm.txt")
        su = parse_su(c / "secure_all.su")
        calls = parse_calls(c / "secure_dis.txt")
        stack, path = worst(ENTRY, su, calls)
        code = sum(size.get(f, 0) for f in reach(ENTRY, calls) if kind.get(f, "").lower() == "t")
        hmac_name, hmac_b = find(size, kind, [r"^hmac(\.\d+)?$"], "bB")
        if name == "original":
            pname, pb = find(size, kind, [r"^indices"], "bB")
        elif name == "prng":
            pname, pb = find(size, kind, [r"rtsmarm_used_bits"], "bB")
        else:
            pname, pb = find(size, kind, [r"s_ff1_speck_key"], "bB")
        aes, aes_names = (0, [])
        if name != "fpe":
            aes, aes_names = sum_matching(size, kind, [r"aes_(s|rs)box", r"sbox", r"rsbox"], "dD")
        auth_items = {}
        for sym in ("s_k_prp", "s_k_mac", "s_k_req", "s_attest_ctr", "s_attest_keys_ready"):
            auth_items[sym] = size.get(sym, 0)
        auth = sum(auth_items.values())
        st, sd, sb = read_size(c / "secure_size.txt")
        nt, nd, nb = read_size(c / "nonsecure_size.txt")
        perm = 0 if name == "fpe" else pb
        cipher = pb if name == "fpe" else 0
        peak_prior = hmac_b + perm + cipher + aes + stack + PREEMPTION_FRAME
        peak_auth = peak_prior + auth
        pv = prev.get((name, B))
        rows.append({
            "ATTEST_SHUFFLE_MODE": mode, "scheme": name, "B": B, "n_blocks": 262144 // B,
            "secure_text": st, "secure_data": sd, "secure_bss": sb, "secure_static_ram_data_plus_bss": sd + sb,
            "nonsecure_text": nt, "nonsecure_data": nd, "nonsecure_bss": nb, "nonsecure_static_ram_data_plus_bss": nd + nb,
            "attestation_path_code_bytes": code,
            "hmac_ctx_bytes": hmac_b, "order_symbol": pname, "order_symbol_bytes": pb,
            "aes_sbox_sram_bytes": aes,
            "authreq_state_bytes": auth,
            "authreq_state_items": ";".join(f"{k}:{v}" for k, v in auth_items.items()),
            "worst_case_stack_bytes": stack, "preemption_frame_bytes": PREEMPTION_FRAME,
            "peak_secure_ram_prior_definition": peak_prior,
            "peak_secure_ram_with_authreq_state": peak_auth,
            "prev_peak_pre_authreq_footprint_final": pv if pv is not None else "",
            "delta_vs_prev_prior_definition": (peak_prior - pv) if pv is not None else "",
            "stack_path": " -> ".join(path),
            "git_head": meta.get("git_head", ""), "secure_elf_sha256": meta.get("secure_elf_sha256", ""),
            "nonsecure_elf_sha256": meta.get("nonsecure_elf_sha256", ""),
        })
    out = BASE / "authreq_footprint_B1024_comparison.csv"
    with out.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader(); w.writerows(rows)
    for r in rows:
        print({k: r[k] for k in ("scheme", "secure_text", "secure_data", "secure_bss", "nonsecure_text", "nonsecure_data",
                                "nonsecure_bss", "hmac_ctx_bytes", "order_symbol_bytes", "aes_sbox_sram_bytes",
                                "authreq_state_bytes", "worst_case_stack_bytes", "peak_secure_ram_prior_definition",
                                "peak_secure_ram_with_authreq_state", "prev_peak_pre_authreq_footprint_final")})
    print("wrote", out)


if __name__ == "__main__":
    main()
