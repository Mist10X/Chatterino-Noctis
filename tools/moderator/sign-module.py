"""Create/sign the Noctis Moderator manifest. Never pushes or publishes.

The signing key is stored encrypted with Windows per-user DPAPI, outside the repo.
Requires Python 3 and an OpenSSL 3 executable on PATH.
"""
import argparse
import base64
import hashlib
import ctypes
from ctypes import wintypes
import datetime as dt
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


class Blob(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("data", ctypes.POINTER(ctypes.c_ubyte))]


def dpapi(data, protect):
    buf = (ctypes.c_ubyte * len(data)).from_buffer_copy(data)
    source = Blob(len(data), buf)
    out = Blob()
    crypt = ctypes.windll.crypt32
    crypt.CryptProtectData.argtypes = [ctypes.POINTER(Blob), wintypes.LPCWSTR,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(Blob)]
    crypt.CryptUnprotectData.argtypes = [ctypes.POINTER(Blob), ctypes.c_void_p,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(Blob)]
    ctypes.windll.kernel32.LocalFree.argtypes = [ctypes.c_void_p]
    ctypes.windll.kernel32.LocalFree.restype = ctypes.c_void_p
    if protect:
        ok = crypt.CryptProtectData(ctypes.byref(source), "Noctis Moderator signing key",
                                     None, None, None, 1, ctypes.byref(out))
    else:
        ok = crypt.CryptUnprotectData(ctypes.byref(source), None,
                                       None, None, None, 1, ctypes.byref(out))
    if not ok:
        raise ctypes.WinError()
    try:
        return ctypes.string_at(out.data, out.size)
    finally:
        ctypes.windll.kernel32.LocalFree(out.data)


def run(*args, data=None):
    return subprocess.run(["openssl", *args], input=data,
                          capture_output=True, check=True).stdout


def b64(data):
    return base64.b64encode(data).decode("ascii")


def public_key(pem):
    der = run("pkey", "-pubout", "-outform", "DER", data=pem)
    if len(der) != 44 or der[:12] != bytes.fromhex("302a300506032b6570032100"):
        raise ValueError("not an Ed25519 key")
    return der[-32:]


def sign(pem, payload, private_dir):
    # OpenSSL Ed25519 needs seekable input. The transient key stays under the
    # user's private AppData directory and is removed on normal exit.
    with tempfile.TemporaryDirectory(prefix="sign-", dir=private_dir) as path:
        folder = Path(path)
        key = folder / "key.pem"
        message = folder / "payload.bin"
        key.write_bytes(pem)
        message.write_bytes(payload)
        return run("pkeyutl", "-sign", "-rawin", "-inkey", str(key),
                   "-in", str(message))


def validate_twitch_ids(ids, field):
    if (not isinstance(ids, list) or len(ids) > 500 or
            not all(isinstance(uid, str) and re.fullmatch(r"[1-9][0-9]{0,19}", uid)
                    for uid in ids)):
        raise ValueError(f"{field} must contain at most 500 numeric Twitch IDs")


def access_fields(spec):
    ids = spec["allowed_twitch_ids"]
    validate_twitch_ids(ids, "allowed_twitch_ids")
    fields = {"allowed_twitch_ids": sorted(set(ids))}
    if "access_mode" not in spec and "revoked_twitch_ids" not in spec:
        return fields
    if spec.get("access_mode") != "open" or "revoked_twitch_ids" not in spec:
        raise ValueError("An open access policy requires both access_mode and revoked_twitch_ids")
    revoked = spec["revoked_twitch_ids"]
    validate_twitch_ids(revoked, "revoked_twitch_ids")
    if len(set(revoked)) != len(revoked) or set(revoked).intersection(ids):
        raise ValueError("Revoked IDs must be unique and absent from the legacy allowlist")
    return dict(fields, access_mode="open", revoked_twitch_ids=sorted(revoked))


def select_engine(spec, previous):
    """No executable source paths are accepted from the signing spec."""
    if spec.get("engine") == "noctis-native-v1":
        return "noctis-native-v1"
    if spec.get("engine") != "legacy-compatible-v1":
        raise ValueError("Unsupported policy engine")
    envelope = json.loads(previous.read_text(encoding="utf-8"))
    raw = base64.b64decode(envelope["payload"], validate=True)
    source = json.loads(raw)["engine"]
    if hashlib.sha256(source.encode("utf-8")).hexdigest() != (
        "840f48481d27b38adfad7358c521fc49300177bcc6d9b432fa11e565f6be5f7f"
    ):
        raise ValueError("The published compatibility engine has changed")
    return source


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--init-key", action="store_true")
    parser.add_argument("--key-dir", type=Path, default=Path(os.environ["LOCALAPPDATA"])/"NoctisModeratorSigning")
    parser.add_argument("--spec", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    args.key_dir.mkdir(parents=True, exist_ok=True)
    key_file = args.key_dir / "ed25519.dpapi"
    if args.init_key:
        if key_file.exists():
            raise SystemExit("Signing key already exists; refusing to replace it.")
        pem = run("genpkey", "-algorithm", "ED25519")
        with key_file.open("xb") as f:
            f.write(dpapi(pem, True))
        print("Public key (base64):", b64(public_key(pem)))
        return
    if not args.spec or not args.output:
        parser.error("--spec and --output required")
    spec = json.loads(args.spec.read_text(encoding="utf-8"))
    access = access_fields(spec)
    source = select_engine(spec, args.spec.resolve().parents[2] / "moderator" / "module.json")
    pem = dpapi(key_file.read_bytes(), False)
    now = dt.datetime.now(dt.timezone.utc).replace(microsecond=0)
    payload = dict(schema=1, revision=spec["revision"], module_version=spec["module_version"],
                   issued_at=now.isoformat(), expires_at=(now+dt.timedelta(days=90)).isoformat(),
                   engine=source,
                   min_cooldown_seconds=spec["min_cooldown_seconds"],
                   max_rules=spec["max_rules"])
    payload.update(access)
    if "min_channel_cooldown_seconds" in spec:
        floor = spec["min_channel_cooldown_seconds"]
        if type(floor) is not int or not 0 <= floor <= 300:
            raise ValueError("Invalid channel cooldown floor")
        payload["min_channel_cooldown_seconds"] = floor
    raw = json.dumps(payload, ensure_ascii=False, separators=(",", ":"), sort_keys=True).encode("utf-8")
    signed = dict(payload=b64(raw), signature=b64(sign(pem, raw, args.key_dir)))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(signed, indent=2)+"\n", encoding="utf-8")
    print("Signed open access revision" if "access_mode" in access else "Signed legacy revision",
          spec["revision"])


if __name__ == "__main__":
    main()
