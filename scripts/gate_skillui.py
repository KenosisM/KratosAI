from pathlib import Path
import re, sys

root = Path(r"I:\kratos-skill+UI")
files = sorted((root / "src" / "Ext" / "Skill").glob("*.h")) + \
        sorted((root / "src" / "Ext" / "Skill").glob("*.cpp")) + \
        [root / "src" / "Hooks" / "SkillUIHook.cpp"]
inventory = root / "docs" / "SkillUI_IMPLEMENTED.md"

func_re = re.compile(r'^\s*(?:static\s+)?(?:inline\s+)?(?:virtual\s+)?'
                     r'(?:[\w:<>,\*&\s]+?)\s+([A-Za-z_]\w*)\s*\([^;]*\)\s*(?:const\s*)?(?:override\s*)?[{;]')
class_re = re.compile(r'^\s*(class|struct)\s+([A-Za-z_]\w*)')
hook_re = re.compile(r'DEFINE_HOOK\s*\(\s*(0x[0-9A-Fa-f]+)\s*,\s*([A-Za-z_]\w*)')

rows = []
for f in files:
    try:
        text = f.read_text(encoding="utf-8")
    except Exception:
        continue
    for i, line in enumerate(text.splitlines(), 1):
        m = class_re.match(line)
        if m:
            rows.append((f.name, i, "TYPE", m.group(2)))
            continue
        m = hook_re.search(line)
        if m:
            rows.append((f.name, i, "HOOK", f"{m.group(1)} {m.group(2)}"))
            continue
        m = func_re.match(line)
        if m and m.group(1) not in {"if", "for", "while", "switch", "return", "catch"}:
            rows.append((f.name, i, "FUNC", m.group(1)))

print("=== GATE SKILLUI FULL SCAN ===")
print(f"inventory: {inventory} exists={inventory.exists()}")
print(f"files: {len(files)} entries: {len(rows)}")
for kind in ("TYPE", "HOOK", "FUNC"):
    subset = [r for r in rows if r[2] == kind]
    print(f"\n-- {kind} ({len(subset)}) --")
    for fn, ln, k, name in subset:
        print(f"{fn}:{ln}: {name}")

kw = " ".join(sys.argv[1:]).strip().lower()
if kw:
    print(f"\n=== KEYWORD MATCH: {kw} ===")
    words = [w for w in re.split(r'[\s,]+', kw) if w]
    for fn, ln, kind, name in rows:
        hay = f"{fn} {name}".lower()
        if any(w in hay for w in words):
            print(f"MATCH {fn}:{ln}: {kind} {name}")
