"""Sign a local independent Moderator extension; never publishes anything."""
import argparse
import importlib.util
import json
import os
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--spec", type=Path, required=True)
parser.add_argument("--output", type=Path, required=True)
parser.add_argument("--key-dir", type=Path,
                    default=Path(os.environ["LOCALAPPDATA"]) / "NoctisModeratorSigning")
parser.add_argument("--signer-script", type=Path,
                    default=Path(__file__).with_name("sign-module.py"))
args = parser.parse_args()
payload = json.loads(args.spec.read_text(encoding="utf-8"))
api = payload.get("host_api")
required = {"type", "schema", "host_api", "revision", "version",
            "labels", "pages", "reward_actions"}
optional = ({"layout"} if api >= 2 else set()) | ({"word_matchers"} if api == 3 else set())
assert payload["type"] == "noctis-moderator-extension"
assert payload["schema"] == 1 and type(api) is int and api in (1, 2, 3)
assert required <= set(payload) <= required | optional
raw = json.dumps(payload, ensure_ascii=False, separators=(",", ":"), sort_keys=True).encode("utf-8")
assert len(raw) <= 80 * 1024
spec = importlib.util.spec_from_file_location("sign_module", args.signer_script)
signer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(signer)
pem = signer.dpapi((args.key_dir / "ed25519.dpapi").read_bytes(), False)
assert signer.b64(signer.public_key(pem)) == "3GB9OcyrH3zdcuR5xZAkeoyhQgO1AhhHpsJmWnU8owM="
signed = {"payload": signer.b64(raw), "signature": signer.b64(signer.sign(pem, raw, args.key_dir))}
del pem
args.output.parent.mkdir(parents=True, exist_ok=True)
with args.output.open("x", encoding="utf-8") as f:
    json.dump(signed, f, ensure_ascii=False, indent=2)
    f.write("\n")
print("Signed extension", payload["version"], "revision", payload["revision"])
