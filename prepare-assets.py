"""Use content-addressed asset URLs so older browser caches stay compatible."""

from hashlib import sha256
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parent
PAGE = ROOT / "index.html"
ASSETS = (
    "style.css", "main.css", "usercard.css", "usercard-chat.css", "usercard-data.js",
    "site.js", "release.js", "window-demo.js",
)


def prepare() -> None:
    original = html = PAGE.read_text(encoding="utf-8")
    for filename in ASSETS:
        source = ROOT / filename
        pattern = rf'(?<=")(?:assets/)?{re.escape(source.stem)}(?:\.[0-9a-f]{{12}})?{re.escape(source.suffix)}(?=")'
        if not re.search(pattern, html):
            continue
        content = source.read_text(encoding="utf-8").encode("utf-8")
        fingerprint = sha256(content).hexdigest()[:12]
        relative = f"assets/{source.stem}.{fingerprint}{source.suffix}"
        destination = ROOT / relative
        if not destination.exists():
            destination.write_bytes(content)
        elif destination.read_text(encoding="utf-8").encode("utf-8") != content:
            raise RuntimeError(f"Existing versioned asset differs: {relative}")
        html = re.sub(pattern, relative, html)
        print(relative)
    if original != html:
        PAGE.write_text(html, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    prepare()
