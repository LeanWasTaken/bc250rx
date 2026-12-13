# Releasing bc250rx

bc250rx uses [Semantic Versioning](https://semver.org/). A release is a git tag
named `vMAJOR.MINOR.PATCH`, optionally `vMAJOR.MINOR.PATCH-rc.N` for a release
candidate. Releases are published on the
[Releases page](https://github.com/LeanWasTaken/bc250rx/releases); every other
build is a CI artifact.

## Choosing the number

The public surface is what a user or a tool depends on:

- the flash layout, meaning stored settings and paired controllers;
- the side-channel protocol that `tools/side_status.py` speaks;
- the USB identity the host sees;
- the documented settings and their defaults.

| Change | Bump |
|---|---|
| Bug fix, no change to the surface | patch |
| New feature, new setting, new side-channel capability | minor |
| A change that loses stored settings or pairings, breaks an older tool, or alters what an existing receiver does without the user asking | breaking |

While the version is `0.x`, a breaking change bumps the minor number. From
`1.0.0` it bumps the major number, but the aim is to never need that: flash
records are versioned and migrated, and the side channel advertises
capabilities, so new firmware reads old settings and old tools keep working.

Mark a breaking commit with `!` after the type (`feat(flash)!: ...`) or a
`BREAKING CHANGE:` footer. The release check uses that marker, and the release
notes list those commits first.

## 0.x until hardware validation

The project stays on `0.x` until the receiver, the power manager and the
configurator have been validated on hardware. The release workflow refuses any
tag of major version 1 or higher unless the repository variable
`V1_VALIDATED` is set to `true`. Only the owner sets it, once, at that point.

## Cutting a release

1. Make sure `main` holds what you want to ship and CI is green.
2. Optionally push a release candidate first: `git tag v0.2.0-rc.1` and
   `git push origin v0.2.0-rc.1`. It is published as a pre-release.
3. Push the final tag: `git tag v0.2.0` and `git push origin v0.2.0`.
4. The **Release** workflow runs:
   - `verify` checks the tag: its format, that it is on `main`, that it is
     higher than every earlier release tag, that a breaking commit since the
     last release comes with a big enough bump, and the `0.x` lock above;
   - `ci` runs the host tests and builds the firmware;
   - `publish` waits for the owner's approval of the `release` environment,
     then creates the GitHub Release with `bc250rx-<tag>.uf2`, its SHA-256
     file and notes generated from the commit subjects.
5. Approve the deployment in GitHub (Actions, the run, **Review deployments**).
   Rejecting it publishes nothing and is how to abandon a release.

## Mistakes

- Never move or reuse a tag that has been released. Fix forward with a new
  patch version.
- A release that was published by mistake is deleted from the Releases page
  by the owner, and its tag is left alone or deleted deliberately.
- If `verify` fails, read its message, fix the cause, and push a new tag; a
  tag that failed `verify` can be deleted, since nothing was published.

## Build artifacts

Every push to `main` and every pull request builds the release and developer
firmware. The `.uf2` files are attached to the workflow run as artifacts, kept
for 30 days, and named `bc250rx-<version>-release.uf2` and
`bc250rx-<version>-dev.uf2`. Between tags the version looks like
`v0.1.0-14-gabc1234`: the last tag, the number of commits since it and the
commit. The firmware reports the same string over the side channel.
