"""installer/install.sh against releases made here, in temporary prefixes
with a home of their own: run with each POSIX shell there is (dash, bash,
ksh, ...). What it is given (versions, prefixes a shell would read as code,
an unset HOME, a PATH entry with a trailing slash), which releases it takes
without a signature, and installer/packages.sh's check of its version.

    python3 tests/upgrade/installer.py <cluau>
"""

import hashlib
import io
import json
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from minisign import Key  # noqa: E402

if os.name == "nt":
    print("install.sh is for Linux and macOS: nothing to test here")
    sys.exit(0)

cluau = os.path.abspath(sys.argv[1])
source = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
installer = os.path.join(source, "installer", "install.sh")
packages = os.path.join(source, "installer", "packages.sh")
version = subprocess.run([cluau, "--version"], capture_output=True, text=True).stdout.split()[-1]
tag = "v" + version
system, machine = platform.system(), platform.machine()
target = {
    ("Linux", "x86_64"): "linux-x86_64", ("Linux", "amd64"): "linux-x86_64",
    ("Linux", "aarch64"): "linux-arm64", ("Linux", "arm64"): "linux-arm64",
    ("Darwin", "arm64"): "macos-arm64", ("Darwin", "aarch64"): "macos-arm64",
    ("Darwin", "x86_64"): "macos-x86_64",
}.get((system, machine))
if target is None:
    print(f"install.sh has no release for {system} {machine}: nothing to test here")
    sys.exit(0)
curl = shutil.which("curl") is not None

# Each POSIX shell there is, as `sh` runs it.
shells = []
for name in ("dash", "sh", "bash", "ksh", "mksh", "yash", "posh"):
    found = shutil.which(name)
    if found and found not in shells:  # (sh may be bash, which runs otherwise as sh)
        shells.append(found)

key = Key(bytes(range(32)), bytes.fromhex("0102030405060708"))
root = tempfile.mkdtemp(prefix="cluau-installer-test-")
failures = []


def check(name, condition, detail=""):
    if condition:
        print("ok  ", name)
    else:
        print("FAIL", name, detail)
        failures.append(name)


def make_release(directory, release_tag, signed=True, prehashed=True):
    """A release of the cluau under test, named `release_tag`, in `directory`."""
    os.makedirs(directory)
    folder = f"cluau-{release_tag}-{target}"
    buffer = io.BytesIO()
    with open(cluau, "rb") as f:
        binary = f.read()
    with tarfile.open(fileobj=buffer, mode="w:gz") as t:
        for name, data in (("cluau", binary), ("README.md", b"the README\n")):
            info = tarfile.TarInfo(f"{folder}/{name}")
            info.size = len(data)
            info.mode = 0o755
            t.addfile(info, io.BytesIO(data))
    data = buffer.getvalue()
    archive = f"{folder}.tar.gz"
    with open(os.path.join(directory, archive), "wb") as f:
        f.write(data)
    sums = f"{hashlib.sha256(data).hexdigest()}  {archive}\n".encode()
    with open(os.path.join(directory, "SHA256SUMS"), "wb") as f:
        f.write(sums)
    if signed:
        with open(os.path.join(directory, "SHA256SUMS.minisig"), "w", newline="\n") as f:
            f.write(key.sign(sums, f"cluau {release_tag}", prehashed=prehashed))
    return directory


def run(shell, args, env=None, home=None, clean=False):
    """install.sh run by `shell`, with a home of its own (`home`) and SHELL=sh."""
    if clean:
        full = {"PATH": "/usr/bin:/bin"}
    else:
        full = {name: value for name, value in os.environ.items() if not name.startswith("CLUAU_")}
        full["HOME"] = home or os.path.join(root, "home")
        full["SHELL"] = "/bin/sh"
        full.pop("ZDOTDIR", None)
        full.pop("XDG_CONFIG_HOME", None)
        full["CLUAU_RELEASE_KEYS"] = key.public
    full.update(env or {})
    try:
        return subprocess.run([shell, installer] + args, capture_output=True, text=True, env=full, timeout=120)
    except subprocess.TimeoutExpired as timedOut:
        return subprocess.CompletedProcess(args, -1, str(timedOut.stdout), str(timedOut.stderr) + "\n(timed out)")


