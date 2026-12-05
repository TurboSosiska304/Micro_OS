#!/usr/bin/env python3
"""Micro OS — the gate of the signature of a package (ADR 0024 §4).

The signature is the only reason to put a byte of a package in /usr/bin. The
gate proves the rule with real keys, a real index and a real package:

  1. a signed package installs from a signed index (offline, from cache):
     the file appears and the program runs;
  2. a tampered package (one byte flipped) is refused, nothing is installed;
  3. a package with no .sig is refused;
  4. a package signed by a different key is refused;
  5. a package whose .sig is garbage is refused, no panic.

The keys are deterministic: both key pairs are derived in the gate from a
fixed seed through the same Ed25519 the loader and pkg use. No secret of the
owner is read or written.

The gate also proves it is a gate: when the signature check is removed from
pkg.c, case (2) would install - so a run against a tree without the check
fails. (The rollback is done by the person who runs the gate, not by the
gate itself.)

    tools/x86_pkg_sign_smoke.py [--build DIR] [--mkfs PATH] [--disk BUS]
                                [--timeout SECONDS] [--verbose]

Exit 0 on success, 1 on a failed check, 2 when build prerequisites are
missing.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)

from qemu_session import Machine, MachineError  # noqa: E402

# Fixed seeds (deterministic, not owner secrets). The first signs the repo;
# the second is a stranger's key.
SEED_GOOD = "01" * 32
SEED_BAD = "02" * 32
REPO = "testrepo"

# A tiny helper that derives an Ed25519 key pair from a fixed seed and signs a
# file. It is compiled in the gate against the loader's reference Ed25519, so
# the bytes are the same ones pkg verifies.
HELPER_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ed25519.h"

static int hv(char c){
    if(c>='0'&&c<='9') return c-'0';
    if(c>='a'&&c<='f') return c-'a'+10;
    if(c>='A'&&c<='F') return c-'A'+10;
    return -1;
}
static int read_hex(const char *s, unsigned char *out, size_t n){
    size_t i;
    if(strlen(s) != n*2) return -1;
    for(i=0;i<n;i++){ int h=hv(s[i*2]); int l=hv(s[i*2+1]); if(h<0||l<0) return -1; out[i]=(unsigned char)((h<<4)|l); }
    return 0;
}
static int write_hex_file(const char *path, const unsigned char *data, size_t n){
    FILE *f=fopen(path,"w"); size_t i;
    if(!f) return -1;
    for(i=0;i<n;i++) fprintf(f,"%02x", data[i]);
    fputc('\n', f);
    return fclose(f)==0?0:-1;
}
static int read_file(const char *path, unsigned char **data, size_t *size){
    FILE *f=fopen(path,"rb"); long len; unsigned char *buf; size_t got;
    if(!f) return -1;
    if(fseek(f,0,SEEK_END)!=0){ fclose(f); return -1; }
    len=ftell(f); if(len<0||fseek(f,0,SEEK_SET)!=0){ fclose(f); return -1; }
    buf=(unsigned char*)malloc((size_t)len); if(!buf){ fclose(f); return -1; }
    got=fread(buf,1,(size_t)len,f); fclose(f);
    if(got!=(size_t)len){ free(buf); return -1; }
    *data=buf; *size=got; return 0;
}
static int write_file(const char *path, const unsigned char *data, size_t n){
    FILE *f=fopen(path,"wb");
    if(!f) return -1;
    if(n>0 && fwrite(data,1,n,f)!=n){ fclose(f); return -1; }
    return fclose(f)==0?0:-1;
}
int main(int argc, char **argv){
    if(argc==5 && strcmp(argv[1],"keygen")==0){
        unsigned char seed[32], pub[32], sec[64];
        if(read_hex(argv[2], seed, 32)!=0){ fprintf(stderr,"bad seed\n"); return 2; }
        microos_ed25519_keypair(pub, sec, seed);
        if(write_hex_file(argv[3], sec, 64)!=0) return 1;
        if(write_hex_file(argv[4], pub, 32)!=0) return 1;
        return 0;
    }
    if(argc==5 && strcmp(argv[1],"sign")==0){
        unsigned char sec[64]; unsigned char *data=NULL; size_t size=0; unsigned char sig[64];
        /* secret file is hex */
        {
            unsigned char *t=NULL; size_t tl=0; size_t i,used=0; int hi=-1;
            if(read_file(argv[2],&t,&tl)!=0){ fprintf(stderr,"read key\n"); return 1; }
            for(i=0;i<tl;i++){ int v=hv((char)t[i]); if(v<0) continue; if(hi<0) hi=v; else { if(used<64) sec[used++]=(unsigned char)((hi<<4)|v); hi=-1; } }
            free(t);
            if(used!=64){ fprintf(stderr,"bad secret\n"); return 1; }
        }
        if(read_file(argv[3],&data,&size)!=0){ fprintf(stderr,"read data\n"); return 1; }
        if(microos_ed25519_sign(sig,data,size,sec)!=0){ free(data); fprintf(stderr,"sign failed\n"); return 1; }
        free(data);
        if(write_file(argv[4],sig,64)!=0) return 1;
        return 0;
    }
    fprintf(stderr,"usage: helper keygen <seed64hex> <secret_out> <pub_out>\n"
                   "       helper sign <secret_hex_file> <in> <sig_out>\n");
    return 2;
}
"""


