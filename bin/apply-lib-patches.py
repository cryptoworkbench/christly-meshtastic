#!/usr/bin/env python3
# trunk-ignore-all(ruff/F821)
# trunk-ignore-all(flake8/F821): For SConstruct imports
# Apply our local patches (patches/<library dir name>/*.patch) to the downloaded libraries of this env.
# Patches that are already applied are skipped, a patch that no longer fits aborts the build.
import glob
import os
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


for lib_patches in sorted(glob.glob(os.path.join(patches_root, "*"))):
    lib_dir = os.path.join(libdeps_dir, os.path.basename(lib_patches))
    if not os.path.isdir(lib_dir):
        continue
    for patch_file in sorted(glob.glob(os.path.join(lib_patches, "*.patch"))):
        name = os.path.relpath(patch_file, patches_root)
        if patch_cmd(lib_dir, patch_file, "--reverse", "--dry-run"):
            print(f"Lib patch {name}: already applied")
        elif patch_cmd(lib_dir, patch_file, "--dry-run") and patch_cmd(lib_dir, patch_file):
            print(f"Lib patch {name}: applied")
        else:
            print(f"Lib patch {name}: does not apply to {lib_dir}, please update it")
            env.Exit(1)
