"""Export the installed LDA / Let's Dance Again dance catalog for VictoryEncore.

VictoryEncore.dll is a playback framework only: it drives LDA's stock
DanceStudioData.esl selector (GLOB 0x800 DanceStudioSelectedSong,
FACT 0x802 DanceStudioParticipants) and lets LDA's own OAR submods
(`OpenAnimationReplacer/Dance Studio/DS_<token> - <title>/`) play the
dance HKX files. This script never creates or modifies OAR configs,
ESL records, HKX files or music files.
"""
import json
import os
import shutil

LDA = r"E:/MO2（2.5.2）/AE-mods/LDA/meshes/actors/character/animations/OpenAnimationReplacer/Dance Studio"
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CATALOG = os.path.join(REPO, "data", "SKSE", "Plugins", "VictoryEncore", "dances.txt")
MOD_CATALOG = r"E:/MO2（2.5.2）/AE-mods/VictoryEncore - 胜利谢幕/SKSE/Plugins/VictoryEncore/dances.txt"


def main():
    if not os.path.isdir(LDA):
        print("LDA Dance Studio not found:", LDA)
        return
    rows = []
    for name in sorted(os.listdir(LDA)):
        p = os.path.join(LDA, name)
        if not os.path.isdir(p) or not name.startswith("DS_"):
            continue
        sj = os.path.join(p, "song.json")
        if not os.path.exists(sj):
            continue
        info = json.load(open(sj, encoding="utf-8-sig"))
        token = int(info["token"])
        title = info.get("title", name)
        duration = float(info.get("duration", 0.0))
        sub = info.get("oarSubmod", "DS_" + str(token))
        rows.append(f"{token}|{title}|{duration:.3f}|{sub}")
    rows.sort(key=lambda r: int(r.split("|")[0]))
    os.makedirs(os.path.dirname(CATALOG), exist_ok=True)
    text = "# token|title|duration_sec|oar_submod (LDA catalog, read-only)\n" + "\n".join(rows) + "\n"
    open(CATALOG, "w", encoding="utf-8").write(text)
    if os.path.isdir(os.path.dirname(MOD_CATALOG)):
        shutil.copyfile(CATALOG, MOD_CATALOG)
    print("Exported", len(rows), "LDA dances to dances.txt (no OAR/ESL/HKX/WAV changes)")


if __name__ == "__main__":
    main()
