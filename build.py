#!/usr/bin/env python3
"""Build TrinityCore with CMake and copy selected executables to --out.

Run `python3 build.py --help` for every option and
`python3 build.py --list-targets` for the alias-to-target mapping.
"""

from __future__ import annotations

import argparse
import os
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent

MAP_TOOLS = ("mapextractor", "vmap4extractor", "vmap4assembler", "mmaps_generator")
BFA_TOOLS = ("bfa_client_patcher", "bfa_client_inspector", "bfa_cdn_downloader")
TOOLS = MAP_TOOLS + BFA_TOOLS
SERVERS = ("bnetserver", "worldserver")
ALL_EXES = SERVERS + TOOLS

# alias: (CMake targets, executable artifacts, enable SERVERS, enable TOOLS)
ALIASES = {
    "all": (("all",), ALL_EXES, True, True),
    "tools": (TOOLS, TOOLS, False, True),
    "extractors": (MAP_TOOLS, MAP_TOOLS, False, True),
    "bfa": (BFA_TOOLS, BFA_TOOLS, False, True),
    "bfa-tools": (BFA_TOOLS, BFA_TOOLS, False, True),
    "bfa-client-builder": (BFA_TOOLS[:2], BFA_TOOLS[:2], False, True),
    "bfa-cdn-downloader": (BFA_TOOLS[2:], BFA_TOOLS[2:], False, True),
    "auth": (("bnetserver",), ("bnetserver",), True, False),
    "world": (("worldserver",), ("worldserver",), True, False),
    "servers": (SERVERS, SERVERS, True, False),
}

BUILD_TYPES = ("Debug", "Release", "RelWithDebInfo", "MinSizeRel")


class BuildError(RuntimeError):
    pass


def positive_int(text: str) -> int:
    try:
        value = int(text, 10)
    except ValueError:
        raise argparse.ArgumentTypeError("jobs must be an integer")
    if value < 1:
        raise argparse.ArgumentTypeError("jobs must be >= 1")
    return value


def enabled(value: str) -> bool:
    return value.strip().lower() not in ("0", "off", "false", "no", "n")


def resolve(targets: list[str]) -> tuple[list[str], list[str], bool, bool]:
    names = [name.strip() for name in targets if name.strip()] or ["all"]
    cmake_targets, artifacts = [], []
    need_servers = need_tools = False

    for name in names:
        key = name.lower().replace("_", "-")
        if key in ALIASES:
            group_targets, group_artifacts, servers, tools = ALIASES[key]
            cmake_targets.extend(group_targets)
            artifacts.extend(group_artifacts)
            need_servers = need_servers or servers
            need_tools = need_tools or tools
        else:
            # Exact CMake target; keep both option groups enabled.
            cmake_targets.append(name)
            artifacts.append(Path(name).name)
            need_servers = need_tools = True

    if "all" in cmake_targets:
        cmake_targets, artifacts = ["all"], list(ALL_EXES)

    return (
        list(dict.fromkeys(cmake_targets)),
        list(dict.fromkeys(artifacts)),
        need_servers,
        need_tools,
    )


def run(command: list[str], dry_run: bool) -> None:
    print("+ " + " ".join(shlex.quote(part) for part in command), flush=True)
    if dry_run:
        return
    try:
        result = subprocess.run(command, cwd=REPO_ROOT)
    except OSError as exc:
        raise BuildError(f"could not run {command[0]}: {exc}") from exc
    if result.returncode != 0:
        raise BuildError(f"command failed with status {result.returncode}")


def find_executable(build_dir: Path, name: str) -> Path | None:
    candidates = []
    for pattern in (name, name + ".exe"):
        candidates.extend(p for p in build_dir.rglob(pattern) if p.is_file())
    candidates = [p for p in candidates if "CMakeFiles" not in p.parts]
    candidates.sort(key=lambda p: (len(p.parts), str(p.parent)))
    return candidates[0] if candidates else None


def stage(build_dir: Path, out_dir: Path, names: list[str], dry_run: bool) -> int:
    if dry_run:
        for name in names:
            print(f"artifact: {name} -> {out_dir}")
        return 0

    found: dict[str, Path] = {}
    missing = []
    for name in names:
        path = find_executable(build_dir, name)
        if path is None:
            missing.append(name)
        else:
            found[name] = path

    if missing:
        raise BuildError(
            "requested executables were not built: " + ", ".join(missing)
            + " (check target availability and SERVERS/TOOLS definitions)"
        )

    out_dir.mkdir(parents=True, exist_ok=True)
    for name in names:
        source = found[name]
        destination = out_dir / source.name
        shutil.copy2(source, destination)
        print(f"staged {destination}")
    return len(names)


def print_targets() -> None:
    print("Target aliases:")
    for alias in sorted(ALIASES):
        targets, artifacts, servers, tools = ALIASES[alias]
        print(f"  {alias:<20} cmake: {' '.join(targets)}")
        print(f"  {'':<20} out:   {' '.join(artifacts)} "
              f"[SERVERS={int(servers)} TOOLS={int(tools)}]")
    print("\nExact CMake target names are also accepted. "
          "With no TARGET argument, 'all' is selected.")