current = make_release(os.path.join(root, "releases", tag), tag)
old = make_release(os.path.join(root, "releases", "v0.1.0"), "v0.1.0", signed=False)
legacy = make_release(os.path.join(root, "releases", "legacy", tag), tag, prehashed=False)
# A server answering the releases API, on the file system (file:// for curl).
server = os.path.join(root, "server")
repository = pathlib.Path(server).as_uri() + "/owner/cluau"


def serve_latest(latest, release):
    api = os.path.join(server, "api", "v1", "repos", "owner", "cluau", "releases")
    os.makedirs(api, exist_ok=True)
    with open(os.path.join(api, "latest"), "w") as f:
        json.dump({"tag_name": latest}, f)
    downloads = os.path.join(server, "owner", "cluau", "releases", "download")
    shutil.rmtree(os.path.join(downloads, latest), ignore_errors=True)
    if release:
        shutil.copytree(release, os.path.join(downloads, latest))


def source_path(shell, startup):
    """PATH as a shell sees it once it has read `startup`."""
    out = subprocess.run([shell, "-c", '. "$1"; printf %s "$PATH"', "sh", startup], capture_output=True, text=True,
                         env={"PATH": "/usr/bin:/bin", "HOME": os.path.join(root, "home")}, cwd=root)
    return out.stdout


