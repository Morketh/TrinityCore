#!/usr/bin/env python3
"""Self-tests for build.py (BP1-BP14).

Run from the repository root:

    python3 build_selftest.py

No network access, no CMake, no compiler: subprocesses and staging are mocked
where the test is about control flow, and a three-line shell script stands in
for the downloader binary when a real child process is needed.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

REPO_ROOT = Path(__file__).resolve().parent
BUILD_PY = REPO_ROOT / "build.py"

spec = importlib.util.spec_from_file_location("buildpy", BUILD_PY)
assert spec is not None and spec.loader is not None
buildpy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(buildpy)


def capture(main_argv):
    """Run build.py's main() and return (code, stdout, stderr)."""
    out, err = io.StringIO(), io.StringIO()
    code = 0
    try:
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = buildpy.main(main_argv)
    except SystemExit as exc:            # argparse errors
        code = int(exc.code) if exc.code is not None else 0
    return code, out.getvalue(), err.getvalue()


class DetectionTests(unittest.TestCase):
    def test_bp1_tww_branch_detection(self):
        self.assertEqual(
            buildpy.detect_product("collective/tww-11.2.5-modernization"),
            "tww")

    def test_bp2_bfa_branch_detection(self):
        self.assertEqual(
            buildpy.detect_product("collective/bfa-8.3.7-modernization"),
            "bfa")

    def test_bp3_explicit_tww_selection(self):
        self.assertEqual(
            buildpy.resolve_product("collective/bfa-8.3.7-modernization",
                                    "tww"), "tww")

    def test_bp4_explicit_bfa_selection(self):
        self.assertEqual(
            buildpy.resolve_product("collective/tww-11.2.5-modernization",
                                    "bfa"), "bfa")

    def test_unknown_branch_requires_explicit_product(self):
        with self.assertRaises(buildpy.BuildError) as caught:
            buildpy.resolve_product("feature/whatever", "auto")
        self.assertIn("--product", str(caught.exception))


class ToolSelectionTests(unittest.TestCase):
    def test_bp5_downloader_target_selection(self):
        for product in ("tww", "bfa"):
            targets, artifacts, servers, tools = buildpy.resolve(
                ["downloader"], product)
            self.assertEqual(targets, ["cdn_downloader"])
            self.assertEqual(artifacts, ["cdn_downloader"])
            self.assertFalse(servers)
            self.assertTrue(tools)

    def test_tool_sets_carry_no_product_prefix(self):
        for product, names in buildpy.TOOLS_BY_PRODUCT.items():
            for name in names:
                self.assertNotIn("tww_", name)
                self.assertNotIn("bfa_", name)
                self.assertTrue(name.startswith(
                    ("cdn_", "client_")), name)

    def test_patcher_alias_only_on_its_product(self):
        aliases_bfa = buildpy.build_aliases("bfa")
        aliases_tww = buildpy.build_aliases("tww")
        self.assertIn("patcher", aliases_bfa)
        self.assertNotIn("patcher", aliases_tww)

    def test_bp11_legacy_alias_compatibility(self):
        targets, artifacts, _, _ = buildpy.resolve(["bfa-tools"], "bfa")
        self.assertEqual(targets, list(buildpy.TOOLS_BY_PRODUCT["bfa"]))
        targets, _, _, _ = buildpy.resolve(["bfa"], "bfa")
        self.assertEqual(targets, list(buildpy.TOOLS_BY_PRODUCT["bfa"]))

    def test_bp13_wrong_product_alias_rejected(self):
        with self.assertRaises(buildpy.BuildError) as caught:
            buildpy.resolve(["bfa-client-builder"], "tww")
        self.assertIn("belongs to product", str(caught.exception))


class StagingTests(unittest.TestCase):
    def test_bp6_executable_path_handling(self):
        with tempfile.TemporaryDirectory() as root:
            build_dir = Path(root) / "build"
            (build_dir / "src" / "tools").mkdir(parents=True)
            (build_dir / "src" / "tools" / "cdn_downloader").write_text("x")
            (build_dir / "CMakeFiles").mkdir()
            (build_dir / "CMakeFiles" / "cdn_downloader").write_text("y")

            found = buildpy.find_executable(build_dir, "cdn_downloader")
            self.assertIsNotNone(found)
            self.assertNotIn("CMakeFiles", found.parts)

            out_dir = Path(root) / "out"
            count = buildpy.stage(build_dir, out_dir, ["cdn_downloader"],
                                  dry_run=False)
            self.assertEqual(count, 1)
            self.assertTrue((out_dir / "cdn_downloader").is_file())

    def test_stage_reports_missing_executables(self):
        with tempfile.TemporaryDirectory() as root:
            build_dir = Path(root) / "build"
            build_dir.mkdir()
            with self.assertRaises(buildpy.BuildError) as caught:
                buildpy.stage(build_dir, Path(root) / "out", ["cdn_downloader"],
                              dry_run=False)
            self.assertIn("were not built", str(caught.exception))

    def test_stage_dry_run_creates_nothing(self):
        with tempfile.TemporaryDirectory() as root:
            out_dir = Path(root) / "out"
            count = buildpy.stage(Path(root) / "build", out_dir,
                                  ["cdn_downloader"], dry_run=True)
            self.assertEqual(count, 0)
            self.assertFalse(out_dir.exists())


