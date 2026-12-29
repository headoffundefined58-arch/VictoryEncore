"""Port Shake More / LDA-R dance HKX packs into VictoryEncore's OAR namespace.

- Source packs: <MOD>/Shake More/DS_<token> - <title>/{female,male}/mt_idle.hkx
- Target: <MOD>/meshes/actors/character/animations/OpenAnimationReplacer/
          VictoryEncoreDances/DS_<token>/{config.json,female/mt_idle.hkx,male/mt_idle.hkx}
- Selection condition uses GLOB VE_DanceToken in VictoryEncore.esl
  (pluginName + local formID, load-order independent). HKX files are real
  standalone copies so the mod does not depend on NTFS hardlinks or on the
  original "Shake More" source folder being present.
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
            # HEDR: version(4), numRecords(4), nextObjectID(4)
            hed = chunk.find(b"HEDR")
            assert hed >= 0
            n = u32(chunk, hed + 6 + 4)
            struct.pack_into("<I", chunk, hed + 6 + 4, n + 1)
            out.extend(chunk)
            glob_body = (make_sub(b"EDID", b"VE_DanceToken\0") +
                         make_sub(b"FNAM", b"f") +
                         make_sub(b"FLTV", struct.pack("<f", 0.0)))
            rec = make_record(b"GLOB", 0x809, glob_body)
            out.extend(make_group(b"GLOB", [rec]))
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
    mod_esl = os.path.join(MOD, "VictoryEncore.esl")
    try:
        with open(mod_esl, "wb") as f:
            f.write(bytes(out))
    except PermissionError:
        staged = os.path.join(REPO, "staged", "VictoryEncore.esl")
        os.makedirs(os.path.dirname(staged), exist_ok=True)
        with open(staged, "wb") as f:
            f.write(bytes(out))
        print("MOD ESL locked (game running?); staged copy ->", staged)
    print("VictoryEncore.esl: added GLOB 0x809 VE_DanceToken ->", len(out), "bytes")


def copy_standalone(src, dst):
    """Always write a real standalone copy; break any pre-existing hardlink
    via atomic replace (no bulk-delete on existing files)."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst):
        st = os.stat(dst)
        if st.st_nlink == 1 and st.st_size == os.stat(src).st_size and not os.path.samefile(dst, src):
            return "exists"
    tmp = dst + ".ve_tmp"
    shutil.copyfile(src, tmp)
    os.replace(tmp, dst)
    return "copy"


def main():
    os.makedirs(OAR_ROOT, exist_ok=True)
    with open(os.path.join(OAR_ROOT, "config.json"), "w", encoding="utf-8") as f:
        json.dump({"name": "VictoryEncore Dances",
                   "description": "Ported Shake More / LDA-R dance animations",
                   "author": "VictoryEncore"}, f, ensure_ascii=False, indent=2)

    rows = []
    stats = {"copy": 0, "exists": 0}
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

        cfg = {
            "name": f"VE_{token}",
            "description": title,
            "priority": 2147483647,
            "interruptible": True,
            "conditions": [
                {
                    "condition": "CompareValues",
                    "requiredVersion": "1.0.0.0",
                    "Value A": {"form": {"pluginName": "VictoryEncore.esl", "formID": "809"}},
                    "Comparison": "==",
                    "Value B": {"value": token},
                },
                {
                    "condition": "OR",
                    "requiredVersion": "1.0.0.0",
                    "Conditions": [
                        {
                            "condition": "IsActorBase",
                            "requiredVersion": "1.0.0.0",
                            "Actor base": {"pluginName": "Skyrim.esm", "formID": "7"}
                        },
                        {
                            "condition": "IsInFaction",
                            "requiredVersion": "1.0.0.0",
                            "Faction": {"pluginName": "VictoryEncore.esl", "formID": "80A"}
                        }
                    ]
                }
            ],
        }
        with open(os.path.join(dst_dir, "config.json"), "w", encoding="utf-8") as f:
            json.dump(cfg, f, ensure_ascii=False, indent=2)

        for sex in ("female", "male"):
            src_hkx = os.path.join(p, sex, "mt_idle.hkx")
            if not os.path.exists(src_hkx):
                print("MISSING", src_hkx)
                continue
            mode = copy_standalone(src_hkx, os.path.join(dst_dir, sex, "mt_idle.hkx"))
            stats[mode] += 1
        rows.append(f"{token}|{title}|{duration:.3f}|{sub}")

    os.makedirs(os.path.dirname(CATALOG), exist_ok=True)
    header = "# token|title|duration_sec|oar_submod\n"
    text = header + "\n".join(rows) + "\n"
    open(CATALOG, "w", encoding="utf-8").write(text)
    shutil.copyfile(CATALOG, MOD_CATALOG)
    patch_esl_add_dance_token()
    print("dances.txt:", len(rows), "entries; HKX copy stats:", stats)


if __name__ == "__main__":
    main()
