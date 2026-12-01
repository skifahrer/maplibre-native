"""Where terrain-ios tests a pull request, and the morning report of an upstream one."""

import argparse
import json
import sys
from datetime import datetime

UPSTREAM = ("upstream", "upstream-terrain")
MAC = ("mac", "local")
# 231 ready marks `done-full`; PRs marked before it carry `full`
MARKS = ("done-full", "full")
WAITING = "Waiting for tools/ready's full run on a Mac"
STALE = "Pushed after its full ready run: run tools/ready/ready.py --mark on a Mac"
TESTED = "Tested on a Mac by tools/ready's full run"
# what the morning report weighs: the build and each simulator test step
WEIGHED = ("Build the XCFramework", "Test ")


def where(head_ref, labels):
    """`ci` when this workflow runs the simulator tests, `mac` when ready runs them on a Mac."""
    if head_ref in UPSTREAM or "cloud" in labels:
        return "ci"
    return "mac" if any(name in labels for name in MAC) else "ci"


def mac_status(labels, action):
    """A Mac's pull request: its terrain-ios state and description, and whether its mark goes."""
    if not any(mark in labels for mark in MARKS):
        return "pending", WAITING, False
    # a push after the full run leaves its head untested; ready --mark labels it again
    if action == "synchronize":
        return "pending", STALE, True
    return "success", TESTED, False


def seconds(step):
    if not step.get("started_at") or not step.get("completed_at"):
        return None
    start, end = (datetime.fromisoformat(step[k].replace("Z", "+00:00")) for k in ("started_at", "completed_at"))
    return (end - start).total_seconds()


def weighed(steps):
    return [step for step in steps if step["name"].startswith(WEIGHED)]


def minutes(value):
    return "–" if value is None else f"{value / 60:.1f} min"


def change(now, before):
    if now is None or not before:
        return ""
    return f"{100 * (now - before) / before:+.0f}%"


def report(branch, sha, run_url, steps, baseline_steps, size, baseline_size):
    """The upstream pull request's verdict, its test steps and how size and time moved."""
    ours = weighed(steps)
    failed = [step["name"] for step in ours if step.get("conclusion") not in ("success", "skipped")]
    if failed:
        verdict = f"**Red**: do not merge. Failed: {', '.join(failed)}."
    elif not ours:
        verdict = "**Red**: do not merge. Nothing was built or tested."
    else:
        verdict = "**Green**: every simulator test passed; merge it once the diff reads well."
    before = {step["name"]: seconds(step) for step in weighed(baseline_steps)}
    lines = [
        f"### Nightly `{branch}` at {sha[:7]}",
        "",
        verdict,
        "",
        "| Step | Result | Time | Against master |",
        "| --- | --- | --- | --- |",
    ]
    for step in ours:
        took = seconds(step)
        lines.append(
            f"| {step['name']} | {step.get('conclusion') or 'running'} | {minutes(took)} "
            f"| {change(took, before.get(step['name']))} |"
        )
    lines.append("")
    if size and baseline_size:
        lines.append(
            f"Framework zip: {size / 2**20:.1f} MB, {change(size, baseline_size) or '+0%'} against the last release."
        )
    elif size:
        lines.append(f"Framework zip: {size / 2**20:.1f} MB; no release to weigh it against.")
    lines += ["", f"[The run]({run_url}). Times move ±10% between runners.", "", "@skifahrer"]
    return "\n".join(lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    plan = commands.add_parser("plan", help="print where=, state=, description= and drop_full=")
    plan.add_argument("--head-ref", default="")
    plan.add_argument("--labels", default="", help="the pull request's labels, comma-separated")
    plan.add_argument("--action", default="")
    morning = commands.add_parser("report", help="print the morning report in Markdown")
    morning.add_argument("--branch", required=True)
    morning.add_argument("--sha", required=True)
    morning.add_argument("--run-url", required=True)
    morning.add_argument("--steps", required=True, help="a JSON file of this build job's steps")
    morning.add_argument("--baseline-steps", help="a JSON file of master's last build job's steps")
    morning.add_argument("--size", type=int, default=0)
    morning.add_argument("--baseline-size", type=int, default=0)
    args = parser.parse_args(argv)
    if args.command == "plan":
        labels = [name for name in args.labels.split(",") if name]
        place = where(args.head_ref, labels)
        state, description, drop = mac_status(labels, args.action) if place == "mac" else ("", "", False)
        print(f"where={place}\nstate={state}\ndescription={description}\ndrop_full={str(drop).lower()}")
        return 0

    def load(path):
        try:
            with open(path) as file:
                return json.load(file) or []
        except (OSError, TypeError, ValueError):
            return []

    sys.stdout.write(
        report(
            args.branch,
            args.sha,
            args.run_url,
            load(args.steps),
            load(args.baseline_steps),
            args.size,
            args.baseline_size,
        )
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
