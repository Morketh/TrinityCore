#!/usr/bin/env python3
"""Configure, build, and stage TrinityCore artifacts for this branch.

The tool names are branch independent: the repository branch and its release
tag decide which client the tools serve, and the client version (including the
build number) is reported so an operator can see at a glance which game build
these binaries target.

Run `python3 build.py --help` for every option,
`python3 build.py --list-targets` for the alias-to-target mapping, and
`python3 build.py --print-version` for the client this branch targets.
"""

from __future__ import annotations

import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent

# Tool sets per product. Each branch carries exactly one set; the names never
# carry a product prefix.
TOOLS_BY_PRODUCT = {
    "tww": ("cdn_downloader",),
    "bfa": ("client_patcher", "client_inspector", "cdn_downloader"),
}

# Branch-name markers. The release tag names the same version, but the branch is
# what a checkout has.
PRODUCT_BRANCH_MARKERS = (("tww", "tww"), ("bfa", "bfa"))

MAP_TOOLS = ("mapextractor", "vmap4extractor", "vmap4assembler", "mmaps_generator")
SERVERS = ("bnetserver", "worldserver")

# Aliases that predate the prefix removal. They stay accepted so existing
# invocations keep working, but they are bound to one product: using them on the
# other branch is an error rather than a silent build of the wrong target.
LEGACY_ALIASES = {
    "bfa": ("bfa", None),
    "bfa-tools": ("bfa", None),
    "bfa-client-builder": ("bfa", ("client_patcher", "client_inspector")),
    "bfa-cdn-downloader": ("bfa", ("cdn_downloader",)),
    "tww": ("tww", None),
    "tww-tools": ("tww", None),
    "tww-cdn-downloader": ("tww", ("cdn_downloader",)),
}

BUILD_TYPES = ("Debug", "Release", "RelWithDebInfo", "MinSizeRel")

VERSION_HEADER = Path("src") / "tools" / "product_version.hpp"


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


def detect_branch() -> str:
    """Active branch of REPO_ROOT, or "" when git cannot answer."""
    try:
        result = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "rev-parse", "--abbrev-ref", "HEAD"],
            capture_output=True, text=True, check=False,
        )
    except OSError:
        return ""
    if result.returncode != 0:
        return ""
    return result.stdout.strip()


def detect_product(branch: str) -> str | None:
    lowered = branch.lower()
    for product, marker in PRODUCT_BRANCH_MARKERS:
        if marker in lowered:
            return product
    return None


def resolve_product(branch: str, override: str) -> str:
    if override != "auto":
        return override
    product = detect_product(branch)
    if product is None:
        raise BuildError(
            "cannot tell which product this branch targets from "
            f"branch {branch!r}; pass --product tww or --product bfa"
        )
    return product


def read_client_version() -> str:
    """Client version+build from src/tools/product_version.hpp."""
    header = REPO_ROOT / VERSION_HEADER
    try:
        text = header.read_text(encoding="utf-8")
    except OSError:
        return "unknown"
    match = re.search(
        r'kClientVersion\[\]\s*=\s*"([^"]+)"', text)
    if match is None:
        return "unknown"
    return match.group(1)


def tool_set(product: str) -> tuple[str, ...]:
    return TOOLS_BY_PRODUCT[product]


def build_aliases(product: str) -> dict:
    tools = tool_set(product)
    aliases = {
        "all": (("all",), SERVERS + MAP_TOOLS + tools, True, True),
        "tools": (tools, tools, False, True),
        "extractors": (MAP_TOOLS, MAP_TOOLS, False, True),
        "downloader": (("cdn_downloader",), ("cdn_downloader",), False, True),
        "auth": (("bnetserver",), ("bnetserver",), True, False),
        "world": (("worldserver",), ("worldserver",), True, False),
        "servers": (SERVERS, SERVERS, True, False),
    }
    if "client_patcher" in tools:
        aliases["patcher"] = (
            ("client_patcher",), ("client_patcher",), False, True)
        aliases["inspector"] = (
            ("client_inspector",), ("client_inspector",), False, True)
    return aliases


