"""Generate LDA-R style OAR configs for the ported VictoryEncore dance pack.

- HKX source (optional, only when present): <MOD>/Shake More/DS_<token> - <title>/{female,male}/mt_idle.hkx
- Target: <MOD>/meshes/actors/character/animations/OpenAnimationReplacer/
          VictoryEncoreDances/DS_<token>/{config.json,female/mt_idle.hkx,male/mt_idle.hkx}
- Selection follows Let's Dance Again / LDA-R: IsInFaction(VE_StagePerformer)
  AND CompareValues(VE_DanceToken == token). Each submod gets a distinct
  priority so OAR never reports same-priority conflicts.
- HKX files are standalone copies (no NTFS hardlinks).
"""
import json
import os
import shutil
import struct

MOD = r"E:/MO2（2.5.2）/AE-mods/VictoryEncore - 胜利谢幕"
SRC = os.path.join(MOD, "Shake More")
OAR_ROOT = os.path.join(MOD, "meshes", "actors", "character", "animations",
                        "OpenAnimationReplacer", "VictoryEncoreDances")
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CATALOG = os.path.join(REPO, "data", "SKSE", "Plugins", "VictoryEncore", "dances.txt")
MOD_CATALOG = os.path.join(MOD, "SKSE", "Plugins", "VictoryEncore", "dances.txt")
ESL = os.path.join(REPO, "data", "VictoryEncore.esl")


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def make_sub(sig, payload):
    return sig + struct.pack("<H", len(payload)) + payload


def make_record(sig, form_id, body, flags=0):
    return (sig + struct.pack("<I", len(body)) + struct.pack("<I", flags) +
            struct.pack("<I", form_id) + struct.pack("<HHI", 0, 44, 0) + body)


def make_group(label, records):
    body = b"".join(records)
    return (b"GRUP" + struct.pack("<I", len(body)) + label +
            struct.pack("<IHHI", 0, 44, 0, 0) + body)


def patch_esl_add_dance_token():
    """Append GLOB 0x009 VE_DanceToken to VictoryEncore.esl (idempotent)."""
    d = open(ESL, "rb").read()
    if b"VE_DanceToken\x00" in d:
        print("VictoryEncore.esl already has VE_DanceToken")
        return
    off = 0
    out = bytearray()
    while off + 24 <= len(d):
        sig = d[off:off + 4]
        sz = u32(d, off + 4)
        end = off + 24 + sz
        chunk = bytearray(d[off:end])
        if sig == b"TES4":
            hed = chunk.find(b"HEDR")
            assert hed >= 0
            n = u32(chunk, hed + 6 + 4)
            struct.pack_into("<I", chunk, hed + 6 + 4, n + 1)
            out.extend(chunk)
            glob_body = (make_sub(b"EDID", b"VE_DanceToken\0") +
                         make_sub(b"FNAM", b"f") +
                         make_sub(b"FLTV", struct.pack("<f", 0.0)))
            out.extend(make_group(b"GLOB", [make_record(b"GLOB", 0x809, glob_body)]))
            off = end
            continue
        out.extend(chunk)
        off = end
    assert off == len(d)
    tmp = ESL + ".tmp"
    with open(tmp, "wb") as f:
        f.write(bytes(out))
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, ESL)
    print("VictoryEncore.esl: added GLOB 0x809 VE_DanceToken ->", len(out), "bytes")


def copy_standalone(src, dst):
    """Always write a real standalone copy; break any pre-existing hardlink."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst):
        st = os.stat(dst)
        if st.st_nlink == 1 and st.st_size == os.stat(src).st_size and not os.path.samefile(dst, src):
            return "exists"
    tmp = dst + ".ve_tmp"
    shutil.copyfile(src, tmp)
    os.replace(tmp, dst)
    return "copy"


def oar_config(token, title, priority):
    """LDA-R / Let's Dance Again selection: stage faction + global token."""
    return {
        "name": f"VE_{token}",
        "description": title,
        "priority": priority,
        "interruptible": True,
        "replaceOnEcho": True,
        "hasCustomBlendTimeOnInterrupt": True,
        "blendTimeOnInterrupt": 0.15,
        "conditions": [
            {
                "condition": "IsInFaction",
                "requiredVersion": "1.0.0.0",
                "Faction": {"pluginName": "VictoryEncore.esl", "formID": "80A"},
            },
            {
                "condition": "CompareValues",
                "requiredVersion": "1.0.0.0",
                "Value A": {"form": {"pluginName": "VictoryEncore.esl", "formID": "809"}},
                "Comparison": "==",
                "Value B": {"value": token},
            },
        ],
    }


def main():
    os.makedirs(OAR_ROOT, exist_ok=True)
    with open(os.path.join(OAR_ROOT, "config.json"), "w", encoding="utf-8") as f:
        json.dump({"name": "VictoryEncore Dances",
                   "description": "Ported Shake More / LDA-R dance animations",
                   "author": "VictoryEncore"}, f, ensure_ascii=False, indent=2)

    rows = []
    stats = {"copy": 0, "exists": 0}
    has_src = os.path.isdir(SRC)
    if has_src:
        for name in sorted(os.listdir(SRC)):
            p = os.path.join(SRC, name)
            if not os.path.isdir(p):
                continue
            sj = os.path.join(p, "song.json")
            if not os.path.exists(sj):
                continue
            info = json.load(open(sj, encoding="utf-8-sig"))
            token = int(info["token"])
            title = info.get("title", name)
            duration = float(info.get("duration", 0.0))
            sub = f"DS_{token}"
            dst_dir = os.path.join(OAR_ROOT, sub)
            os.makedirs(dst_dir, exist_ok=True)
            for sex in ("female", "male"):
                src_hkx = os.path.join(p, sex, "mt_idle.hkx")
                if not os.path.exists(src_hkx):
                    print("MISSING", src_hkx)
                    continue
                stats[copy_standalone(src_hkx, os.path.join(dst_dir, sex, "mt_idle.hkx"))] += 1
            rows.append(f"{token}|{title}|{duration:.3f}|{sub}")
        rows.sort(key=lambda r: int(r.split("|")[0]))
        os.makedirs(os.path.dirname(CATALOG), exist_ok=True)
        text = "# token|title|duration_sec|oar_submod\n" + "\n".join(rows) + "\n"
        open(CATALOG, "w", encoding="utf-8").write(text)
        shutil.copyfile(CATALOG, MOD_CATALOG)
    else:
        # Source pack already consumed; rebuild configs from the catalog.
        for line in open(CATALOG, encoding="utf-8"):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            cols = line.split("|")
            if len(cols) >= 4:
                rows.append(cols)
        print("Shake More source not present; regenerating OAR configs from dances.txt")

    # Unique high priority per submod: no same-priority conflicts and outranks
    # ordinary idle replacers while staying below INT32_MAX.
    for idx, cols in enumerate(rows):
        token, title, sub = int(cols[0]), cols[1], cols[3]
        dst_dir = os.path.join(OAR_ROOT, sub)
        os.makedirs(dst_dir, exist_ok=True)
        with open(os.path.join(dst_dir, "config.json"), "w", encoding="utf-8") as f:
            json.dump(oar_config(token, title, 2147483000 + idx), f, ensure_ascii=False, indent=2)

    patch_esl_add_dance_token()
    print("dances:", len(rows), "OAR configs; HKX copy stats:", stats)


if __name__ == "__main__":
    main()
