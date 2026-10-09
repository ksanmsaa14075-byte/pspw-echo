#!/usr/bin/env python3
"""Backport the skate. 1.25 executables to a lower firmware SDK and build a fake PKG.

Every step asserts what it did and aborts on the first mismatch (see notes/re/00_backport_pipeline.md).
Run from the repo root:  python3 scripts/backport/backport.py --target 11.50 [--build]
"""
import argparse, glob, os, secrets, shutil, string, struct, subprocess, sys
import xml.sax.saxutils as sx

SRC_SDK = 0x12508001          # SDK of the 1.25 Update (PT_SCE_PROCPARAM / module params)
TARGET_SDK = {                # only values read from real files are listed
    "11.50": 0x11508011,      # game/Base/Image0 (1.00) eboot + prx
}
# Import stubs (ELF vaddr = Ghidra address - 0x1000000) the target firmware does not resolve.
# Each is `jmp [rip+rel32]`; replaced by `mov eax,-1 ; ret` (same 6 bytes). Only caller of both: FUN_06d79cc0
# (controller init, notes/re/backport_libscepad_nids.md), which ignores a non-zero return.
UNRESOLVED_STUBS = {
    "11.50": [
        # fCWdlnmB1Ks: crash PRX_NOT_RESOLVED_FUNCTION on 11.50, BrF 0x0a1909f0 = vaddr 0x9d909f0 + 0x400000
        (0x9d909f0, bytes.fromhex("ff250abbc801")),
        # oARLr0ca9N8: not yet proven unresolved on 11.50; harmless if present (type detection is skipped)
        (0x9d90950, bytes.fromhex("ff255abbc801")),
    ],
}
STUB_PATCH = bytes.fromhex("b8ffffffffc3")
PAID = 4035225266123964433    # 0x3800000000000011, OpenOrbis default; make_fself ignores hex strings
PTYPE = 1                     # fake
CONTENT_ID = "UP0006-CUSA37423_00-SKATEPS4GAME0000"
UPDATE = "game/Update/Image0"
BASE = "game/Base/Image0"
FSELF = "tools/bin/make_fself"
PKGTOOL = "tools/openorbis-0.5.4/OpenOrbis/PS4Toolchain/bin/linux/PkgTool.Core"


def die(msg):
    sys.exit("ABORT: " + msg)


def phdrs(f):
    off = struct.unpack_from("<Q", f, 0x20)[0]
    es, n = struct.unpack_from("<HH", f, 0x36)
    assert es == 56, "unexpected e_phentsize"
    return off, n, [struct.unpack_from("<IIQQQQQQ", f, off + i * es) for i in range(n)]


def patch_sdk(f, new):
    old = struct.pack("<I", SRC_SDK)
    n = f.count(old)
    if n < 1:
        die("no SDK field 0x%08x found" % SRC_SDK)
    return f.replace(old, struct.pack("<I", new)), n


def vaddr_to_off(f, v):
    _, n, ph = phdrs(f)
    for p in ph:
        if p[0] == 1 and p[3] <= v < p[3] + p[5]:
            return p[2] + v - p[3]
    die("vaddr 0x%x not in any file-backed PT_LOAD" % v)


def patch_stubs(f, target):
    f = bytearray(f)
    for v, expect in UNRESOLVED_STUBS.get(target, []):
        o = vaddr_to_off(f, v)
        if bytes(f[o:o + 6]) != expect:
            die("stub bytes at vaddr 0x%x are %s, expected %s: refusing to patch" % (v, bytes(f[o:o + 6]).hex(), expect.hex()))
        f[o:o + 6] = STUB_PATCH
    return bytes(f)


def fix_odd_phnum(f):
    """Console rejects fake SELFs whose ELF has an odd program-header count (observed 8/8 on 11.50)."""
    off, n, ph = phdrs(f)
    if n % 2 == 0:
        return f, False
    f = bytearray(f)
    end = off + 56 * n
    lowest = min(p[2] for p in ph if p[5] > 0)
    if end + 56 > lowest or any(f[end:end + 56]):
        die("no free room for an extra program header")
    f[end:end + 56] = struct.pack("<IIQQQQQQ", 4, 0, 0, 0, 0, 0, 0, 1)  # empty PT_NOTE
    struct.pack_into("<H", f, 0x38, n + 1)
    return bytes(f), True


def sign(src, dst):
    # eboot: tool defaults, exactly what already ran on the console (EXEC /app0/eboot.bin succeeded)
    args = [] if os.path.basename(dst) == "eboot.bin" else [str(PAID), str(PTYPE)]
    r = subprocess.run([FSELF, src, dst] + args, capture_output=True, text=True)
    if r.returncode or not os.path.getsize(dst):
        die("make_fself failed on " + src + ": " + r.stdout + r.stderr)


def verify_self(path, elf):
    """Check magic, even phnum, and that every data entry equals the matching ELF bytes."""
    s = open(path, "rb").read()
    if s[:4] != bytes.fromhex("4f153d1d"):
        die(path + ": not a PS4 SELF (magic %s)" % s[:4].hex())
    _, n_elf, ph = phdrs(elf)
    if n_elf % 2:
        die(path + ": odd ELF phnum")
    n = struct.unpack_from("<H", s, 0x18)[0]
    checked = 0
    for i in range(n):
        props, off, fs, _ = struct.unpack_from("<4Q", s, 0x20 + i * 32)
        if props & 0x800:
            p = ph[(props >> 20) & 0xFFF]
            if s[off:off + fs] != elf[p[2]:p[2] + fs]:
                die("%s: SELF entry %d differs from ELF segment" % (path, i))
            checked += 1
    if checked == 0:
        die(path + ": no data entry checked")
    if struct.pack("<I", SRC_SDK) in s:
        die(path + ": old SDK field still present")
    return checked