try:
    for shell in shells:
        name = os.path.basename(shell)
        home = os.path.join(root, f"home-{name}")
        os.makedirs(home)
        prefix = os.path.join(root, f"prefix-{name}")

        # A version that is not X.Y.Z is refused, named or the latest.
        out = run(shell, ["--version", "vfoo", "--prefix", prefix], {"CLUAU_DOWNLOAD_URL": current}, home)
        check(f"{name}: --version vfoo is refused", out.returncode == 1 and "is not a release's version" in out.stderr, out.stderr)
        out = run(shell, ["--version", "v0.1", "--prefix", prefix], {"CLUAU_DOWNLOAD_URL": current}, home)
        check(f"{name}: --version v0.1 is refused", out.returncode == 1 and "is not a release's version" in out.stderr, out.stderr)

        # A signature of minisign's legacy kind (over the file, not its hash)
        # is refused, whatever checks it.
        out = run(shell, ["--version", tag, "--prefix", prefix, "--no-modify-path"], {"CLUAU_DOWNLOAD_URL": legacy}, home)
        check(f"{name}: a signature of the legacy kind is refused", out.returncode == 1 and "not a signature of the kind" in out.stderr,
              out.stdout + out.stderr)

        # A release from before releases were signed: only when named, and
        # said loudly.
        out = run(shell, ["--version", "v0.1.0", "--prefix", prefix, "--no-modify-path"], {"CLUAU_DOWNLOAD_URL": old}, home)
        check(f"{name}: an old release named with --version installs, with a warning",
              out.returncode == 0 and "WARNING" in out.stderr and "before releases were signed" in out.stderr, out.stdout + out.stderr)
        out = run(shell, ["--prefix", prefix, "--uninstall"], None, home)
        if curl:
            serve_latest("v0.1.0", old)
            out = run(shell, ["--prefix", prefix], {"CLUAU_REPOSITORY": repository}, home)
            check(f"{name}: the latest from the server must be signed", out.returncode == 1 and "has no SHA256SUMS.minisig" in out.stderr
                  and not os.path.exists(os.path.join(prefix, "bin", "cluau")), out.stdout + out.stderr)
            serve_latest("vfoo", old)
            out = run(shell, ["--prefix", prefix], {"CLUAU_REPOSITORY": repository}, home)
            check(f"{name}: the latest's tag must be a version", out.returncode == 1 and "is not a release's version" in out.stderr,
                  out.stdout + out.stderr)

        # A prefix the shell would read as code, or whose quotes would end
        # the line: the startup file's PATH line has it as it is.
        for label, odd in (("$(...)", f"p$(touch {root}/PWNED-{name})x"), ("quotes", 'we"ird`dir\\x$HOME y')):
            weird = os.path.join(root, f"odd-{name}", odd)
            out = run(shell, ["--version", tag, "--prefix", weird], {"CLUAU_DOWNLOAD_URL": current}, home)
            profile = os.path.join(home, ".profile")
            check(f"{name}: a prefix with {label} installs", out.returncode == 0 and os.path.isfile(profile), out.stdout + out.stderr)
            if os.path.isfile(profile):
                seen = source_path(shell, profile)
                check(f"{name}: a prefix with {label}: the PATH line has it as it is", seen.split(":")[0] == os.path.join(weird, "bin")
                      and not os.path.exists(os.path.join(root, f"PWNED-{name}")), seen)
            out = run(shell, ["--prefix", weird, "--uninstall"], None, home)
            check(f"{name}: a prefix with {label}: uninstalled with its PATH line", out.returncode == 0 and not os.path.exists(profile),
                  out.stdout + out.stderr)
        # fish's line, quoted as fish reads it.
        weird = os.path.join(root, f"fish-{name}", 'a"b$c\\d`e')
        out = run(shell, ["--version", tag, "--prefix", weird], {"CLUAU_DOWNLOAD_URL": current, "SHELL": "/usr/bin/fish"}, home)
        fish = os.path.join(home, ".config", "fish", "conf.d", "cluau.fish")
        line = open(fish).read() if os.path.isfile(fish) else ""
        quoted = os.path.join(weird, "bin").replace("\\", "\\\\").replace('"', '\\"').replace("$", "\\$")
        check(f"{name}: fish's PATH line is quoted for fish", line.startswith(f'fish_add_path --path "{quoted}" #'), line)
        out = run(shell, ["--prefix", weird, "--uninstall"], {"SHELL": "/usr/bin/fish"}, home)
        check(f"{name}: fish's PATH line is removed", out.returncode == 0 and not os.path.exists(fish), out.stdout + out.stderr)

        # A PATH entry with a trailing slash is the same directory.
        out = run(shell, ["--version", tag, "--prefix", prefix], {"CLUAU_DOWNLOAD_URL": current,
                                                                   "PATH": os.path.join(prefix, "bin") + "/:" + os.environ["PATH"]}, home)
        check(f"{name}: a PATH entry with a trailing slash", out.returncode == 0 and "is on PATH" in out.stdout
              and not os.path.exists(os.path.join(home, ".profile")), out.stdout + out.stderr)

        # No download is left to kill once it has ended (the cleanup at exit
        # killed whatever process had its number by then).
        if curl:
            out = subprocess.run([shell, "-x", installer, "--version", tag, "--prefix", prefix, "--no-modify-path"], capture_output=True,
                                 text=True, env=dict(os.environ, HOME=home, SHELL="/bin/sh", CLUAU_RELEASE_KEYS=key.public,
                                                     CLUAU_DOWNLOAD_URL=pathlib.Path(current).as_uri()))
            kills = [line for line in out.stderr.splitlines() if re.match(r"^\++ *kill\b", line)]
            check(f"{name}: no download is killed after it ended", out.returncode == 0 and kills == [], "\n".join(kills) or out.stderr[-2000:])
        out = run(shell, ["--prefix", prefix, "--uninstall"], None, home)

        # HOME unset (env -i): --prefix is enough, and no startup file is touched.
        out = run(shell, ["--version", tag, "--prefix", prefix], {"CLUAU_DOWNLOAD_URL": current, "CLUAU_RELEASE_KEYS": key.public},
                  clean=True)
        check(f"{name}: HOME unset: installs with --prefix", out.returncode == 0 and "HOME is not set" in out.stdout,
              out.stdout + out.stderr)
        out = run(shell, ["--prefix", prefix, "--uninstall"], clean=True)
        check(f"{name}: HOME unset: uninstalls with --prefix", out.returncode == 0 and "removed cluau" in out.stdout
              and not os.path.exists(os.path.join(prefix, "bin")), out.stdout + out.stderr)
        out = run(shell, ["--uninstall"], clean=True)
        check(f"{name}: HOME unset and no --prefix", out.returncode == 1 and "HOME is not set" in out.stderr, out.stdout + out.stderr)

    # packages.sh makes packages of an X.Y.Z version only (a pre-release's
    # `-` would order wrongly in a .deb, and an .rpm's version cannot hold one).
    for given in ("v0.35.0-rc1", "0.35", "x.y.z"):
        out = subprocess.run(["sh", packages, given, root, os.path.join(root, "packages-out")], capture_output=True, text=True)
        check(f"packages.sh refuses version {given}", out.returncode == 2 and "is not a release's version" in out.stderr, out.stderr)
finally:
    shutil.rmtree(root, ignore_errors=True)

if not shells:
    print("no POSIX shell found")
    sys.exit(1)
if failures:
    print(f"{len(failures)} failure(s)")
    sys.exit(1)
print(f"all installer tests passed ({', '.join(os.path.basename(s) for s in shells)})")