def resolve(
    targets: list[str], product: str,
) -> tuple[list[str], list[str], bool, bool]:
    aliases = build_aliases(product)
    tools = tool_set(product)
    names = [name.strip() for name in targets if name.strip()] or ["all"]
    cmake_targets, artifacts = [], []
    need_servers = need_tools = False

    for name in names:
        key = name.lower().replace("_", "-")

        if key in LEGACY_ALIASES:
            legacy_product, legacy_tools = LEGACY_ALIASES[key]
            if legacy_product != product:
                raise BuildError(
                    f"alias {key!r} belongs to product {legacy_product!r} but "
                    f"this branch builds {product!r}; use "
                    f"`build.py {' '.join(tools)}` or the tool name directly"
                )
            group = legacy_tools if legacy_tools is not None else tools
            cmake_targets.extend(group)
            artifacts.extend(group)
            need_tools = True
            continue

        if key in aliases:
            group_targets, group_artifacts, servers, tool_flag = aliases[key]
            cmake_targets.extend(group_targets)
            artifacts.extend(group_artifacts)
            need_servers = need_servers or servers
            need_tools = need_tools or tool_flag
        else:
            # Exact CMake target; keep both option groups enabled.
            cmake_targets.append(name)
            artifacts.append(Path(name).name)
            need_servers = need_tools = True

    if "all" in cmake_targets:
        cmake_targets = ["all"]
        artifacts = list(SERVERS + MAP_TOOLS + tools)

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
        artifact_path = find_executable(build_dir, name)
        if artifact_path is None:
            missing.append(name)
        else:
            found[name] = artifact_path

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


def tree_has_tool_extractors_switch() -> bool:
    """True when src/tools/CMakeLists.txt understands TOOLS_EXTRACTORS.

    The switch exists only on branches whose CMakeLists gates the extractor
    subtree; passing it where it is unknown would be a silent no-op.
    """
    listing = REPO_ROOT / "src" / "tools" / "CMakeLists.txt"
    try:
        return "TOOLS_EXTRACTORS" in listing.read_text(encoding="utf-8")
    except OSError:
        return False


def print_targets(product: str, client_version: str) -> None:
    print(f"Product: {product}")
    print(f"Client:  {client_version}")
    print("Tool targets: " + " ".join(tool_set(product)))
    print("Target aliases:")
    for alias in sorted(build_aliases(product)):
        targets, artifacts, servers, tools = build_aliases(product)[alias]
        print(f"  {alias:<20} cmake: {' '.join(targets)}")
        print(f"  {'':<20} out:   {' '.join(artifacts)} "
              f"[SERVERS={int(servers)} TOOLS={int(tools)}]")
    print("  (legacy aliases accepted: "
          + ", ".join(sorted(LEGACY_ALIASES))
          + " - bound to their own product)")
    print("\nExact CMake target names are also accepted. "
          "With no TARGET argument, 'all' is selected.")


def print_state(exit_code: int) -> str:
    if exit_code == 0:
        return "COMPLETE"
    if exit_code == 2:
        return "PARTIAL"
    if exit_code == 3:
        return "INVALID"
    return f"FAILED({exit_code})"