def write_gp4(root, out):
    root = os.path.abspath(root)   # PkgTool resolves relative orig_path from the gp4 folder
    pc = "".join(secrets.choice(string.ascii_letters + string.digits) for _ in range(32))
    files, dirs = [], set()
    for d, ds, fs in os.walk(root):
        files += [os.path.relpath(os.path.join(d, f), root) for f in fs]
        dirs |= {os.path.relpath(os.path.join(d, x), root) for x in ds}
    files.sort()

    def rd(pre):
        return "".join('<dir targ_name="%s">%s</dir>' % (sx.escape(os.path.basename(k)), rd(k))
                       for k in sorted(x for x in dirs if os.path.dirname(x) == pre))
    ts = "2026-10-09 19:20:00"
    L = ['<?xml version="1.0" encoding="UTF-8"?>', '<psproject fmt="gp4" version="1000">', "  <volume>",
         "    <volume_type>pkg_ps4_app</volume_type>", "    <volume_id>PS4VOLUME</volume_id>",
         "    <volume_ts>%s</volume_ts>" % ts,
         '    <package content_id="%s" passcode="%s" storage_type="digital50" app_type="full" c_date="%s"/>' % (CONTENT_ID, pc, ts),
         '    <chunk_info chunk_count="1" scenario_count="1">',
         '      <chunks><chunk id="0" layer_no="0" label="Layer 0"/></chunks>',
         '      <scenarios default_id="0"><scenario id="0" type="sp" initial_chunk_count="1" label="Scenario 0"/></scenarios>',
         "    </chunk_info>", "  </volume>", '  <files img_no="0">']
    L += ['    <file targ_path="%s" orig_path="%s"/>' % (sx.escape(r), sx.escape(os.path.join(root, r))) for r in files]
    L += ["  </files>", "  <rootdir>%s</rootdir>" % rd(""), "</psproject>"]
    open(out, "w").write("\n".join(L) + "\n")
    return len(files)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--target", required=True, help="firmware, e.g. 11.50")
    ap.add_argument("--tree", default="work/pkg/full_1.25/Image0", help="Base+Update resource tree to copy")
    ap.add_argument("--build", action="store_true", help="also run pkg_build + pkg_validate")
    a = ap.parse_args()
    if a.target not in TARGET_SDK:
        die("SDK value for firmware %s was never read from a real file; refusing to guess" % a.target)
    sdk = TARGET_SDK[a.target]
    name = "bp_" + a.target.replace(".", "")
    out = os.path.join("work/pkg", name)
    work = os.path.join("work/backport", name)
    for d in (out, work):
        shutil.rmtree(d, ignore_errors=True)
    os.makedirs(work)
    if subprocess.run(["cp", "--reflink=always", "-r", a.tree, out]).returncode:
        die("tree copy failed")

    rels = ["eboot.bin", "Engine.Render.Core2.PlatformPs4.prx"] + \
           ["sce_module/" + os.path.basename(p) for p in sorted(glob.glob(UPDATE + "/sce_module/*.prx"))]
    for r in rels:
        elf = open(os.path.join(UPDATE, r), "rb").read()
        if elf[:4] != b"\x7fELF":
            die(r + ": source is not an ELF")
        elf, n = patch_sdk(elf, sdk)
        if r == "eboot.bin":
            elf = patch_stubs(elf, a.target)
        elf, added = fix_odd_phnum(elf)
        os.makedirs(os.path.dirname(os.path.join(work, r)) or work, exist_ok=True)
        open(os.path.join(work, r), "wb").write(elf)
        sign(os.path.join(work, r), os.path.join(out, r))
        k = verify_self(os.path.join(out, r), elf)
        base = os.path.join(BASE, r)
        note = ""
        if os.path.exists(base):
            b = open(base, "rb").read()
            if b.count(struct.pack("<I", sdk)) < 1:
                die(r + ": Base file does not carry the target SDK, assumption broken")
            note = "base has target SDK"
        print("%-40s sdk x%d%s, data entries checked %d %s" % (r, n, ", +PT_NOTE" if added else "", k, note))

    nfiles = write_gp4(out, out + ".gp4")
    print("gp4: %d files -> %s.gp4" % (nfiles, out))
    if not a.build:
        return
    os.makedirs(out + "_pkg", exist_ok=True)
    env = dict(os.environ, DOTNET_SYSTEM_GLOBALIZATION_INVARIANT="1",
               LD_LIBRARY_PATH=os.path.abspath("work/tools/sslcompat"))
    for cmd in ([PKGTOOL, "pkg_build", out + ".gp4", out + "_pkg"],):
        if subprocess.run(cmd, env=env, stdout=open(out + "_pkg.log", "w"), stderr=subprocess.STDOUT).returncode:
            die("pkg_build failed, see " + out + "_pkg.log")
    pkg = glob.glob(out + "_pkg/*.pkg")[0]
    v = subprocess.run([PKGTOOL, "pkg_validate", pkg], env=env, capture_output=True, text=True).stdout
    ok = sum(1 for l in v.splitlines() if l.startswith("[OK]"))
    bad = [l for l in v.splitlines() if l.startswith("[") and not l.startswith("[OK]")]
    if bad or ok < 37:
        die("pkg_validate: %d OK, bad lines: %s" % (ok, bad[:3]))
    print("PKG %s validated (%d OK)" % (pkg, ok))


if __name__ == "__main__":
    main()
