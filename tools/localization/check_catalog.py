"""Validate the shipped translation files without rebuilding or rewriting them."""
from collections import Counter
import json
from pathlib import Path
import re
import sys


def unique(items):
    result = {}
    for key, value in items:
        if key in result:
            raise ValueError(f"duplicate translation: {key!r}")
        result[key] = value
    return result


def check(path):
    def parameters(value):
        return Counter(re.findall(r"%L?\d+|%n", value))

    def variables(value):
        return Counter(re.findall(r"\{[A-Za-z][\w.]*\}", value))

    entries = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique)
    for key, value in entries.items():
        if not isinstance(value, str) or not value:
            raise ValueError(f"missing translation: {key!r}")
        # A translation can name a timer variable when explaining it in
        # prose. Check actual templates when the source has variables.
        if (parameters(value) != parameters(key) or
                (variables(key) and variables(value) != variables(key))):
            raise ValueError(f"changed placeholders: {key!r}")
    return len(entries)


if __name__ == "__main__":
    folder = Path(__file__).resolve().parents[2] / "resources" / "i18n"
    files = [Path(p) for p in sys.argv[1:]] or sorted(folder.glob("*.json"))
    if not files:
        raise SystemExit("No translation catalogs found")
    for path in files:
        try:
            print(f"{path.name}: {check(path)} entries")
        except ValueError as exc:
            raise SystemExit(f"{path}: {exc}") from exc