def run_source_stage(args, product: str) -> int:
    """Build the downloader, then report what the source can provide.

    The probe's exit code is propagated unchanged so a partial CDN is never
    turned into a successful build result.
    """
    if product != "tww":
        print("build.py: error: the source stage exists for the tww tool set",
              file=sys.stderr)
        return 4
    if not args.client_dir and not args.versions_url:
        print("build.py: error: the source stage needs --client-dir or "
              "--versions-url", file=sys.stderr)
        return 4
    if not args.out:
        print("build.py: error: --out DIR is required for the source stage",
              file=sys.stderr)
        return 4

    try:
        cmake_targets, artifacts, need_servers, need_tools = resolve(
            ["downloader"], product)
        del cmake_targets, need_servers, need_tools
        out_dir = Path(args.out).expanduser().resolve()
        build_dir = Path(args.build_dir).expanduser().resolve()
        build_downloader(args, product, out_dir, build_dir)
        stage(build_dir / "cdn_downloader", out_dir, artifacts,
              args.dry_run)
    except BuildError as exc:
        print(f"build.py: error: {exc}", file=sys.stderr)
        return 1

    binary = out_dir / "cdn_downloader"
    if args.dry_run:
        print(f"would run: {binary} --probe")
        return 0
    if not binary.is_file():
        print(f"build.py: error: {binary} was not staged", file=sys.stderr)
        return 1

    command = [str(binary), "--probe"]
    if args.exe:
        command += ["--exe", args.exe]
    if args.client_dir:
        command += ["--client-dir", args.client_dir]
    if args.versions_url:
        command += ["--versions-url", args.versions_url]
    if args.cdn_base:
        command += ["--cdn-base", args.cdn_base]
    if args.cdn_path:
        command += ["--cdn-path", args.cdn_path]
    if args.region:
        command += ["--region", args.region]

    print("+ " + " ".join(shlex.quote(part) for part in command), flush=True)
    result = subprocess.run(command, cwd=REPO_ROOT)
    print(f"source state: {print_state(result.returncode)}")
    return result.returncode


def build_downloader(args, product: str, out_dir: Path, build_dir: Path) -> None:
    """Build cdn_downloader as its own CMake project.

    The tool ships standalone by design, so the source stage never needs the
    server dependency stack that blocks a full tree configure on some hosts.
    """
    del product, out_dir
    cmake = shutil.which("cmake")
    if cmake is None:
        raise BuildError("cmake not found in PATH")
    defines = dict(args.parsed_defines)
    define_args = [f"-D{key}={value}" for key, value in defines.items()]
    tool_dir = REPO_ROOT / "src" / "tools" / "cdn_downloader"
    standalone_build = build_dir / "cdn_downloader"
    configure = [
        cmake, "-S", str(tool_dir), "-B", str(standalone_build),
        f"-DCMAKE_BUILD_TYPE={args.build_type}",
        "-DDOWNLOADER_BUILD_TESTS=OFF",
    ] + define_args
    build = [
        cmake, "--build", str(standalone_build), "--config", args.build_type,
        "--parallel", str(args.jobs), "--target", "cdn_downloader",
    ]
    run(configure, args.dry_run)
    run(build, args.dry_run)


