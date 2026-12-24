"""Verify the deployed Noctis download against GitHub's latest stable release."""

import argparse
import hashlib
from html.parser import HTMLParser
import json
from pathlib import Path
import re
import subprocess
import tempfile

SITE = "https://mist10x.github.io/Chatterino-Noctis/"
LATEST = "https://api.github.com/repos/Mist10X/Chatterino-Noctis/releases/latest"
ROOT = "assets/downloads/"


def check(ok, message):
    if not ok:
        raise ValueError(message)


def fetch(url):
    # No redirect following. A landing page instead of the binary is a failure.
    with tempfile.TemporaryDirectory() as temporary:
        path = Path(temporary) / "download"
        result = subprocess.run(
            ["curl", "-q", "--fail", "--silent", "--show-error", "--retry", "2",
             "--max-time", "180", "--user-agent", "Noctis-release-check",
             "--header", "Cache-Control: no-cache", "--output", str(path),
             "--write-out", "%{http_code}", url],
            check=True, capture_output=True, text=True,
        )
        check(result.stdout == "200", f"{url} returned HTTP {result.stdout}")
        return path.read_bytes()


class Buttons(HTMLParser):
    def __init__(self):
        super().__init__()
        self.installers = []
        self.checksums = []
        self.versions = []
        self.in_version = False

    def handle_starttag(self, tag, attrs):
        values = dict(attrs)
        if "data-release-version" in values:
            self.in_version = True
        if tag == "a":
            link = (values.get("href"), values.get("download"))
            if "data-release-installer" in values:
                self.installers.append(link)
            if "data-release-checksums" in values:
                self.checksums.append(link)

    def handle_data(self, data):
        if self.in_version and data.strip():
            self.versions.append(data.strip())

    def handle_endtag(self, tag):
        self.in_version = False


def verify(version, get=fetch):
    check(re.fullmatch(r"\d+\.\d+\.\d+", version), "Expected X.Y.Z")
    release = json.loads(get(LATEST))
    check(not release["prerelease"] and not release["draft"], "Expected a stable published release")
    check(release["tag_name"] == "v" + version,
          f"Latest release is {release['tag_name']}, expected v{version}")
    # v2.3.0 predates the website link requirement.
    if version != "2.3.0":
        check(SITE in (release.get("body") or ""), "Missing website link in the release notes")
    name = f"ChatterinoNoctis-Setup-{version}.exe"
    sums = f"SHA256SUMS-{version}.txt"
    assets = [a for a in release["assets"] if a["name"] == name]
    check(len(assets) == 1, "Missing or duplicate installer on GitHub")
    asset = assets[0]
    digest = (asset.get("digest") or "").removeprefix("sha256:")
    check(re.fullmatch("[a-f0-9]{64}", digest) and asset["size"] > 0, "Invalid GitHub asset metadata")

    page = Buttons()
    page.feed(get(SITE).decode("utf-8"))
    page.close()
    check(page.versions == [f"Версия {version}"], "Stale version in the page without JavaScript")
    check(page.installers == [(ROOT + name, name)] * 2, "Wrong installer button(s)")
    check(page.checksums == [(ROOT + sums, sums)], "Wrong checksum link")
    base = SITE + ROOT
    manifest = json.loads(get(base + "latest.json"))
    for key, expected in {"version": version, "installer": name, "checksums": sums,
                          "size": asset["size"], "sha256": digest}.items():
        check(manifest.get(key) == expected, f"Incorrect {key} in latest.json")
    query = "?v=" + version
    checksum = get(base + sums + query).decode("utf-8-sig").split()
    check(checksum == [digest, name], "Invalid SHA256SUMS on the site")
    # Check the normal JavaScript URL and the static fallback independently.
    for url in (base + name + query, base + name):
        data = get(url)
        check(len(data) == asset["size"], f"Truncated or stale installer at {url}")
        check(hashlib.sha256(data).hexdigest() == digest, f"SHA-256 mismatch at {url}")
        print(f"OK {url} ({len(data)} bytes)")
    print(f"OK v{version}, both buttons, manifest and SHA-256 {digest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True, help="Expected stable version, e.g. 2.3.1")
    try:
        verify(parser.parse_args().version)
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.stderr.strip() or str(error)) from error
    except (ValueError, KeyError, OSError) as error:
        raise SystemExit(f"Verification failed: {error}") from error
