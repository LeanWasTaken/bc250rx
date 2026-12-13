# Contributing to bc250rx

Thanks for your interest in improving bc250rx. Bug reports, hardware test
results and pull requests are all welcome.

## Reporting bugs

Open an issue with the bug report form. The most useful reports include:

- the controller model and the receiver firmware version
  (`sudo python3 -I tools/side_status.py` prints it);
- the host, distribution and kernel version;
- `sudo dmesg | tail -n 50` taken right after the problem;
- with a developer build, the receiver's own log (see below).

Report security problems privately, as described in [SECURITY.md](SECURITY.md).

## Development setup

Follow [Building from source](README.md#building-from-source) to fetch the
pinned dependencies and the toolchain. Two builds are useful while developing:

```sh
# Developer firmware: adds a USB serial log port and a 1200-baud reboot into BOOTSEL.
cmake -S . -B build-dev -G Ninja -DPICO_TOOLCHAIN_PATH=$PWD/.toolchain/arm-gnu-14.2 -DBC250_DEV_LOG=ON
ninja -C build-dev

# Host tests: the controller, pairing and USB logic, run on your computer.
cmake -S tests -B build-host && cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

The developer firmware's log appears on the receiver's serial port (for
example `/dev/ttyACM0` on Linux).

## Code layout

Portable logic lives in `src/core/` and the per-controller translators in
`src/xbox/` and `src/sony/`; all of it is host-tested from `tests/`. The
hardware layers stay thin: `src/bt/` (Bluepad32 and BTstack), `src/usb/`
(TinyUSB) and `src/board/` (pins, LED, BOOTSEL), composed in `src/main.cpp`.

## Guidelines

- **Tests first.** New behaviour and bug fixes come with a host test that fails
  without the change. Tests are deterministic: they use fake time and fake
  transports, never sleeps or real hardware.
- **Keep logic portable.** Decisions belong in `src/core/` or the translators,
  where they can be tested; `src/bt/` and `src/usb/` stay thin.
- **No stuck inputs.** Any path that ends or replaces a controller session must
  send the host a neutral report first.
- **Comments explain why.** Name the protocol source, the invariant or the unit
  rather than restating the code.
- **Formatting.** Format new and changed code with `clang-format` (the
  repository's `.clang-format`). Leave the hand-aligned USB descriptor tables in
  `src/usb/identity.cpp` as they are.
- **Dependencies are pinned.** Do not update submodules or the toolchain as part
  of an unrelated change. New third-party code needs a licence that allows
  distributing it with the firmware, and is recorded in
  [THIRD_PARTY.md](THIRD_PARTY.md).

## AI-assisted contributions

Code written with the help of AI tools is welcome. The contributor who submits
it is fully responsible for it, exactly as for code they wrote by hand, and
must have verified it before opening a pull request:

- **It builds.** You have built the firmware and run the host tests yourself,
  and the result is clean.
- **It works as intended.** You have run it, not just read it, and you can
  explain what it does and why. Changes to Bluetooth, USB or power behaviour
  are tested on real hardware, and the pull request says how.
- **You understand it.** You can answer review questions about the change
  without referring back to the tool that produced it.

Tool output that nobody has built, run and understood is not a contribution,
and pull requests that fall short of this may be closed without a detailed
review. The licence rules under [Guidelines](#guidelines) apply in full: do not
submit generated code that reproduces material from a source whose licence does
not allow distributing it with the firmware.

## Commits

Commits follow [Conventional Commits](https://www.conventionalcommits.org/en/v1.0.0/):

- Types: `feat`, `fix`, `refactor`, `perf`, `docs`, `test`, `build`, `ci`,
  `chore`, `revert`. Add a scope when there is a clear module, for example
  `fix(bt):` or `feat(receiver):`.
- The subject is lowercase and imperative ("add", not "added"), without a
  trailing period, and at most 72 characters including the prefix.
- Write the subject only. Add a body only when the change cannot be understood
  without it, and keep it to a line or two.
- One commit per change, and every commit builds and passes the host tests.

## Pull requests

- Keep each pull request to one topic.
- CI must pass: host tests plus the release and developer firmware builds.
- Say in the description what you tested on real hardware, with which
  controller and host. Changes to Bluetooth or USB behaviour need a hardware
  test.

## Releases

Releases follow [Semantic Versioning](https://semver.org/) and are published on
the [Releases page](https://github.com/LeanWasTaken/bc250rx/releases); every
other build is a CI artifact. The rules below are this project's own process,
built on SemVer and Conventional Commits.

- **Number.** A bug fix is a patch bump and a new feature or setting is a minor
  bump. A *breaking* change is one that loses stored settings or pairings,
  breaks an older `side_status.py`, changes the USB identity, or alters what an
  existing receiver does without the user asking. It bumps the minor number
  while the version is `0.x` and the major number from `1.0.0`. Mark such a
  commit with `!` after the type or a `BREAKING CHANGE:` footer.
- **0.x until hardware validation.** The project stays on `0.x` until the
  receiver, power manager and configurator are validated on hardware. The
  release workflow refuses versions of major 1 or higher unless the
  repository variable `V1_VALIDATED` is `true`; only the owner sets it.
- **Cutting one.** Nobody picks a number or pushes a tag. Every push to `main`
  that holds a feature, a fix or a breaking change makes the Release workflow
  propose the next version from the commit types since the last *published*
  release (a fix is a patch bump, a feature or breaking change is a minor bump
  on `0.x`), check it (no tag of that name exists, higher than every published
  release, a big enough bump for any breaking commit, the `0.x` lock), build
  and test that commit with the version embedded, and list the commits and the
  hardware checks in the run summary. The checks come from the commit types and
  from the files that changed, so a mislabelled firmware change still gets
  them. The proposal then waits for the
  owner to approve the `release` environment; only then is the release created,
  with `bc250rx-<tag>.uf2`, its SHA-256 file and notes built from the commit
  subjects. Rejecting the approval publishes nothing and creates no tag. Once a
  newer automatic proposal has passed its build and tests, it retires older
  automatic ones still waiting; a manually requested candidate is kept. A
  pre-release is made from `main` with the workflow's *Run workflow* button and
  a version such as `v0.2.0-rc.1`.
- **Approving.** The click means the release build named in the run summary
  (artifact `bc250rx-release`, with its SHA-256) was flashed and the listed
  hardware checks passed. After approval the workflow checks the version again,
  and that it ships that exact file, before it creates the release. The
  firmware reports exactly the released version over the side channel.
- **Compatibility is tested.** `tests/compat_test.cpp` holds the bytes a
  released firmware stored and the requests a released tool sends. If it fails,
  the change is breaking: add a migration so the old bytes still read, or mark
  the commit breaking and add the new layout as a further fixture. Never edit an
  existing fixture to make it pass.
- **Mistakes.** A released version is never reused or changed; fix forward with
  a new patch version.
- **Other builds.** Every push to `main` and every pull request uploads
  `bc250rx-<version>-release.uf2` and `-dev.uf2` as workflow artifacts, kept
  for 3 days from a pull request, 7 (dev) or 14 (release) days from `main`, and
  30 days for a release candidate waiting for approval. Between tags the version reads `v0.1.0-14-gabc1234`, and the firmware
  reports the same string over the side channel.
