"""Generate VictoryEncore data assets from the user's VioLens ESL and Skyrim.esm.

Outputs (under data/):
  Sound/SFX/VictoryEncore/showcase.wav - ONE continuous track: 20s intro build-up
                                         flowing into 12s dance groove (120 BPM)
  SKSE/Plugins/VictoryEncore/killmoves.txt - ENAM event names from Violens AE.esl
  VictoryEncore.esl - SNDR (music) + IMAD (fade/dim) records
"""
import math
import os
import random
import re
import struct
import sys
import wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "data")
SOUND_DIR = os.path.join(DATA, "Sound", "SFX", "VictoryEncore")
SKSE_DATA_DIR = os.path.join(DATA, "SKSE", "Plugins", "VictoryEncore")
VIOLENS_ESL = r"E:/MO2（2.5.2）/AE-mods/VioLens - 杀戮框架/Violens AE.esl"
SKYRIM_ESM = r"E:/Skyrim Special Edition/Data/Skyrim.esm"


def u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def iter_records(data, start, end):
    off = start
    while off + 24 <= end:
        sig = data[off:off + 4]
        size = u32(data, off + 4)
        if size > end - off - 24:
            break
        yield off, sig, size, data[off + 24:off + 24 + size]
        off += 24 + size


def walk(data):
    for off, sig, size, body in iter_records(data, 0, len(data)):
        if sig == b"GRUP":
            yield from walk_range(data, off + 24, off + 24 + size)
        else:
            yield sig, u32(data, off + 12), body


def walk_range(data, start, end):
    for off, sig, size, body in iter_records(data, start, end):
        if sig == b"GRUP":
            yield from walk_range(data, off + 24, off + 24 + size)
        else:
            yield sig, u32(data, off + 12), body


def subrecords(body):
    out = []
    q = 0
    while q + 6 <= len(body):
        sig = body[q:q + 4]
        size = u16(body, q + 4)
        out.append((sig, body[q + 6:q + 6 + size]))
        q += 6 + size
    return out


def make_sub(sig, payload):
    return sig + struct.pack("<H", len(payload)) + payload


def make_record(sig, form_id, body, flags=0):
    return (sig + struct.pack("<I", len(body)) + struct.pack("<I", flags) +
            struct.pack("<I", form_id) + struct.pack("<HHI", 0, 44, 0) + body)


def make_group(label, records):
    body = b"".join(records)
    return (b"GRUP" + struct.pack("<I", len(body)) + label +
            struct.pack("<IHHI", 0, 44, 0, 0) + body)


