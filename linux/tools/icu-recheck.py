#!/usr/bin/env python3
# Copyright (c) Files Community. Licensed under the MIT License.
#
# ICU-enabled re-check for the Linux prototype's tests.
#
# Why this exists: a `-no-icu` Qt (the recipe in
# docs/OMARCHY-NAME-SORT-SLICE.md) cannot do case-insensitive collation, so
# `name-comparison` aborts there and any collation-dependent assertion is
# unproven. This script builds the same test sources from linux/tests against
# the ICU-enabled Qt 6.5.3 runtime shipped inside the `PySide6-Essentials==6.5.3`
# wheel, using the headers and `moc` from the static build (same version, so
# ABI-consistent for these checks), then runs every test offscreen.
#
# Prereqs (all in /tmp, which does not persist):
#   1. the static Qt install from docs/OMARCHY-NAME-SORT-SLICE.md
#      -> /tmp/qtwidgets-install
#   2. the wheel, extracted:
#      pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
#      cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
#
# Usage: python3 linux/tools/icu-recheck.py [--qt PREFIX] [--wheel DIR]
#        [--libarchive-prefix PREFIX] [--zlib-prefix PREFIX] [-k PATTERN]
#
# Exit code 0 only if every test binary builds and exits 0.
#
# Notes that cost time to discover:
#   - The sandbox has no libEGL/libGL/libxkbcommon/libdbus-1, which the wheel's
#     Qt6Gui/Qt6DBus link against. Symbol-free stub .so files satisfy the loader;
#     those paths are never reached headlessly (offscreen platform only).
#   - The wheel's Qt is shared, so the link needs `-Wl,--allow-shlib-undefined`
#     to tolerate the stub libraries' missing symbols.

import argparse
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LINUX = os.path.join(REPO, "linux")
CMAKE = os.path.join(LINUX, "CMakeLists.txt")


def run(cmd, **kwargs):
    return subprocess.run(cmd, capture_output=True, text=True, **kwargs)


def parse_cmake(cmake_text):
    """[(kind, name, [sources])] plus link edges, from linux/CMakeLists.txt.

    A hand-rolled parse: the project's CMake is small and stable. It resolves
    the project's own static libraries (files-name-sort-core,
    files-fs-foundation) into each test executable, because CMake would
    otherwise supply those objects and moc output itself.
    """
    definitions = {}   # name -> {"kind", "sources", "links"}
    order = []
    current = None
    for raw in cmake_text.splitlines():
        line = raw.split("#", 1)[0].rstrip()
        if not line.strip():
            continue
        match = re.match(r"\s*(add_executable|add_library)\(\s*([A-Za-z0-9_.-]+)(.*)", line)
        if match:
            kind, name, rest = match.group(1), match.group(2), match.group(3)
            current = {"kind": kind, "sources": [], "links": []}
            definitions[name] = current
            order.append(name)
            for token in rest.replace(")", " ").split():
                if token.endswith(".cpp"):
                    current["sources"].append(token)
            if ")" in rest:
                current = None
            continue
        match = re.match(r"\s*target_link_libraries\(\s*([A-Za-z0-9_.-]+)(.*)", line)
        if match:
            name, rest = match.group(1), match.group(2)
            if name in definitions:
                # Several target_link_libraries() calls add up; the last one
                # does not replace the earlier ones (CMake semantics).
                definitions[name]["links"] += [
                    token for token in rest.replace(")", " ").split()
                    if not token.startswith("Qt6::") and not token.startswith("${")]
            continue
        if current is not None:
            for token in line.replace(")", " ").split():
                if token.endswith(".cpp"):
                    current["sources"].append(token)
            if ")" in line:
                current = None
    return definitions, order


