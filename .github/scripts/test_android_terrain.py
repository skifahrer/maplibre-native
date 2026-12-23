"""Tests for android_terrain.py: what is built and released, and the sample app."""

import io
import os
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stdout

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import android_terrain  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
MASTER = "refs/heads/master"
PR = "refs/pull/303/merge"


class PlanTests(unittest.TestCase):
    """303: docs and iOS build nothing; master releases."""

    def test_what_builds(self):
        cases = [
            (["src/mln/renderer/render_orchestrator.cpp"], True),
            (["include/mln/map/map.hpp"], True),
            (["platform/android/MapLibreAndroid/build.gradle.kts"], True),
            (["platform/default/src/mln/util/utf.cpp"], True),
            (["platform/linux/src/headless_backend_egl.cpp"], True),
            (["vendor/boost"], True),
            (["CMakeLists.txt"], True),
            (["RIKI.md", "src/a.cpp"], True),
            (["RIKI.md"], False),
            (["platform/android/README.md"], False),
            (["docs/design/x.png"], False),
            (["platform/ios/src/MLNMapView.mm"], False),
            (["platform/darwin/src/MLNStyle.mm"], False),
            (["platform/macos/app/x.m"], False),
            (["MODULE.bazel", "BUILD.bazel", ".bazelrc", "Package.swift"], False),
            ([".github/workflows/terrain-ios.yml", "tools/ready/ready.py"], False),
            ([".github/workflows/android-terrain.yml"], True),
            ([".github/scripts/android_terrain.py"], True),
            ([], False),
        ]
        for files, build in cases:
            with self.subTest(files=files):
                self.assertEqual(android_terrain.plan("pull_request", PR, files)["build"], build)

    def test_unknown_files_build(self):
        self.assertTrue(android_terrain.plan("push", MASTER, None)["build"])

    def test_a_listing_cut_at_the_limit_builds(self):
        files = [f"docs/{i}" for i in range(android_terrain.COMPARE_LIMIT)]
        self.assertTrue(android_terrain.plan("push", MASTER, files)["build"])
        self.assertFalse(android_terrain.plan("push", MASTER, files[1:])["build"])

    def test_only_master_releases(self):
        files = ["src/a.cpp"]
        self.assertTrue(android_terrain.plan("push", MASTER, files)["release"])
        self.assertTrue(android_terrain.plan("workflow_dispatch", MASTER, files)["release"])
        self.assertFalse(android_terrain.plan("pull_request", MASTER, files)["release"])
        self.assertFalse(android_terrain.plan("workflow_dispatch", "refs/heads/x", files)["release"])

    def test_a_dispatch_builds_docs_and_ios(self):
        self.assertTrue(android_terrain.plan("workflow_dispatch", "refs/heads/x", ["RIKI.md"])["build"])
        self.assertFalse(android_terrain.plan("workflow_dispatch", "refs/heads/x", [])["build"])

    def test_released_commit_is_built_only_by_force(self):
        files = ["src/a.cpp"]
        self.assertFalse(android_terrain.plan("push", MASTER, files, released=True)["build"])
        self.assertTrue(android_terrain.plan("workflow_dispatch", MASTER, files, released=True, force=True)["build"])

    def test_flavors(self):
        self.assertEqual(android_terrain.plan("pull_request", PR, ["src/a.cpp"])["flavors"], ["opengl"])
        self.assertEqual(android_terrain.plan("push", MASTER, ["src/a.cpp"])["flavors"], ["opengl", "vulkan"])
        own = android_terrain.plan("pull_request", PR, [android_terrain.WORKFLOW])
        self.assertEqual(own["flavors"], ["opengl", "vulkan"])

    def test_plan_prints_what_the_workflow_reads(self):
        with tempfile.TemporaryDirectory() as folder:
            listed = os.path.join(folder, "files")
            with open(listed, "w") as file:
                file.write("src/a.cpp\n\n")
            out = io.StringIO()
            with redirect_stdout(out):
                android_terrain.main(["plan", "--event", "push", "--ref", MASTER, "--files", listed])
        self.assertEqual(out.getvalue().splitlines(), ["build=true", "release=true", "flavors=opengl vulkan", "reason="])

    def test_an_unlisted_change_is_unknown(self):
        self.assertIsNone(android_terrain.changed(None))
        self.assertIsNone(android_terrain.changed("/nonexistent"))
        with tempfile.NamedTemporaryFile("w") as file:
            file.write("unknown\n")
            file.flush()
            self.assertIsNone(android_terrain.changed(file.name))


