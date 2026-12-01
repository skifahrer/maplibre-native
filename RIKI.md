# Riki Maps' MapLibre Native

This is maplibre/maplibre-native's `feature/terrain-3d` with `main` merged in, plus our changes as
ordinary commits: iOS switches for settings the core already has, terrain and Metal fixes, and
upstream fixes not merged yet. Riki Maps takes it as a binary release.

What is ours besides those commits:

- `.github/workflows/terrain-ios.yml` and `upstream.yml`, with `.github/scripts/terrain_ios.py`;
  upstream's own workflows stay in the tree but are switched off.
- `platform/ios/riki-test/`: simulator tests of what our changes promise the app.
- `CLAUDE.md` and this file.

## Where a pull request is tested

A pull request labelled `mac` or `local` is tested on the Mac it was made on: `tools/ready/ready.py`
does there what `terrain-ios` does on CI: it builds the XCFramework as a release does, and runs
the core's tests, upstream's iOS tests, ours and the core's terrain and cover tests on a simulator.
`terrain-ios` builds nothing for it; its status stays pending until ready's full run labels it
`done-full`, and a push after that takes the label off until ready marks it again. A change touching
3D needs the full run: `--basic` leaves the simulator out and fails on one. Once marked, the pull
request is ready to merge without waiting for a CI runner. A pull request labelled `cloud`, one from
`upstream` or `upstream-terrain`, and one with neither label is built and tested by `terrain-ios`.
Run `terrain-ios` by hand to test a Mac's branch on CI as well.

## Upstream comes in by pull request

`upstream` runs every night at 01:23 CET. It keeps two branches of ours, each with `master` merged in and
merged again whenever either moves: `upstream` follows upstream's `main`, `upstream-terrain` its
`feature/terrain-3d`. It keeps one pull request open from each into `master` and mentions
@skifahrer when it opens one. Nothing is merged on its own. Once a pull request is merged, its next
one starts from `master`.

`feature/terrain-3d` and our terrain work solve the same problems their own ways, so its pull
request stays red until a pull request of ours per area (camera, tile cover, drapes) brings the two
together; `main` comes in meanwhile.

Each pull request's `terrain-ios` run builds the framework from its head, so from upstream's
changes on top of ours, and runs upstream's iOS tests (`//platform/ios/test:ios_test`), ours
(`//platform/ios/riki-test:riki_test`) and the core's terrain tests on an iOS simulator, one at a
time. Merge only when its `terrain-ios` status is green on the head. When the run ends it comments
on the pull request, mentioning @skifahrer: green or red, which test failed, each test's time
against master's last release build and the framework zip's size against the last release.

When a branch conflicts, `upstream` leaves the conflicting merge out, marks the head red with the
branch's name and, when nothing has merged yet, opens the pull request on an empty booking commit.
Check out the pull request's branch, merge the named branch, resolve, build and push; later nightly
runs merge on top of what you resolved.

Pushing upstream's workflow changes, and having that push start the pipeline, takes an
`UPSTREAM_TOKEN` secret: a token with the `repo` and `workflow` scopes. Without it `upstream`
starts `terrain-ios` on the branch itself and fails on any upstream change to `.github/workflows/`.

It runs on Apple-silicon runners (`macos-26`); Intel runners run the core's timing tests too
slowly. When GitHub has no Mac free it drops the job and the status stays pending; the next
nightly `upstream` run starts it again. Run `terrain-ios` by hand on the branch from the Actions
tab to go sooner.

A pull request or push that changes only `.github/` or `*.md` files is not built: `terrain-ios`
marks it green at once. To try a workflow change, run `terrain-ios` by hand on its branch.

## Releases

Each push to `master` that changes the framework runs `terrain-ios` and publishes
`terrain-<commit>`. A merge that lands while an earlier one is still building stops that build
and starts its own, which releases both changes; the stopped commit gets no release.
The release carries:

- `MapLibre.xcframework.zip`: the dynamic framework, without its dSYMs
- `MapLibre.framework.dSYM.zip`: the device dSYM, for crash symbolication
- `checksum.txt`: the Swift Package Manager checksum of the framework zip

Riki Maps' `maplibre-terrain` workflow then opens its own pull request for that release, which
needs an app build, the `ui-maps` suite and 3D on a simulator before it is merged.
`terrain-ios` can be run by hand from the Actions tab (`force` rebuilds a released commit).

When the release step itself fails (a run the Intel fallback dispatched was refused with HTTP
403), the three files are kept a week as the run's `terrain-<commit>` artifact. Publish them by
hand: `gh run download <run> -n terrain-<commit>`, then `gh release create terrain-<commit>
--target <commit> MapLibre.xcframework.zip MapLibre.framework.dSYM.zip checksum.txt`.