def make_parser(product: str | None, client_version: str) -> argparse.ArgumentParser:
    tools = " ".join(tool_set(product)) if product else "<branch dependent>"
    parser = argparse.ArgumentParser(
        prog="build.py",
        description=(
            "Configure, build, and stage TrinityCore artifacts. "
            f"Branch product: {product or 'unknown'}; "
            f"client: {client_version}."
        ),
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            f"Tool targets on this branch: {tools}\n"
            "Aliases: all, tools, downloader, extractors, auth, world, "
            "servers, source\n"
            "Patcher aliases exist only on branches that build them.\n"
            "Legacy bfa-*/tww-* aliases are still accepted but are rejected "
            "on the wrong branch.\n"
            "Exact CMake target names are accepted too. Default: all.\n\n"
            "Only requested executables are staged; runtime configs, shared\n"
            "script modules, and DLL/SO dependencies need a separate install.\n\n"
            "Examples:\n"
            "  python3 build.py tools --out artifacts\n"
            "  python3 build.py downloader --out artifacts --dry-run\n"
            "  python3 build.py auth world --out artifacts --jobs 4\n"
            "  python3 build.py all --out /srv/trinitycore --build-type Release\n"
            "  python3 build.py source --out artifacts --client-dir /games/wow\n"
            "      --cdn-base http://cdn.example      (exit 0/2/3 = "
            "COMPLETE/PARTIAL/INVALID)\n"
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
    parser.add_argument("--product", choices=("auto", "tww", "bfa"),
                        default="auto",
                        help="branch product; default comes from the branch")
    parser.add_argument("--print-version", action="store_true",
                        help="print the client version this branch targets")
    parser.add_argument("--client-dir", metavar="DIR",
                        help="source stage: local client root")
    parser.add_argument("--versions-url", metavar="URL",
                        help="source stage: versions URL instead of a client")
    parser.add_argument("--cdn-base", metavar="URL",
                        help="source stage: CDN base URL")
    parser.add_argument("--cdn-path", metavar="PATH",
                        help="source stage: content path, e.g. tpr/wow")
    parser.add_argument("--region", metavar="NAME",
                        help="source stage: region row to use")
    parser.add_argument("--exe", metavar="PATH",
                        help="source stage: client executable to scan")
    parser.add_argument("--standalone-tools", action="store_true",
                        help="configure src/tools/<tool> as its own CMake "
                             "project instead of the repository tree")
    parser.add_argument("--dry-run", action="store_true",
                        help="print commands and artifacts without changing files")
    parser.add_argument("--list-targets", action="store_true",
                        help="show aliases, CMake targets, and executables")
    return parser


def main(argv=None) -> int:
    branch = detect_branch()
    product_guess = detect_product(branch)
    client_version = read_client_version()
    parser = make_parser(product_guess, client_version)
    args = parser.parse_args(argv)

    if args.print_version:
        print(f"product: {product_guess or 'unknown'}")
        print(f"branch:  {branch or 'unknown'}")
        print(f"client:  {client_version}")
        return 0

    try:
        product = resolve_product(branch, args.product)
    except BuildError as exc:
        print(f"build.py: error: {exc}", file=sys.stderr)
        return 1

    if args.list_targets:
        print_targets(product, client_version)
        return 0

    args.parsed_defines = []
    for item in args.defines:
        if "=" not in item or not item.split("=", 1)[0].strip():
            parser.error(f"--define expects KEY=VALUE, got {item!r}")
        key, value = item.split("=", 1)
        args.parsed_defines.append((key.strip(), value))

    wants_source = "source" in [
        name.strip().lower() for name in args.targets if name.strip()]

    if wants_source:
        return run_source_stage(args, product)

    if not args.out:
        parser.error("--out DIR is required for a build")

    defines = dict(args.parsed_defines)

    try:
        cmake_targets, artifacts, need_servers, need_tools = resolve(
            args.targets, product)
    except BuildError as exc:
        print(f"build.py: error: {exc}", file=sys.stderr)
        return 1

    # Tool-only builds skip the extractor dependency stack (boost, g3d,
    # detour) on branches whose CMake supports the switch.
    tools_only = bool(cmake_targets) and all(
        target in tool_set(product) for target in cmake_targets)
    if tools_only and not args.standalone_tools and tree_has_tool_extractors_switch():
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
        print(f"build.py: error: no CMakeLists.txt in {REPO_ROOT}",
              file=sys.stderr)
        return 1

    servers = defines.get("SERVERS", "1" if need_servers else "0")
    tools = defines.get("TOOLS", "1" if need_tools else "0")
    all_tools = set(MAP_TOOLS) | set(tool_set(product))
    if not enabled(servers):
        artifacts = [name for name in artifacts if name not in SERVERS]
    if not enabled(tools):
        artifacts = [name for name in artifacts if name not in all_tools]

    source_dir = REPO_ROOT
    if args.standalone_tools:
        if len(cmake_targets) != 1 or cmake_targets[0] not in tool_set(product):
            parser.error("--standalone-tools needs exactly one tool target")
        source_dir = REPO_ROOT / "src" / "tools" / cmake_targets[0]
        build_dir = build_dir / cmake_targets[0]
        if not (source_dir / "CMakeLists.txt").is_file():
            print(f"build.py: error: no standalone project in {source_dir}",
                  file=sys.stderr)
            return 1

    configure = [
        cmake, "-S", str(source_dir), "-B", str(build_dir),
        f"-DCMAKE_BUILD_TYPE={args.build_type}",
        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
    ]
    if not args.standalone_tools:
        # The standalone tool project has no SERVERS/TOOLS switches.
        configure += [f"-DSERVERS={servers}", f"-DTOOLS={tools}"]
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

    print(f"Product:      {product} (client {client_version})")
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