class SampleTests(unittest.TestCase):
    """303: an app takes a released AAR by file, so the library's dependencies are its own."""

    PLUGIN = 'implementation("com.android.tools.build:gradle:9.1.1")'
    CATALOG = (
        '[versions]\nv = "6.0.1"\n[libraries]\n'
        'a = { group = "g", name = "n", version.ref = "v" }\n'
        'b = { module = "g:m", version.ref = "v" }\n'
        'c = { group = "g", name = "o", version = "0.0.4" }\n'
    )

    def test_coordinates(self):
        self.assertEqual(android_terrain.coordinates(self.CATALOG, "a"), "g:n:6.0.1")
        self.assertEqual(android_terrain.coordinates(self.CATALOG, "b"), "g:m:6.0.1")
        self.assertEqual(android_terrain.coordinates(self.CATALOG, "c"), "g:o:0.0.4")
        with self.assertRaises(KeyError):
            android_terrain.coordinates(self.CATALOG, "missing")

    def test_agp_version(self):
        self.assertEqual(android_terrain.agp_version(self.PLUGIN), "9.1.1")
        with self.assertRaises(KeyError):
            android_terrain.agp_version("")

    def test_every_dependency_of_the_library_is_named(self):
        with open(os.path.join(ROOT, "platform/android/MapLibreAndroid/build.gradle.kts")) as file:
            build = file.read()
        block = build.split("dependencies {", 1)[1].split("\n}", 1)[0]
        taken = [
            line.split("libs.", 1)[1].rstrip(")")
            for line in block.splitlines()
            if line.strip().startswith(("api(libs.", "implementation(libs."))
        ]
        self.assertEqual(sorted(taken), sorted(android_terrain.DEPENDENCIES))

    def test_the_sample_takes_the_aar_by_file(self):
        root = os.path.join(ROOT, "platform/android")
        with tempfile.TemporaryDirectory() as folder:
            aar = os.path.join(folder, "MapLibreAndroid-opengl-release.aar")
            with open(aar, "w") as file:
                file.write("aar")
            out = os.path.join(folder, "sample")
            android_terrain.main(
                [
                    "sample",
                    "--aar",
                    aar,
                    "--catalog",
                    os.path.join(root, "gradle/libs.versions.toml"),
                    "--plugin",
                    os.path.join(root, "MapLibrePlugin/build.gradle.kts"),
                    "--out",
                    out,
                ]
            )
            with open(os.path.join(out, "build.gradle.kts")) as file:
                made = file.read()
            self.assertIn('implementation(files("libs/MapLibreAndroid-opengl-release.aar"))', made)
            self.assertIn("org.maplibre.gl:maplibre-android-gestures:", made)
            for path in ("libs/MapLibreAndroid-opengl-release.aar", "src/main/java/riki/sample/Main.java"):
                self.assertTrue(os.path.exists(os.path.join(out, path)), path)
            # 303 the manifest merger failed a namespace without a dot: `sample`
            namespace = re.search(r'namespace = "([^"]+)"', made).group(1)
            self.assertRegex(namespace, r"^[a-z]\w*(\.[a-z]\w*)+$")
            main = os.path.join(out, "src/main/java", *namespace.split("."), "Main.java")
            with open(main) as file:
                self.assertIn(f"package {namespace};", file.read())


if __name__ == "__main__":
    unittest.main()