def extract_killmove_events():
    """Read ENAM (animation event name) from every IDLE record in Violens AE.esl."""
    data = open(VIOLENS_ESL, "rb").read()
    events = []
    seen = set()
    for sig, _fid, body in walk(data):
        if sig != b"IDLE":
            continue
        for k, v in subrecords(body):
            if k == b"ENAM":
                name = v.rstrip(b"\0").decode("ascii", "replace")
                if name and name not in seen:
                    seen.add(name)
                    events.append(name)
    os.makedirs(SKSE_DATA_DIR, exist_ok=True)
    with open(os.path.join(SKSE_DATA_DIR, "killmoves.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(events) + "\n")
    print(f"killmoves.txt: {len(events)} ENAM events")
    return events


def get_vanilla_templates():
    """Pull exact vanilla SNDR / IMAD bodies so every required subrecord is present."""
    data = open(SKYRIM_ESM, "rb").read()
    wanted_sndr = "VOCShoutFXThrowVoice"
    wanted_imad = {
        "FadeToBlackImod": None,
        "FadeToBlackHoldImod": None,
        "NightingaleSubterfugeCastImod": None,
    }
    wanted_ligh = "MagicVoiceDismay03"
    wanted_fact = "PlayerFollowerFaction"
    sndr = None
    ligh = None
    fact = None
    # Direct record scan: Skyrim.esm contains compressed blocks that defeat a
    # purely sequential group walk; every target record is uncompressed.
    pos = 0
    while True:
        pos = data.find(b"EDID", pos)
        if pos < 0:
            break
        rec = pos - 24
        if rec >= 4 and data[rec:rec + 4] in (b"SNDR", b"IMAD", b"LIGH", b"FACT"):
            sig = data[rec:rec + 4]
            size = u32(data, rec + 4)
            body = data[rec + 24:rec + 24 + size]
            subs = subrecords(body)
            edid = next((v.rstrip(b"\0").decode("ascii", "replace")
                         for k, v in subs if k == b"EDID"), None)
            if sig == b"SNDR" and edid == wanted_sndr and sndr is None:
                sndr = subs
            elif sig == b"LIGH" and edid == wanted_ligh and ligh is None:
                ligh = subs
            elif sig == b"IMAD" and edid in wanted_imad and wanted_imad[edid] is None:
                wanted_imad[edid] = subs
            elif sig == b"FACT" and edid == wanted_fact and fact is None:
                fact = subs
            if (sndr is not None and ligh is not None and fact is not None and
                    all(v is not None for v in wanted_imad.values())):
                break
        pos += 4
    if sndr is None or ligh is None or fact is None or any(v is None for v in wanted_imad.values()):
        raise RuntimeError("Failed to extract vanilla SNDR/IMAD/LIGH/FACT templates")
    return sndr, wanted_imad, ligh, fact


def edit_sub(subs, key, payload):
    return [(k, payload if k == key else v) for k, v in subs]


def set_dnam_float(dnam, offset, value):
    return dnam[:offset] + struct.pack("<f", value) + dnam[offset + 4:]


def set_dnam_u32(dnam, offset, value):
    return dnam[:offset] + struct.pack("<I", value) + dnam[offset + 4:]


def keyframes(keys):
    return b"".join(struct.pack("<5f", *k) for k in keys)


def sanitize_edid(stem):
    return "".join(c if c.isalnum() else "_" for c in stem)


def music_edid(name):
    low = name.lower()
    if low == "showcase.wav":
        return "VE_ShowcaseMusic"
    m = re.match(r"^track_([0-9]{1,3})\.wav$", low)
    if m:
        num = m.group(1)
        if len(num) < 2:
            num = "0" + num
        return "VE_Music_" + num
    stem = os.path.splitext(name)[0]
    return "VE_Music_" + sanitize_edid(stem)


def build_esl(sndr_subs, imad_templates, ligh_subs, fact_subs):
    records = []

    def sndr(fid, edid, rel_path):
        subs = edit_sub(sndr_subs, b"EDID", edid.encode("ascii") + b"\0")
        subs = edit_sub(subs, b"ANAM", rel_path.encode("ascii") + b"\0")
        body = b"".join(make_sub(k, v) for k, v in subs)
        return make_record(b"SNDR", fid, body)

    sound_records = []
    sound_records.append(sndr(0x000, "VE_ShowcaseMusic", "Data\\Sound\\SFX\\VictoryEncore\\showcase.wav"))
    used_edids = {"VE_ShowcaseMusic"}
    existing = sorted(f for f in os.listdir(SOUND_DIR) if f.lower().endswith(".wav")) \
        if os.path.isdir(SOUND_DIR) else []
    # 16 ready-to-use slots: drop any WAV as track_01.wav .. track_16.wav,
    # no ESL rebuild needed. Additional arbitrary names get their own SNDR
    # when running build_assets.py --esl-only.
    slots = [f"track_{i:02d}.wav" for i in range(1, 17)] + existing
    for idx, name in enumerate(slots):
        if len(sound_records) >= 64:
            break
        edid = music_edid(name)
        if edid in used_edids:
            continue
        used_edids.add(edid)
        rel = "Data\\Sound\\SFX\\VictoryEncore\\" + name
        sound_records.append(sndr(0x100 + idx, edid, rel))
    records.extend(sound_records)

    def imad(fid, edid, template, mutate):
        subs = list(template)
        subs = edit_sub(subs, b"EDID", edid.encode("ascii") + b"\0")
        subs = [(k, mutate(k, v)) for k, v in subs]
        body = b"".join(make_sub(k, v) for k, v in subs)
        return make_record(b"IMAD", fid, body)

    # 1) Quick full blackout: 0 -> opaque black at 25% of 0.6s, hold to end.
    def mutate_blackout(k, v):
        if k == b"DNAM":
            v = set_dnam_float(v, 0x04, 0.6)     # duration
            v = set_dnam_u32(v, 0xEC, 3)         # fadeColor key count
            v = v[:0] + b"\x00" + v[1:]          # animatable = false
        elif k == b"NAM3":
            v = keyframes([
                (0.0, 0.0, 0.0, 0.0, 0.0),
                (0.25, 0.0, 0.0, 0.0, 1.0),
                (1.0, 0.0, 0.0, 0.0, 1.0),
            ])
        return v

    records.append(imad(0x002, "VE_Blackout", imad_templates["FadeToBlackImod"], mutate_blackout))

    # 2) Fade up from black into the lit stage.
    def mutate_fadeup(k, v):
        if k == b"DNAM":
            v = set_dnam_float(v, 0x04, 0.8)
            v = set_dnam_u32(v, 0xEC, 2)
            v = v[:0] + b"\x00" + v[1:]
        elif k == b"NAM3":
            v = keyframes([
                (0.0, 0.0, 0.0, 0.0, 1.0),
                (1.0, 0.0, 0.0, 0.0, 0.0),
            ])
        return v

    records.append(imad(0x003, "VE_FadeUp", imad_templates["FadeToBlackHoldImod"], mutate_fadeup))

    # 3) Stage dim: darken world + magenta/violet tint so stage lights pop.
    def mutate_stagedim(k, v):
        if k == b"DNAM":
            v = set_dnam_float(v, 0x04, 30.0)
            v = v[:0] + b"\x00" + v[1:]
            # cinematic: saturation mult/add, brightness mult/add, contrast mult/add
            v = set_dnam_float(v, 0x90, 0.85)  # saturation mult
            v = set_dnam_float(v, 0x98, 0.42)  # brightness mult
            v = set_dnam_float(v, 0xA0, 1.18)  # contrast mult
        elif k == b"TNAM":
            v = keyframes([
                (0.0, 0.72, 0.20, 0.95, 0.42),
                (1.0, 0.72, 0.20, 0.95, 0.42),
            ])
        elif k == b"NAM3":
            v = keyframes([
                (0.0, 0.0, 0.0, 0.0, 0.0),
                (1.0, 0.0, 0.0, 0.0, 0.0),
            ])
        return v

    records.append(imad(0x004, "VE_StageDim", imad_templates["NightingaleSubterfugeCastImod"], mutate_stagedim))

    # 4) Short transition flash/blackout between killmove segments.
    def mutate_cut(k, v):
        if k == b"DNAM":
            v = set_dnam_float(v, 0x04, 0.24)
            v = set_dnam_u32(v, 0xEC, 3)
            v = v[:0] + b"\x00" + v[1:]
        elif k == b"NAM3":
            v = keyframes([
                (0.0, 0.0, 0.0, 0.0, 0.0),
                (0.35, 0.02, 0.0, 0.04, 1.0),
                (0.72, 0.02, 0.0, 0.04, 0.0),
            ])
        return v

    records.append(imad(0x005, "VE_KillCut", imad_templates["FadeToBlackImod"], mutate_cut))

    def ligh(fid, edid, rgb, radius):
        subs = edit_sub(ligh_subs, b"EDID", edid.encode("ascii") + b"\0")
        def fix(k, v):
            if k == b"DATA":
                v = struct.pack("<i", -1) + struct.pack("<I", radius) + \
                    bytes([int(rgb[0] * 255), int(rgb[1] * 255), int(rgb[2] * 255), 0]) + \
                    struct.pack("<I", 0x1) + v[16:]  # kDynamic, no shadow
            elif k == b"FNAM":
                v = struct.pack("<f", 1.0)
            return v
        subs = [(k, fix(k, v)) for k, v in subs]
        body = b"".join(make_sub(k, v) for k, v in subs)
        return make_record(b"LIGH", fid, body)

    records.append(ligh(0x006, "VE_StageKey", (0.72, 0.20, 0.95), 900))
    records.append(ligh(0x007, "VE_StageRim", (0.20, 0.75, 1.00), 700))
    records.append(ligh(0x008, "VE_StageFill", (1.00, 0.25, 0.70), 700))

    # Dedicated faction marking active stage performers (player/followers/killer)
    # so OAR's IsInFaction condition never leaks the dance to random NPCs.
    fact_recs = []
    fsubs = edit_sub(fact_subs, b"EDID", b"VE_StagePerformer\0")
    fsubs = [(k, b"\0" * len(v) if k in (b"DATA", b"CRVA", b"VENV") else v)
             for k, v in fsubs]
    fact_recs.append(make_record(b"FACT", 0x80A, b"".join(make_sub(k, v) for k, v in fsubs)))

    groups = [
        make_group(b"SNDR", sound_records),
        make_group(b"IMAD", records[len(sound_records):len(sound_records) + 4]),
        make_group(b"LIGH", records[len(sound_records) + 4:]),
        make_group(b"FACT", fact_recs),
    ]
    total_records = len(records) + len(fact_recs)
    tes4_body = b"".join([
        make_sub(b"HEDR", struct.pack("<fii", 1.71, total_records, 0x800)),
        make_sub(b"CNAM", "VictoryEncore - Combat Victory Dance".encode("utf-8") + b"\0"),
        make_sub(b"MAST", b"Skyrim.esm\0"),
        make_sub(b"DATA", b"\0" * 8),
    ])
    tes4 = make_record(b"TES4", 0, tes4_body, flags=0x200)
    out = tes4 + b"".join(groups)
    path = os.path.join(DATA, "VictoryEncore.esl")
    with open(path, "wb") as f:
        f.write(out)
    print(f"VictoryEncore.esl: {len(out)} bytes, {total_records} records, {len(sound_records)} SNDR")


def synth_wav(path, duration, bpm, kind):
    """Pure-Python demo music: 120 BPM build-up intro / loopable dance groove."""
    rate = 22050
    total = int(rate * duration)
    beat = 60.0 / bpm
    rng = random.Random(42)
    samples = [0.0] * total

    def add(start, length, fn):
        i0 = int(start * rate)
        n = int(length * rate)
        for i in range(max(0, i0), min(total, i0 + n)):
            t = (i - i0) / rate
            samples[i] += fn(t, length)

    def kick(t, _l):
        env = math.exp(-t * 14.0)
        freq = 48.0 + 95.0 * math.exp(-t * 28.0)
        return 0.55 * env * math.sin(2 * math.pi * freq * t)

    def snare(t, _l):
        env = math.exp(-t * 22.0)
        return 0.24 * env * (rng.uniform(-1, 1) * 0.65 + math.sin(2 * math.pi * 185 * t) * 0.35)

    def hat(t, _l):
        return 0.10 * math.exp(-t * 55.0) * rng.uniform(-1, 1)

    def tone(freq, amp, decay):
        def f(t, _l):
            return amp * math.exp(-t * decay) * (
                math.sin(2 * math.pi * freq * t) + 0.25 * math.sin(4 * math.pi * freq * t))
        return f

    if kind in ("showcase", "intro"):
        # Intro build-up: beat layers in, pitch rises, noise swells into the drop.
        # For "showcase" this occupies the first intro_len seconds of ONE file.
        intro_len = 20.0 if kind == "showcase" else duration
        intro_samples = int(intro_len * rate)
        nbeats = int(intro_len / beat)
        for b in range(nbeats):
            t0 = b * beat
            prog = t0 / intro_len
            # Quiet, gradually rising build-up so the 20s drop is unmistakable
            # to the plugin's automatic intro detector.
            if b % 2 == 0:
                add(t0, 0.25, lambda t, l, p=prog: kick(t, l) * (0.14 + 0.24 * p))
            if prog > 0.35 and b % 2 == 1:
                add(t0, 0.16, lambda t, l: snare(t, l) * 0.45)
            if prog > 0.55:
                add(t0 + beat * 0.5, 0.06, lambda t, l: hat(t, l) * 0.45)
            if prog > 0.20:
                freq = 110.0 * (2 ** ((b % 8) / 12.0)) * (1.0 + 0.6 * prog)
                add(t0, beat * 0.9, tone(freq, 0.04 + 0.05 * prog, 4.0))
        # continuous rising noise/whoosh, ending smoothly at intro_len
        for i in range(min(total, intro_samples)):
            t = i / rate
            p = t / intro_len
            samples[i] += (p ** 2.4) * 0.035 * rng.uniform(-1, 1)
        # drop impact on the downbeat where the dance begins (no gap / no cut)
        add(intro_len - 0.04, 0.6, tone(55.0, 0.16, 5.0))
        add(intro_len, 0.26, lambda t, l: kick(t, l) * 1.15)

    if kind in ("showcase", "dance"):
        # 4/4 dance groove. For "showcase" it runs from intro_len to the end,
        # on the same sample buffer so the music is never split or restarted.
        start = 20.0 if kind == "showcase" else 0.0
        nbeats = int((duration - start) / beat)
        notes = [220.0, 261.63, 293.66, 329.63, 293.66, 261.63, 246.94, 220.0]
        for b in range(nbeats):
            t0 = start + b * beat
            if b > 0:
                add(t0, 0.26, lambda t, l: kick(t, l) * 1.15)
            if b % 2 == 1:
                add(t0, 0.18, lambda t, l: snare(t, l) * 1.2)
            for s in range(4):
                add(t0 + s * beat / 4.0, 0.05, lambda t, l: hat(t, l) * 1.2)
            add(t0, beat * 0.8, tone(notes[b % len(notes)] * 0.5, 0.22, 5.0))
            add(t0 + beat * 0.5, beat * 0.45, tone(notes[(b + 2) % len(notes)] * 2, 0.10, 8.0))
            add(t0, beat * 0.8, tone(notes[b % len(notes)] * 0.25, 0.16, 3.5))

    # soft-clip + fade edges
    for i in range(total):
        v = math.tanh(samples[i] * 1.15)
        fade = min(1.0, i / (rate * 0.03), (total - 1 - i) / (rate * 0.03))
        samples[i] = max(-1.0, min(1.0, v * fade))

    os.makedirs(os.path.dirname(path), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(b"".join(struct.pack("<h", int(s * 30000)) for s in samples))
    print(f"{os.path.basename(path)}: {duration:.1f}s @ {bpm} BPM, {os.path.getsize(path)} bytes")


def main():
    esl_only = "--esl-only" in sys.argv
    events = extract_killmove_events()
    sndr, imad, ligh, fact = get_vanilla_templates()
    build_esl(sndr, imad, ligh, fact)
    if esl_only:
        print("ESL-only mode: existing WAV files untouched")
        return
    # Never delete, rename or overwrite any WAV in Sound/SFX/VictoryEncore/.
    # User-provided music is authoritative; this tool only builds records.
    # sanity: check ESL parses cleanly (GRUP size = sum of child record sizes)
    d = open(os.path.join(DATA, "VictoryEncore.esl"), "rb").read()
    off = 0
    types = []
    while off + 24 <= len(d):
        sig = d[off:off + 4]
        sz = u32(d, off + 4)
        types.append(sig.decode("ascii", "replace"))
        end = off + 24 + sz
        if sig == b"GRUP":
            co = off + 24
            while co < end:
                assert co + 24 <= end
                co += 24 + u32(d, co + 4)
            assert co == end, (co, end)
        off = end
    assert off == len(d), (off, len(d))
    print("ESL top-level:", types)
    print("Sample killmove events:", events[:5])


if __name__ == "__main__":
    main()