def make_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="build.py",
        description="Configure, build, and stage TrinityCore artifacts.",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "Target aliases: all, tools, extractors, bfa, bfa-tools, "
            "bfa-client-builder, bfa-cdn-downloader, auth, world, servers.\n"
            "Exact CMake target names are accepted too. Default: all.\n\n"
            "Only requested executables are staged; runtime configs, shared\n"
            "script modules, and DLL/SO dependencies need a separate install.\n\n"
            "Examples:\n"
            "  python3 build.py tools --out artifacts\n"
            "  python3 build.py auth world --out artifacts --jobs 4\n"
            "  python3 build.py all --out /srv/trinitycore --build-type Release\n"
            "  python3 build.py bfa --out artifacts --dry-run\n"
            "  python3 build.py tools --out artifacts "
            "-D MYSQL_LIBRARY=/path/libmariadb.so\n"
            "  python3 build.py --list-targets\n"
        ),
    )
    parser.add_argument("targets", nargs="*", metavar="TARGET",
                        help="logical alias or CMake target (default: all)")
    parser.add_argument("-o", "--out", metavar="DIR",
                        help="artifact directory; required for a build")
    parser.add_argument("--build-dir", metavar="DIR",
                        default=str(REPO_ROOT / "build"),
                        help="CMake build tree (default: <repo>/build)")
    parser.add_argument("--build-type", choices=BUILD_TYPES,
                        default="RelWithDebInfo",
                        help="CMake configuration (default: RelWithDebInfo)")
    parser.add_argument("-j", "--jobs", type=positive_int, metavar="N",
                        default=max(1, (os.cpu_count() or 2) // 2),
                        help="parallel jobs (default: half the CPUs)")
    parser.add_argument("--clean", action="store_true",
                        help="delete the build tree before configuring")
    parser.add_argument("-D", "--define", dest="defines", action="append",
                        default=[], metavar="KEY=VALUE",
                        help="extra CMake cache entry; repeatable")
    parser.add_argument("--dry-run", action="store_true",
                        help="print commands and artifacts without changing files")
    parser.add_argument("--list-targets", action="store_true",
                        help="show aliases, CMake targets, and executables")
    return parser


def main(argv=None) -> int:
    parser = make_parser()
    args = parser.parse_args(argv)
    if args.list_targets:
        print_targets()
        return 0
    if not args.out:
        parser.error("--out DIR is required for a build")

    defines = {}
    for item in args.defines:
        if "=" not in item or not item.split("=", 1)[0].strip():
            parser.error(f"--define expects KEY=VALUE, got {item!r}")
        key, value = item.split("=", 1)
        defines[key.strip()] = value

    cmake_targets, artifacts, need_servers, need_tools = resolve(args.targets)
    # The BFA tools do not use the extractor dependency stack (boost, g3d,
    # detour); only request it when an extractor target is being built.
    if cmake_targets and all(t in BFA_TOOLS for t in cmake_targets):
        defines.setdefault("TOOLS_EXTRACTORS", "0")
    out_dir = Path(args.out).expanduser().resolve()
    build_dir = Path(args.build_dir).expanduser().resolve()
    if out_dir == REPO_ROOT:
        parser.error("--out must not be the repository root")
    if build_dir in (REPO_ROOT, Path(build_dir.anchor)) or out_dir == build_dir:
        parser.error("--build-dir/--out must be distinct safe directories")

    cmake = shutil.which("cmake")
    if cmake is None:
        print("build.py: error: cmake not found in PATH", file=sys.stderr)
        return 1
    if not (REPO_ROOT / "CMakeLists.txt").is_file():
        print(f"build.py: error: no CMakeLists.txt in {REPO_ROOT}", file=sys.stderr)
        return 1

    servers = defines.get("SERVERS", "1" if need_servers else "0")
    tools = defines.get("TOOLS", "1" if need_tools else "0")
    if not enabled(servers):
        artifacts = [name for name in artifacts if name not in SERVERS]
    if not enabled(tools):
        artifacts = [name for name in artifacts if name not in TOOLS]

    configure = [
        cmake, "-S", str(REPO_ROOT), "-B", str(build_dir),
        f"-DCMAKE_BUILD_TYPE={args.build_type}",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
        f"-DSERVERS={servers}", f"-DTOOLS={tools}",
    ]
    # User definitions win over derived SERVERS/TOOLS; skip duplicates.
    seen = {"SERVERS", "TOOLS"}
    for key, value in defines.items():
        if key in seen:
            configure = [item for item in configure
                         if not item.startswith(f"-D{key}=")]
        seen.add(key)
        configure.append(f"-D{key}={value}")

    build = [
        cmake, "--build", str(build_dir), "--config", args.build_type,
        "--parallel", str(args.jobs), "--target", *cmake_targets,
    ]

    print(f"Targets:      {' '.join(args.targets) or 'all'} -> "
          f"{' '.join(cmake_targets)}")
    print(f"Build dir:    {build_dir}")
    print(f"Artifact dir: {out_dir}")
    print(f"Options:      SERVERS={servers} TOOLS={tools} "
          f"CMAKE_BUILD_TYPE={args.build_type} jobs={args.jobs}", flush=True)

    try:
        if args.clean and build_dir.exists():
            if not build_dir.is_dir():
                raise BuildError(f"--build-dir is not a directory: {build_dir}")
            print(f"Cleaning build directory: {build_dir}")
            if not args.dry_run:
                shutil.rmtree(build_dir)
        run(configure, args.dry_run)
        run(build, args.dry_run)
        count = stage(build_dir, out_dir, artifacts, args.dry_run)
    except BuildError as exc:
        print(f"build.py: error: {exc}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("build.py: interrupted", file=sys.stderr)
        return 130

    if args.dry_run:
        print("Dry run complete; no files were changed.")
    else:
        print(f"Build complete; {count} artifacts staged in {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())