def resolve(target_name, definitions, seen=None):
    """Sources, Qt modules, and project libraries for one target, transitively."""
    seen = seen or set()
    if target_name in seen or target_name not in definitions:
        return [], [], []
    seen.add(target_name)
    entry = definitions[target_name]
    sources = list(entry["sources"])
    modules = set()  # Qt modules reachable through project libraries too
    libraries = []
    for link in entry["links"]:
        if link in definitions:
            sub_sources, sub_modules, sub_libraries = resolve(link, definitions, seen)
            sources += sub_sources
            modules |= set(sub_modules)
            libraries.append(link)
            libraries += sub_libraries
        elif link.startswith("Qt6::"):
            modules.add(link.split("::", 1)[1])
    return sources, sorted(modules), libraries


def has_qobject(header_path):
    try:
        with open(header_path, encoding="utf-8", errors="replace") as handle:
            return "Q_OBJECT" in handle.read()
    except OSError:
        return False


def make_stubs(stub_dir):
    os.makedirs(stub_dir, exist_ok=True)
    source = os.path.join(stub_dir, "stub.c")
    with open(source, "w", encoding="utf-8") as handle:
        handle.write("void files_stub_symbol(void) {}\n")
    stub_so = os.path.join(stub_dir, "libfilesstub.so")
    result = run(["gcc", "-shared", "-fPIC", "-o", stub_so, source])
    if result.returncode != 0:
        sys.exit("could not build stub library:\n" + result.stderr)
    for name in ("libEGL.so.1", "libGL.so.1", "libGLX.so.0", "libOpenGL.so.0",
                 "libxkbcommon.so.0", "libdbus-1.so.3", "libxcb.so.1",
                 "libxcb-cursor.so.0"):
        link = os.path.join(stub_dir, name)
        if not os.path.exists(link):
            os.symlink(stub_so, link)


def wheel_library(wheel_lib, module):
    """The wheel's `libQt6<Module>.so.6`, with its dependency order preserved."""
    order = ["Widgets", "Gui", "Core"]
    if module not in order:
        order.insert(0, module)
    return ["-l:libQt6%s.so.6" % name for name in order
            if os.path.exists(os.path.join(wheel_lib, "libQt6%s.so.6" % name))]


