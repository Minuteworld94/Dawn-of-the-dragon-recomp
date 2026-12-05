"""Portable devkitPro (Nintendo Switch homebrew toolchain) into TOOLS\\devkitpro - no installer,
nothing outside TOOLS (WORK_LOG 165).

Packages come from devkitPro's official pacman server (pkg.devkitpro.org): the package lists
(dkp-libs = target libraries, dkp-windows = Windows host tools) are read, the wanted packages and
their dependencies (inside those two repositories) are downloaded to TOOLS\\downloads\\devkitpro,
each checked against the SHA-256 in the package list, and unpacked into TOOLS\\devkitpro with the
packages' /opt/devkitpro prefix removed (so TOOLS\\devkitpro = $DEVKITPRO).

Usage (python -I):
  fetch-devkitpro.py list [pattern ...]     show matching packages
  fetch-devkitpro.py install pkg [pkg ...]  download + verify + unpack (with dependencies)
"""
import hashlib
import io
import os
import re
import sys
import tarfile
import urllib.request

TOOLS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOWNLOADS = os.path.join(TOOLS, "downloads", "devkitpro")
TARGET = os.path.join(TOOLS, "devkitpro")
REPOS = {
    "dkp-libs": "https://pkg.devkitpro.org/packages",
    "dkp-windows": "https://pkg.devkitpro.org/packages/windows/x86_64",
}
UA = {"User-Agent": "pacman/6.0 (portable fetch)"}


def fetch(url, dest):
    if os.path.exists(dest):
        return dest
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    req = urllib.request.Request(url, headers=UA)
    with urllib.request.urlopen(req, timeout=120) as r, open(dest + ".part", "wb") as f:
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
    os.replace(dest + ".part", dest)
    return dest


def open_tar(path):
    data = open(path, "rb").read()
    if data[:4] == b"\x28\xb5\x2f\xfd":  # zstd
        from compression import zstd
        data = zstd.decompress(data)
        return tarfile.open(fileobj=io.BytesIO(data), mode="r:")
    return tarfile.open(fileobj=io.BytesIO(data), mode="r:*")


def read_db(repo):
    path = fetch(f"{REPOS[repo]}/{repo}.db", os.path.join(DOWNLOADS, "db", f"{repo}.db"))
    pkgs = {}
    with open_tar(path) as t:
        for m in t.getmembers():
            if not m.name.endswith("/desc"):
                continue
            text = t.extractfile(m).read().decode("utf-8", "replace")
            fields, key = {}, None
            for line in text.splitlines():
                if line.startswith("%") and line.endswith("%"):
                    key = line.strip("%")
                    fields[key] = []
                elif line and key:
                    fields[key].append(line)
            name = fields["NAME"][0]
            pkgs[name] = {
                "repo": repo,
                "name": name,
                "version": fields["VERSION"][0],
                "file": fields["FILENAME"][0],
                "size": int(fields.get("CSIZE", ["0"])[0]),
                "sha256": fields.get("SHA256SUM", [""])[0],
                "depends": fields.get("DEPENDS", []),
                "provides": fields.get("PROVIDES", []),
                "desc": (fields.get("DESC", [""]) or [""])[0],
            }
    return pkgs


def all_packages():
    pkgs = {}
    for repo in ("dkp-libs", "dkp-windows"):  # host tools win over same-named entries
        pkgs.update(read_db(repo))
    provides = {}
    for p in pkgs.values():
        for pr in p["provides"]:
            provides.setdefault(re.split("[<>=]", pr)[0], p["name"])
    return pkgs, provides


def resolve(names, pkgs, provides):
    order, seen, missing = [], set(), []

    def visit(n):
        n = re.split("[<>=]", n)[0]
        n = n if n in pkgs else provides.get(n, n)
        if n in seen:
            return
        seen.add(n)
        if n not in pkgs:
            missing.append(n)
            return
        for d in pkgs[n]["depends"]:
            visit(d)
        order.append(n)

    for n in names:
        visit(n)
    return order, missing


def install(p):
    dest = os.path.join(DOWNLOADS, p["file"])
    fetch(f"{REPOS[p['repo']]}/{p['file']}", dest)
    digest = hashlib.sha256(open(dest, "rb").read()).hexdigest()
    if p["sha256"] and digest != p["sha256"]:
        os.remove(dest)
        raise SystemExit(f"checksum mismatch for {p['file']} - deleted, try again")
    count = 0
    with open_tar(dest) as t:
        for m in t.getmembers():
            name = m.name
            if name.startswith(".") or "/" not in name and name.startswith("."):
                continue  # .PKGINFO, .MTREE, .BUILDINFO, .INSTALL
            if name.rstrip("/") in ("opt", "opt/devkitpro"):
                continue
            if name.startswith("opt/devkitpro/"):
                rel = name[len("opt/devkitpro/"):]
            else:
                rel = name  # (Windows host packages may already be relative)
            if not rel or ".." in rel.split("/"):
                continue
            out = os.path.join(TARGET, *rel.split("/"))
            if m.isdir():
                os.makedirs(out, exist_ok=True)
            elif m.isfile():
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with t.extractfile(m) as src, open(out, "wb") as f:
                    f.write(src.read())
                count += 1
            elif m.issym() or m.islnk():
                # Windows: copy what the link points to when it is inside the same package. A hard
                # link names its target from the archive root, a symlink relative to its folder.
                if m.islnk():
                    target = m.linkname
                else:
                    target = os.path.normpath(os.path.join(os.path.dirname(name), m.linkname)).replace("\\", "/")
                try:
                    data = t.extractfile(target).read()
                except (KeyError, AttributeError):
                    continue
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with open(out, "wb") as f:
                    f.write(data)
                count += 1
    print(f"  {p['name']} {p['version']}: {count} files ({p['size'] / 1048576:.1f} MB download), sha256 ok")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return
    pkgs, provides = all_packages()
    if sys.argv[1] == "list":
        pats = [re.compile(a, re.I) for a in sys.argv[2:]] or [re.compile(".")]
        for n in sorted(pkgs):
            p = pkgs[n]
            if any(r.search(n) for r in pats):
                deps = ", ".join(p["depends"])
                print(f"{p['repo']:11} {n:32} {p['version']:16} {p['size'] / 1048576:7.1f} MB  {p['desc'][:60]}"
                      + (f"  [deps: {deps}]" if deps else ""))
    elif sys.argv[1] == "install":
        order, missing = resolve(sys.argv[2:], pkgs, provides)
        if missing:
            print("not in the devkitPro repositories (skipped):", ", ".join(missing))
        total = sum(pkgs[n]["size"] for n in order) / 1048576
        print(f"installing {len(order)} packages ({total:.0f} MB) into {TARGET}")
        for n in order:
            install(pkgs[n])


if __name__ == "__main__":
    main()
