#!/usr/bin/env python3
# trunk-ignore-all(ruff/F821)
# trunk-ignore-all(flake8/F821): For SConstruct imports
# Apply our local patches (patches/<library dir name>/*.patch) to the downloaded libraries of this env.
# Copies of the applied patches are kept in <library>/.local-patches, so when the patches change the
# old ones are reverted (in reverse order) before the new ones are applied. A patch that doesn't fit
# aborts the build.
import filecmp
import glob
import os
import shutil
import subprocess

Import("env")

patches_root = os.path.join(env["PROJECT_DIR"], "patches")
libdeps_dir = os.path.join(env["PROJECT_LIBDEPS_DIR"], env["PIOENV"])


def patch_cmd(lib_dir, patch_file, *args):
    return subprocess.run(
        ["patch", "-p1", "--force", "--silent", "-d", lib_dir, "-i", patch_file, *args],
        capture_output=True,
        text=True,
    ).returncode == 0


def fail(message):
    print(message)
    env.Exit(1)


for lib_patches in sorted(glob.glob(os.path.join(patches_root, "*"))):
    lib_dir = os.path.join(libdeps_dir, os.path.basename(lib_patches))
    if not os.path.isdir(lib_dir):
        continue
    applied_dir = os.path.join(lib_dir, ".local-patches")
    wanted = sorted(glob.glob(os.path.join(lib_patches, "*.patch")))
    applied = sorted(glob.glob(os.path.join(applied_dir, "*.patch")))

    if [os.path.basename(p) for p in wanted] == [os.path.basename(p) for p in applied] and all(
        filecmp.cmp(w, a, shallow=False) for w, a in zip(wanted, applied)
    ):
        print(f"Lib patches {os.path.basename(lib_patches)}: up to date")
        continue

    for patch_file in reversed(applied):
        if not patch_cmd(lib_dir, patch_file, "--reverse"):
            fail(f"Lib patch {os.path.basename(patch_file)}: cannot revert it in {lib_dir}")
        os.remove(patch_file)
        print(f"Lib patch {os.path.basename(patch_file)}: reverted")

    os.makedirs(applied_dir, exist_ok=True)
    for patch_file in wanted:
        name = os.path.relpath(patch_file, patches_root)
        if not (patch_cmd(lib_dir, patch_file, "--dry-run") and patch_cmd(lib_dir, patch_file)):
            fail(f"Lib patch {name}: does not apply to {lib_dir}, please update it")
        shutil.copy(patch_file, applied_dir)
        print(f"Lib patch {name}: applied")