def build(target, args, include_flags):
    out_dir = args.out
    objects = []
    link_flags = ["-Wl,--allow-shlib-undefined", "-lm", "-lpthread", "-ldl"]

    for source in target["sources"]:
        absolute = os.path.join(LINUX, source)
        obj = os.path.join(out_dir, "%s-%s.o" % (target["name"], os.path.basename(source)))
        cmd = ["g++", "-std=c++17", "-O1", "-fPIC", "-w"] + include_flags
        cmd += ["-c", absolute, "-o", obj]
        result = run(cmd)
        if result.returncode != 0:
            print("COMPILE FAILED %s %s\n%s" % (target["name"], source, result.stderr))
            return None
        objects.append(obj)

        # A Qt class with Q_OBJECT lives in a matching header next to the
        # translation unit; moc output is compiled and linked with it.
        stem = absolute[:-len(".cpp")]
        header = stem + ".h"
        if has_qobject(header):
            moc_cpp = os.path.join(out_dir, "moc_%s_%s.cpp" % (target["name"], os.path.basename(stem)))
            result = run([args.moc, header, "-o", moc_cpp])
            if result.returncode != 0:
                print("MOC FAILED %s\n%s" % (header, result.stderr))
                return None
            moc_obj = moc_cpp + ".o"
            result = run(["g++", "-std=c++17", "-O1", "-fPIC", "-w"] + include_flags
                         + ["-c", moc_cpp, "-o", moc_obj])
            if result.returncode != 0:
                print("MOC COMPILE FAILED %s\n%s" % (header, result.stderr))
                return None
            objects.append(moc_obj)

    modules = target["modules"] or ["Core"]
    libs = []
    for module in modules:
        libs += wheel_library(args.wheel, module)
    exe = os.path.join(out_dir, target["name"])
    cmd = ["g++", "-o", exe] + objects + ["-L" + args.wheel] + libs
    cmd += ["-L" + args.libarchive_prefix + "/lib", "-larchive",
            "-L" + args.zlib_prefix + "/lib", "-lz"]
    cmd += ["-L" + os.path.join(out_dir, "stubs")] + link_flags
    result = run(cmd)
    if result.returncode != 0:
        print("LINK FAILED %s\n%s" % (target["name"], result.stderr[-4000:]))
        return None
    return exe


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--qt", default="/tmp/qtwidgets-install", help="static Qt install prefix")
    parser.add_argument("--wheel", default="/tmp/pyside/extracted/PySide6/Qt/lib",
                        help="ICU-enabled Qt library directory from the PySide6 wheel")
    parser.add_argument("--out", default="/tmp/icurun", help="build output directory")
    parser.add_argument("--libarchive-prefix", default="/usr",
                        help="prefix containing libarchive headers and library")
    parser.add_argument("--zlib-prefix", default="/usr",
                        help="prefix containing zlib headers and library")
    parser.add_argument("-k", dest="pattern", default="", help="only targets matching this substring")
    args = parser.parse_args()

    if not os.path.exists(CMAKE):
        sys.exit("cannot find " + CMAKE)
    if not os.path.exists(args.wheel):
        sys.exit("cannot find the wheel's Qt libraries at %s\n"
                 "See the header of this script for the download/extract steps." % args.wheel)

    os.makedirs(args.out, exist_ok=True)
    make_stubs(os.path.join(args.out, "stubs"))

    include_flags = []
    for suffix in ("include", "include/QtCore", "include/QtGui", "include/QtWidgets"):
        include_flags.append("-I" + os.path.join(args.qt, suffix))
    for directory in ("src/core", "src/fs", "src", "tests"):
        include_flags.append("-I" + os.path.join(LINUX, directory))
    include_flags += ["-I" + os.path.join(args.libarchive_prefix, "include"),
                      "-I" + os.path.join(args.zlib_prefix, "include")]

    with open(CMAKE, encoding="utf-8") as handle:
        definitions, order = parse_cmake(handle.read())

    targets = []
    for name in order:
        entry = definitions[name]
        if entry["kind"] != "add_executable":
            continue
        sources, modules, _ = resolve(name, definitions)
        # Test executables are the ones with a tests/ source; the prototype
        # needs a display and is not part of this re-check.
        if not sources or not any(s.startswith("tests/") for s in sources):
            continue
        targets.append({"name": name, "sources": sources,
                        "modules": modules or ["Core"]})
    if args.pattern:
        targets = [t for t in targets if args.pattern in t["name"]]
    if not targets:
        sys.exit("no test targets found (or none matched -k)")

    args.moc = os.path.join(args.qt, "libexec", "moc")
    if not os.path.exists(args.moc):
        sys.exit("cannot find moc at " + args.moc)

    environment = dict(os.environ)
    environment["LD_LIBRARY_PATH"] = os.pathsep.join(
        [args.wheel, os.path.join(args.out, "stubs"), environment.get("LD_LIBRARY_PATH", "")])
    environment["QT_QPA_PLATFORM"] = "offscreen"
    plugin_root = os.path.dirname(os.path.dirname(args.wheel))
    if os.path.isdir(os.path.join(plugin_root, "plugins")):
        environment["QT_PLUGIN_PATH"] = os.path.join(plugin_root, "plugins")

    failures = 0
    results = []
    for target in targets:
        exe = build(target, args, include_flags)
        if exe is None:
            results.append((target["name"], "BUILD FAILED", ""))
            failures += 1
            continue
        result = run([exe], env=environment)
        notes = [line for line in (result.stdout + result.stderr).splitlines()
                 if line.startswith(("PASS", "SKIP", "FAIL"))]
        results.append((target["name"], "exit %d" % result.returncode, "; ".join(notes)))
        if result.returncode != 0:
            failures += 1

    print("\n=== ICU-enabled Qt re-check (%s) ===" % args.wheel)
    for name, status, notes in results:
        print("%-24s %-12s %s" % (name, status, notes))
    print("%d/%d green" % (len(results) - failures, len(results)))
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