def run(cmd: list[str], *, verbose: bool = False, cwd: str | None = None) -> subprocess.CompletedProcess[str]:
    if verbose:
        print("+", " ".join(cmd), flush=True)
    proc = subprocess.run(cmd, cwd=cwd or ROOT, text=True, capture_output=True)
    if proc.returncode != 0:
        sys.stderr.write(proc.stdout)
        sys.stderr.write(proc.stderr)
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(cmd)}")
    return proc


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def compile_helper(workdir: str, verbose: bool) -> str:
    src = os.path.join(workdir, "helper.c")
    out = os.path.join(workdir, "helper")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(HELPER_C)
    loader = os.path.join(ROOT, "ports", "port_x86_64", "loader")
    cmd = ["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", loader,
           src, os.path.join(loader, "ed25519.c"), os.path.join(loader, "sha256.c"),
           "-o", out]
    run(cmd, verbose=verbose)
    return out


def keygen(helper: str, seed: str, workdir: str, name: str, verbose: bool) -> tuple[str, str]:
    sec = os.path.join(workdir, f"{name}.sec")
    pub = os.path.join(workdir, f"{name}.pub")
    run([helper, "keygen", seed, sec, pub], verbose=verbose)
    return sec, pub


def sign_file(helper: str, secret: str, path: str, sig_path: str, verbose: bool) -> None:
    run([helper, "sign", secret, path, sig_path], verbose=verbose)


def make_index(repo: str, name: str, version: str, machine: str, abi: int,
               size: int, sha256: str, filename: str) -> bytes:
    obj = {
        "repository": repo,
        "machine": machine,
        "abi": abi,
        "packages": [
            {
                "name": name,
                "version": version,
                "machine": machine,
                "abi": abi,
                "size": size,
                "sha256": sha256,
                "file": filename,
                "summary": "a signed hello"
            }
        ]
    }
    return (json.dumps(obj, separators=(",", ":")) + "\n").encode("utf-8")