class ProcessTests(unittest.TestCase):
    def test_bp7_repository_root_detection_from_other_cwd(self):
        previous = os.getcwd()
        try:
            os.chdir(tempfile.gettempdir())
            code, out, _ = capture(["--print-version"])
        finally:
            os.chdir(previous)
        self.assertEqual(code, 0)
        self.assertIn("client:", out)
        self.assertIn(buildpy.read_client_version(), out)

    def test_bp8_missing_dependency(self):
        original_which = buildpy.shutil.which
        buildpy.shutil.which = lambda name: None
        try:
            code, _, err = capture(["tools", "--out", "artifacts", "--dry-run"])
        finally:
            buildpy.shutil.which = original_which
        self.assertEqual(code, 1)
        self.assertIn("cmake not found", err)

    def test_bp9_subprocess_failure_propagates(self):
        class Result:
            returncode = 3

        original_run = buildpy.subprocess.run
        buildpy.subprocess.run = lambda *a, **k: Result()
        try:
            with self.assertRaises(buildpy.BuildError) as caught:
                buildpy.run(["false"], dry_run=False)
        finally:
            buildpy.subprocess.run = original_run
        self.assertIn("status 3", str(caught.exception))

    def test_bp12_no_destructive_cleanup(self):
        code, _, err = capture(
            ["tools", "--out", "artifacts", "--clean",
             "--build-dir", str(REPO_ROOT)])
        self.assertEqual(code, 2)
        self.assertIn("distinct safe directories", err)

    def test_bp14_help_and_argument_validation(self):
        code, out, _ = capture(["--list-targets"])
        self.assertEqual(code, 0)
        self.assertIn("cdn_downloader", out)

        code, _, err = capture(["--help"])
        self.assertEqual(code, 0)
        self.assertIn("client", err + out)

        code, _, err = capture(["tools"])
        self.assertEqual(code, 2)
        self.assertIn("--out", err)

        code, _, err = capture(["tools", "--out", "x", "-D", "novalue"])
        self.assertEqual(code, 2)
        self.assertIn("KEY=VALUE", err)


class SourceStageTests(unittest.TestCase):
    def make_args(self, out_dir, client_dir: "str | None" = "/games/wow"):
        return SimpleNamespace(
            out=str(out_dir),
            build_dir=str(Path(out_dir) / "build"),
            client_dir=client_dir,
            versions_url=None,
            cdn_base="http://cdn.example",
            cdn_path="tpr/wow",
            region="us",
            exe=None,
            dry_run=False,
            jobs=1,
            build_type="Release",
            parsed_defines=[],
        )

    def run_stage_with_fake_binary(self, exit_code):
        with tempfile.TemporaryDirectory() as root:
            out_dir = Path(root) / "out"
            out_dir.mkdir()
            binary = out_dir / "cdn_downloader"
            binary.write_text(f"#!/bin/sh\nexit {exit_code}\n")
            binary.chmod(binary.stat().st_mode | stat.S_IEXEC)

            original_build = buildpy.build_downloader
            original_stage = buildpy.stage
            setattr(buildpy, "build_downloader", lambda *a, **k: None)
            setattr(buildpy, "stage", lambda *a, **k: 0)
            try:
                code = buildpy.run_source_stage(
                    self.make_args(out_dir), "tww")
            finally:
                setattr(buildpy, "build_downloader", original_build)
                setattr(buildpy, "stage", original_stage)
            return code

    def test_bp10_partial_source_is_propagated(self):
        self.assertEqual(self.run_stage_with_fake_binary(2), 2)

    def test_partial_maps_to_partial_state_name(self):
        self.assertEqual(buildpy.print_state(0), "COMPLETE")
        self.assertEqual(buildpy.print_state(2), "PARTIAL")
        self.assertEqual(buildpy.print_state(3), "INVALID")

    def test_complete_source_returns_zero(self):
        self.assertEqual(self.run_stage_with_fake_binary(0), 0)

    def test_source_stage_requires_a_source(self):
        with tempfile.TemporaryDirectory() as root:
            args = self.make_args(Path(root), client_dir=None)
            code = buildpy.run_source_stage(args, "tww")
            self.assertEqual(code, 4)


class VersionTests(unittest.TestCase):
    def test_client_version_is_read_from_the_header(self):
        version = buildpy.read_client_version()
        self.assertRegex(version, r"^\d+\.\d+\.\d+\.\d+$")

    def test_version_header_exists(self):
        self.assertTrue((REPO_ROOT / buildpy.VERSION_HEADER).is_file())


if __name__ == "__main__":
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
