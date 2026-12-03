"""Acquire the selected official Windows64 CEF archive; never install host tools."""

import argparse
import hashlib
import json
import re
import tarfile
import tempfile
import urllib.parse
import urllib.request
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INDEX = "https://cef-builds.spotifycdn.com/index.json"
PATTERN = r"(\d+)\.(\d+)\.(\d+)\+g([0-9a-f]+)\+chromium-([\d.]+)"


def request(url):
    return urllib.request.urlopen(
        urllib.request.Request(url, headers={"User-Agent": "CustomBrowser-P0-A"}),
        timeout=90,
    )


def verify(path, record):
    sums = {name: hashlib.new(name) for name in ("sha1", "sha256")}
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            for digest in sums.values():
                digest.update(chunk)
    actual = {name: value.hexdigest() for name, value in sums.items()}
    if path.stat().st_size != record["size"]:
        raise ValueError("Archive size mismatch; extraction refused")
    for name in sums:
        if record.get(name) and actual[name] != record[name]:
            raise ValueError(f"Archive {name} mismatch; extraction refused")
    return actual


def check_member(member, package):
    name = member.name.replace("\\", "/")
    if name.startswith("/") or ":" in name or ".." in name.split("/"):
        raise ValueError("Unsafe archive path")
    if name.split("/")[0] != package or not (member.isdir() or member.isfile()):
        raise ValueError("Unexpected archive root or non-file member")


def self_test():
    with tempfile.TemporaryDirectory() as directory:
        archive = Path(directory) / "payload"
        archive.write_bytes(b"tampered")
        try:
            verify(archive, {"size": 8, "sha1": "0" * 40})
        except ValueError:
            pass
        else:
            raise AssertionError("Tampered payload accepted")
        for name in ("../escape", "/absolute", "pkg/../escape", "pkg/C:/escape"):
            member = tarfile.TarInfo(name)
            try:
                check_member(member, "pkg")
            except ValueError:
                pass
            else:
                raise AssertionError("Unsafe member accepted")
        link = tarfile.TarInfo("pkg/link")
        link.type = tarfile.SYMTYPE
        try:
            check_member(link, "pkg")
        except ValueError:
            pass
        else:
            raise AssertionError("Symbolic link accepted")
    print("PASS: tampered payload and traversal/links rejected before extraction")


def acquire(select=False):
    lock_path = ROOT / "cef.lock"
    if select:
        if lock_path.exists():
            raise ValueError("Lock exists; explicit reviewed removal required for reselection")
        with request(INDEX) as response:
            versions = json.load(response)["windows64"]["versions"]
        stable = [v for v in versions if v["channel"] == "stable" and re.fullmatch(PATTERN, v["cef_version"])]
        version = max(stable, key=lambda v: tuple(map(int, re.fullmatch(PATTERN, v["cef_version"]).groups()[:3])))
        match = re.fullmatch(PATTERN, version["cef_version"])
        record = dict(next(f for f in version["files"] if f["type"] == "standard"))
        expected = f'cef_binary_{version["cef_version"]}_windows64.tar.bz2'
        if record["name"] != expected:
            raise ValueError("Unexpected distribution filename")
        with request(f"https://api.github.com/repos/chromiumembedded/cef/commits/{match[4]}") as response:
            commit = json.load(response)
        record.update(
            cef_version=version["cef_version"], chromium_version=version["chromium_version"],
            cef_revision=commit["sha"], cef_revision_date=commit["commit"]["committer"]["date"],
            platform="windows64", channel="stable", api_version=int(match[1]) * 100,
            url="https://cef-builds.spotifycdn.com/" + urllib.parse.quote(expected),
            index_source=INDEX, observed_at=datetime.now(timezone.utc).isoformat(),
            sandbox_compat=version.get("sandbox_compat"),
        )
    else:
        record = json.loads(lock_path.read_text(encoding="utf-8"))
    dependency = ROOT / ".deps"
    dependency.mkdir(exist_ok=True)
    archive = dependency / record["name"]
    package = record["name"].removesuffix(".tar.bz2")
    if not archive.exists():
        temporary = archive.with_suffix(".partial")
        print(f'Downloading {record["cef_version"]} ({record["size"]} bytes)', flush=True)
        with request(record["url"]) as response, temporary.open("wb") as target:
            for chunk in iter(lambda: response.read(1024 * 1024), b""):
                target.write(chunk)
        verify(temporary, record)
        temporary.replace(archive)
    record.update(verify(archive, record))
    extracted = dependency / package
    if not (extracted / ".verified-extraction").exists():
        print("Verified archive; extracting within .deps", flush=True)
        with tarfile.open(archive, "r:bz2") as source:
            for member in source:
                check_member(member, package)
                source.extract(member, dependency, filter="data")
        (extracted / ".verified-extraction").write_text(record["sha256"], encoding="utf-8")
    header = (extracted / "include/cef_version.h").read_text(encoding="utf-8")
    if f'#define CEF_VERSION "{record["cef_version"]}"' not in header:
        raise ValueError("Extracted header does not match selected version")
    if (extracted / ".verified-extraction").read_text(encoding="utf-8") != record["sha256"]:
        raise ValueError("Extracted package marker differs from verified archive")
    record["extracted_path"] = f".deps/{package}"
    record["payload_verified"] = True
    if select:
        lock_path.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(f'Verified {record["cef_version"]}; SHA256 {record["sha256"]}', flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--select", action="store_true", help="Select and verify current stable before creating a real lock")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
    else:
        acquire(args.select)
