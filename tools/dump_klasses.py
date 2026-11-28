#!/usr/bin/env python3
"""Parse Il2CppDumper dump.cs and print klass RVAs for NZL config.h.
Usage: python3 tools/dump_klasses.py dump.cs
"""
import re, sys

WANT = ["Game", "GameModel", "BattleModel", "BattleEntitiesModel",
        "WorldEntitiesModel", "BattleCameraModel"]

def main():
    if len(sys.argv) < 2:
        print("usage: dump_klasses.py dump.cs", file=sys.stderr); return 2
    text = open(sys.argv[1], encoding="utf-8", errors="ignore").read()
    for name in WANT:
        # Il2CppDumper emits:  // RVA: 0xXXXX  ... class Name
        m = re.search(r"//\s*RVA:\s*(0x[0-9A-Fa-f]+).*?class\s+" + re.escape(name) + r"\b",
                      text, re.S)
        print(f"{name}: {m.group(1) if m else 'NOT FOUND'}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