def build_image(build: str, mkfs: str, image: str, files: dict[str, bytes],
                dirs: list[str], verbose: bool) -> None:
    # Stage files into a temp dir and use x86_image.py --file / --dir.
    staged: list[str] = []
    work = tempfile.mkdtemp(prefix="pkg-sign-stage-", dir="/tmp/opencode")
    try:
        cmd = [sys.executable, os.path.join(ROOT, "tools", "x86_image.py"),
               "--image", image, "--build", build, "--mkfs", mkfs]
        for d in dirs:
            cmd.extend(["--dir", d])
        for dst, data in files.items():
            # stage as a flat file named by hash to avoid collisions
            safe = dst.strip("/").replace("/", "_")
            host = os.path.join(work, safe)
            with open(host, "wb") as fh:
                fh.write(data)
            cmd.extend(["--file", f"{dst}={host}"])
        run(cmd, verbose=verbose)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def expect(checks: list[tuple[str, bool, str]], name: str, cond: bool, detail: str = "") -> None:
    checks.append((name, bool(cond), detail))
    status = "OK" if cond else "FAIL"
    print(f"{status}: {name}")
    if detail and not cond:
        print(detail[:500])


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="pkg signature gate")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-x86-net"))
    parser.add_argument("--mkfs", default=os.path.join(ROOT, "build-host", "tools", "microos_mkfs"))
    parser.add_argument("--disk", default="ide", choices=["ide", "virtio", "ahci", "nvme"])
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args(argv)

    build = os.path.abspath(args.build)
    mkfs = os.path.abspath(args.mkfs)
    kernel_bin = os.path.join(build, "microos64.bin")
    loader = os.path.join(build, "loader32.elf")

    for path in (kernel_bin, loader, mkfs):
        if not os.path.isfile(path):
            print(f"missing {path}", file=sys.stderr)
            return 2
    if shutil.which("qemu-system-x86_64") is None:
        print("qemu-system-x86_64 is not installed", file=sys.stderr)
        return 2

    # Find a real MOX1 to package (the hello program from the build).
    mox_src = None
    for cand in (os.path.join(build, "hello.mox"),
                 os.path.join(build, "programs", "hello.mox"),
                 os.path.join(os.path.dirname(build), "build-x86", "hello.mox")):
        if os.path.isfile(cand):
            mox_src = cand
            break
    if mox_src is None:
        print("missing hello.mox in build (need a real MOX1 to package)", file=sys.stderr)
        return 2

    checks: list[tuple[str, bool, str]] = []
    workdir = tempfile.mkdtemp(prefix="microos-pkg-sign-", dir="/tmp/opencode")
    image = os.path.join(workdir, "pkg-sign.img")
    try:
        helper = compile_helper(workdir, args.verbose)

        # Deterministic keys from fixed seeds.
        good_sec, good_pub = keygen(helper, SEED_GOOD, workdir, "good", args.verbose)
        bad_sec, bad_pub = keygen(helper, SEED_BAD, workdir, "bad", args.verbose)
        with open(good_pub, "r", encoding="utf-8") as fh:
            good_pub_hex = fh.read().strip()
        with open(bad_pub, "r", encoding="utf-8") as fh:
            bad_pub_hex = fh.read().strip()
        expect(checks, "deterministic keys generated from fixed seeds",
               len(good_pub_hex) == 64 and len(bad_pub_hex) == 64 and good_pub_hex != bad_pub_hex,
               f"good={good_pub_hex} bad={bad_pub_hex}")

        # The package payload is a real MOX1.
        with open(mox_src, "rb") as fh:
            pkg_bytes = fh.read()
        name = "hello"
        version = "1.0.0"
        machine = "x86_64"
        abi = 2
        filename = f"{name}-{version}-{machine}.mox"
        pkg_hash = sha256_hex(pkg_bytes)

        # Good signature over the real package.
        good_sig_path = os.path.join(workdir, filename + ".sig")
        sign_file(helper, good_sec, os.path.join(workdir, filename) if False else mox_src, good_sig_path, args.verbose)
        # sign_file above used mox_src directly; that's fine.
        with open(good_sig_path, "rb") as fh:
            good_sig = fh.read()
        expect(checks, "good signature is 64 bytes", len(good_sig) == 64, str(len(good_sig)))

        # Tampered package: one byte flipped in the payload.
        tampered = bytearray(pkg_bytes)
        tampered[len(tampered) // 2] ^= 0x01
        tampered = bytes(tampered)
        tampered_name = f"hello-{version}-{machine}.mox"  # same name shape
        tampered_path = os.path.join(workdir, "tampered.mox")
        with open(tampered_path, "wb") as fh:
            fh.write(tampered)
        # Signature is the GOOD signature over the ORIGINAL bytes (mismatch).
        tampered_sig = good_sig

        # Wrong-key signature: sign the real package with the stranger's key.
        wrong_sig_path = os.path.join(workdir, "wrong.sig")
        sign_file(helper, bad_sec, mox_src, wrong_sig_path, args.verbose)
        with open(wrong_sig_path, "rb") as fh:
            wrong_sig = fh.read()

        # Bad signature: garbage bytes.
        bad_sig = b"\x00" * 63 + b"\x01"  # 64 bytes, not a valid signature

        # Real signed index referencing the good package.
        index_json = make_index(REPO, name, version, machine, abi, len(pkg_bytes), pkg_hash, filename)
        index_path = os.path.join(workdir, "index.json")
        with open(index_path, "wb") as fh:
            fh.write(index_json)
        index_sig_path = os.path.join(workdir, "index.json.sig")
        sign_file(helper, good_sec, index_path, index_sig_path, args.verbose)
        with open(index_sig_path, "rb") as fh:
            index_sig = fh.read()

        # Also a tampered-index case? not required, but index is real and signed.

        # Lay out the disk image.
        files: dict[str, bytes] = {}
        dirs = ["/etc/pkg/keys", "/var/pkg/index", "/var/cache/pkg",
                "/pkg/good", "/pkg/tampered", "/pkg/nosig", "/pkg/wrongkey", "/pkg/badsig"]

        # Key of the repo (the good one) — for index installs (--repo testrepo).
        files[f"/etc/pkg/keys/{REPO}.pub"] = (good_pub_hex + "\n").encode("utf-8")
        # For local installs (pkg -U) the code uses PKG_DEFAULT_REPO ("microos-progs").
        files["/etc/pkg/keys/microos-progs.pub"] = (good_pub_hex + "\n").encode("utf-8")

        # Signed index.
        files[f"/var/pkg/index/{REPO}.json"] = index_json
        files[f"/var/pkg/index/{REPO}.json.sig"] = index_sig

        # Good package in cache (for `pkg -S` from index) and in /pkg/good (for -U).
        files[f"/var/cache/pkg/{filename}"] = pkg_bytes
        files[f"/var/cache/pkg/{filename}.sig"] = good_sig
        files[f"/pkg/good/{filename}"] = pkg_bytes
        files[f"/pkg/good/{filename}.sig"] = good_sig

        # Tampered package (content differs, signature is the original good one).
        files[f"/pkg/tampered/{filename}"] = tampered
        files[f"/pkg/tampered/{filename}.sig"] = tampered_sig

        # Unsigned package (no .sig).
        files[f"/pkg/nosig/{filename}"] = pkg_bytes

        # Wrong key: real package, but signed by stranger key.
        files[f"/pkg/wrongkey/{filename}"] = pkg_bytes
        files[f"/pkg/wrongkey/{filename}.sig"] = wrong_sig

        # Bad signature (garbage in .sig).
        files[f"/pkg/badsig/{filename}"] = pkg_bytes
        files[f"/pkg/badsig/{filename}.sig"] = bad_sig

        build_image(build, mkfs, image, files, dirs, args.verbose)
        expect(checks, "disk image built", os.path.isfile(image), image)

        with Machine(build, image, disk=args.disk) as machine:
            banner = machine.open(timeout=min(60.0, args.timeout))
            expect(checks, "machine boots to shell prompt",
                   "microos> " in banner or machine.alive(), banner[-200:])

            # Case 1: signed package installs from a signed index (real index,
            # real key), offline from cache. Files appear and program runs.
            install = machine.run(f"pkg --repo {REPO} --offline -S {name}", timeout=120.0)
            expect(checks, "signed package installs from signed index",
                   ("installed /usr/bin/hello" in install.lower() or
                    ("installed" in install.lower() and "hello" in install.lower())),
                   install)
            ls = machine.run("ls /usr/bin/hello", timeout=30.0)
            expect(checks, "installed file is present in /usr/bin",
                   "hello" in ls.lower() and "no such" not in ls.lower() and "not found" not in ls.lower(),
                   ls)
            run_out = machine.run("/usr/bin/hello", timeout=30.0)
            expect(checks, "installed program runs",
                   ("hello" in run_out.lower() or "program" in run_out.lower())
                   and "no such" not in run_out.lower() and "failed" not in run_out.lower().split("microos>")[0],
                   run_out)

            # Remove it so the failure cases start from a clean state.
            machine.run("pkg -R hello", timeout=60.0)
            machine.run("rm /usr/bin/hello", timeout=30.0)
            machine.run("rm /var/pkg/local/hello", timeout=30.0)
            gone = machine.run("ls /usr/bin/hello", timeout=30.0)
            expect(checks, "cleanup removed /usr/bin/hello",
                   "no such" in gone.lower() or "not found" in gone.lower(), gone)

            # Case 2: tampered package (one byte flipped) -> refusal, not installed.
            tampered_out = machine.run(f"pkg -U /pkg/tampered/{filename}", timeout=60.0)
            tampered_refused = ("signature" in tampered_out.lower() or
                                "not the one" in tampered_out.lower())
            tampered_not_installed = "installed /usr/bin/hello" not in tampered_out.lower()
            expect(checks, "tampered package is refused",
                   tampered_refused and tampered_not_installed, tampered_out)
            after_tampered = machine.run("ls /usr/bin/hello", timeout=30.0)
            expect(checks, "tampered package left no file in /usr/bin",
                   "no such" in after_tampered.lower() or "not found" in after_tampered.lower(),
                   after_tampered)

            # Case 3: unsigned package (no .sig) -> refusal.
            nosig_out = machine.run(f"pkg -U /pkg/nosig/{filename}", timeout=60.0)
            nosig_refused = ("signature" in nosig_out.lower() or
                             "no signature" in nosig_out.lower() or
                             "not the one" in nosig_out.lower())
            nosig_not_installed = "installed /usr/bin/hello" not in nosig_out.lower()
            expect(checks, "unsigned package (no .sig) is refused",
                   nosig_refused and nosig_not_installed, nosig_out)
            after_nosig = machine.run("ls /usr/bin/hello", timeout=30.0)
            expect(checks, "unsigned package left no file in /usr/bin",
                   "no such" in after_nosig.lower() or "not found" in after_nosig.lower(),
                   after_nosig)

            # Case 4: wrong key (signed by stranger key) -> refusal.
            wrongkey_out = machine.run(f"pkg -U /pkg/wrongkey/{filename}", timeout=60.0)
            wrongkey_refused = ("signature" in wrongkey_out.lower() or
                                "not the one" in wrongkey_out.lower())
            wrongkey_not_installed = "installed /usr/bin/hello" not in wrongkey_out.lower()
            expect(checks, "package signed by wrong key is refused",
                   wrongkey_refused and wrongkey_not_installed, wrongkey_out)
            after_wrongkey = machine.run("ls /usr/bin/hello", timeout=30.0)
            expect(checks, "wrong-key package left no file in /usr/bin",
                   "no such" in after_wrongkey.lower() or "not found" in after_wrongkey.lower(),
                   after_wrongkey)

            # Case 5: bad signature (garbage in .sig) -> refusal, no panic.
            badsig_out = machine.run(f"pkg -U /pkg/badsig/{filename}", timeout=60.0)
            badsig_refused = ("signature" in badsig_out.lower() or
                              "not the one" in badsig_out.lower())
            badsig_not_installed = "installed /usr/bin/hello" not in badsig_out.lower()
            # No panic / no crash: the shell is still alive and answers.
            alive = machine.run("echo ALIVE", timeout=30.0)
            expect(checks, "bad signature (garbage .sig) is refused",
                   badsig_refused and badsig_not_installed, badsig_out)
            expect(checks, "bad signature caused no panic (shell still alive)",
                   "ALIVE" in alive, alive)
            after_badsig = machine.run("ls /usr/bin/hello", timeout=30.0)
            expect(checks, "bad-signature package left no file in /usr/bin",
                   "no such" in after_badsig.lower() or "not found" in after_badsig.lower(),
                   after_badsig)

    except (MachineError, RuntimeError, OSError) as err:
        expect(checks, "smoke execution", False, str(err))
    finally:
        shutil.rmtree(workdir, ignore_errors=True)

    total = len(checks)
    passed = sum(1 for _, ok, _ in checks if ok)
    failed = total - passed
    print(f"OK: {passed} check(s) passed")
    if failed:
        print(f"RESULT: FAIL ({failed} failed)")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
