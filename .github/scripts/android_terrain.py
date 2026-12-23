"""What android-terrain builds and releases, and the sample app that takes an AAR by file."""

import argparse
import os
import re
import shutil
import sys

WORKFLOW = ".github/workflows/android-terrain.yml"
SCRIPT = ".github/scripts/android_terrain.py"
# nothing under these reaches the Android library
UNBUILT = re.compile(
    r"^(\.github/|docs/|tools/|platform/(ios|darwin|macos)/|(MODULE\.bazel|BUILD\.bazel|Package\.swift|\.bazel)[^/]*$)"
    r"|\.md$"
)
# GitHub's compare API lists no more files than this
COMPARE_LIMIT = 300
# what MapLibreAndroid/build.gradle.kts takes as `api` and `implementation`, by catalog alias
DEPENDENCIES = (
    "maplibreJavaGeoJSON",
    "maplibreGestures",
    "maplibreJavaTurf",
    "supportAnnotations",
    "supportFragmentV4",
    "okhttp3",
    "timber",
    "interpolator",
    "kotlinxCoroutinesCore",
)


def plan(event, ref, files, released=False, force=False):
    """Whether to build and release, which flavours, and why; `files` is None when unknown."""
    release = event != "pull_request" and ref == "refs/heads/master"
    own = files is not None and (WORKFLOW in files or SCRIPT in files)
    # a change of the pipeline builds what a release would, before it is merged
    flavors = ["opengl", "vulkan"] if release or own else ["opengl"]
    reason = ""
    if files is not None and not files:
        reason = "no file changed"
    elif (
        event != "workflow_dispatch"
        and files is not None
        and not own
        and len(files) < COMPARE_LIMIT
        and all(UNBUILT.search(path) for path in files)
    ):
        reason = "only docs, iOS or other workflows changed"
    if reason:
        return {"build": False, "release": False, "flavors": flavors, "reason": reason}
    if release and released and not force:
        return {"build": False, "release": True, "flavors": flavors, "reason": "already released"}
    return {"build": True, "release": release, "flavors": flavors, "reason": ""}


def changed(path):
    """The changed files the workflow listed, or None when it could not."""
    try:
        with open(path) as file:
            lines = [line.strip() for line in file if line.strip()]
    except (OSError, TypeError, ValueError):
        return None
    return None if "unknown" in lines else lines


def coordinates(catalog, alias):
    """`group:name:version` of a library in Gradle's version catalog."""
    versions = dict(re.findall(r'^(\w+)\s*=\s*"([^"]+)"', catalog, re.MULTILINE))
    entry = re.search(rf"^{alias}\s*=\s*\{{(.*)\}}", catalog, re.MULTILINE)
    if not entry:
        raise KeyError(f"{alias} is not in the version catalog")
    fields = dict(re.findall(r'([\w.]+)\s*=\s*"([^"]+)"', entry.group(1)))
    module = fields.get("module") or f"{fields['group']}:{fields['name']}"
    version = fields.get("version") or versions[fields["version.ref"]]
    return f"{module}:{version}"


def agp_version(plugin):
    """The Android Gradle plugin's version the tree builds with."""
    found = re.search(r'com\.android\.tools\.build:gradle:([\w.-]+)"', plugin)
    if not found:
        raise KeyError("the Android Gradle plugin's version was not found")
    return found.group(1)


# the merger takes no package name without a dot
SAMPLE_PACKAGE = "riki.sample"


def sample(aar, catalog, agp, out):
    """An app project that names the AAR by file, as an app taking the release does."""
    name = os.path.basename(aar)
    dependencies = "".join(f'    implementation("{coordinates(catalog, alias)}")\n' for alias in DEPENDENCIES)
    repositories = "repositories {\n        google()\n        mavenCentral()\n    }"
    files = {
        "settings.gradle.kts": (
            f"pluginManagement {{\n    {repositories}\n}}\n"
            f"dependencyResolutionManagement {{\n    {repositories}\n}}\n"
            'rootProject.name = "sample"\n'
        ),
        "build.gradle.kts": (
            f'plugins {{\n    id("com.android.application") version "{agp}"\n}}\n'
            "android {\n"
            f'    namespace = "{SAMPLE_PACKAGE}"\n'
            "    compileSdk = 34\n"
            "    defaultConfig {\n        minSdk = 23\n        targetSdk = 33\n    }\n"
            "    compileOptions {\n"
            "        sourceCompatibility = JavaVersion.VERSION_11\n"
            "        targetCompatibility = JavaVersion.VERSION_11\n"
            "    }\n}\n"
            f'dependencies {{\n    implementation(files("libs/{name}"))\n{dependencies}}}\n'
        ),
        "gradle.properties": "android.useAndroidX=true\norg.gradle.jvmargs=-Xmx2048M\n",
        "src/main/AndroidManifest.xml": (
            '<manifest xmlns:android="http://schemas.android.com/apk/res/android">\n'
            '    <application>\n        <activity android:name=".Main" android:exported="false"/>\n'
            "    </application>\n</manifest>\n"
        ),
        f"src/main/java/{SAMPLE_PACKAGE.replace('.', '/')}/Main.java": (
            f"package {SAMPLE_PACKAGE};\n\n"
            "import android.app.Activity;\n"
            "import android.os.Bundle;\n\n"
            "import org.maplibre.android.MapLibre;\n"
            "import org.maplibre.android.maps.MapView;\n\n"
            "public class Main extends Activity {\n"
            "    @Override\n"
            "    protected void onCreate(Bundle state) {\n"
            "        super.onCreate(state);\n"
            "        MapLibre.getInstance(this);\n"
            "        setContentView(new MapView(this));\n"
            "    }\n}\n"
        ),
    }
    for path, text in files.items():
        target = os.path.join(out, path)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "w") as file:
            file.write(text)
    os.makedirs(os.path.join(out, "libs"), exist_ok=True)
    shutil.copy(aar, os.path.join(out, "libs", name))


def read(path):
    with open(path) as file:
        return file.read()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    planner = commands.add_parser("plan", help="print build=, release=, flavors= and reason=")
    planner.add_argument("--event", required=True)
    planner.add_argument("--ref", required=True)
    planner.add_argument("--files", help="a file naming each changed path, or `unknown`")
    planner.add_argument("--released", default="false")
    planner.add_argument("--force", default="false")
    maker = commands.add_parser("sample", help="write an app project that takes an AAR by file")
    maker.add_argument("--aar", required=True)
    maker.add_argument("--catalog", required=True, help="gradle/libs.versions.toml")
    maker.add_argument("--plugin", required=True, help="the build script naming the Android Gradle plugin")
    maker.add_argument("--out", required=True)
    args = parser.parse_args(argv)
    if args.command == "plan":
        made = plan(args.event, args.ref, changed(args.files), args.released == "true", args.force == "true")
        print(
            f"build={str(made['build']).lower()}\nrelease={str(made['release']).lower()}\n"
            f"flavors={' '.join(made['flavors'])}\nreason={made['reason']}"
        )
        return 0
    sample(args.aar, read(args.catalog), agp_version(read(args.plugin)), args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
