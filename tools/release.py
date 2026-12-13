#!/usr/bin/env python3
"""Release tag checks and release notes for bc250rx.

  python3 -I tools/release.py next                       # the version to propose, or nothing
  python3 -I tools/release.py check --tag v0.2.0 [--ref SHA] [--branch origin/main]
  python3 -I tools/release.py summary --tag v0.2.0 [--ref SHA]
  python3 -I tools/release.py notes --tag v0.2.0 --sha256 <hex> [--ref SHA]

`next` works out the version from the Conventional Commit types since the last
final release. `check` is the gate the release workflow runs before anything
is published (`--ref` names the commit when the tag does not exist yet);
the V1_VALIDATED environment variable is the owner's switch for tags of major
version 1 and above (see CONTRIBUTING.md). `summary` prints what the owner
reads before approving: the commits and the hardware checks they call for.
`notes` prints the release notes (Markdown) built from the commit subjects
since the previous final release. GitHub's own generated notes list merged pull requests, which
this repository does not use.

Standard library only.
"""
import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from typing import List, Optional, Sequence, Tuple

_TAG = re.compile(r"v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-rc\.([1-9][0-9]*))?")
_BANG = re.compile(r"[a-z]+(\([^)]*\))?!:")
_TYPE = re.compile(r"([a-z]+)(\([^)]*\))?(!)?:")
_FOOTER = re.compile(r"^BREAKING[ -]CHANGE:", re.MULTILINE)
_SHA256 = re.compile(r"[0-9a-f]{64}")

# One commit as read from git: (full hash, subject, body).
Commit = Tuple[str, str, str]


class ReleaseError(Exception):
    pass


@dataclass(frozen=True)
class Version:
    major: int
    minor: int
    patch: int
    rc: Optional[int]

    def key(self) -> Tuple[int, int, int, int, int]:
        # A release candidate sorts below its own final release.
        return (self.major, self.minor, self.patch, 1 if self.rc is None else 0, self.rc or 0)

    def __str__(self) -> str:
        base = f"v{self.major}.{self.minor}.{self.patch}"
        return base if self.rc is None else f"{base}-rc.{self.rc}"


def parse_tag(tag: str) -> Version:
    match = _TAG.fullmatch(tag)
    if not match:
        raise ReleaseError(
            f"{tag!r} is not a release tag: expected vMAJOR.MINOR.PATCH or vMAJOR.MINOR.PATCH-rc.N")
    major, minor, patch, rc = match.groups()
    return Version(int(major), int(minor), int(patch), int(rc) if rc else None)


def _release_versions(tags: Sequence[str]) -> List[Version]:
    out = []
    for tag in tags:
        try:
            out.append(parse_tag(tag))
        except ReleaseError:
            pass
    return out


def is_breaking(message: str) -> bool:
    """A Conventional Commit marked with `!` or carrying a BREAKING CHANGE footer."""
    subject = message.split("\n", 1)[0]
    return bool(_BANG.match(subject)) or bool(_FOOTER.search(message))


def verify_tag(tag: str, other_tags: Sequence[str], breaking: bool, v1_validated: str) -> None:
    """Raise ReleaseError unless `tag` may be released.

    `other_tags` are the existing tags (without `tag` itself); tags that are not
    release tags are ignored. `breaking` says whether any commit since the last
    final release is a breaking change.
    """
    version = parse_tag(tag)
    if version.major >= 1 and v1_validated != "true":
        raise ReleaseError(
            f"{tag}: major version {version.major} stays locked until the owner sets the "
            "repository variable V1_VALIDATED to true after hardware validation")
    others = _release_versions(other_tags)
    if others and version.key() <= max(v.key() for v in others):
        newest = max(others, key=lambda v: v.key())
        raise ReleaseError(f"{tag} is not higher than the existing release tag {newest}")
    finals = [v for v in others if v.rc is None and v.key() < version.key()]
    if breaking and finals:
        base = max(finals, key=lambda v: v.key())
        if base.major >= 1:
            ok, need = version.major > base.major, "a major bump"
        else:
            ok, need = (version.major, version.minor) > (base.major, base.minor), "a minor bump"
        if not ok:
            raise ReleaseError(
                f"{tag}: commits since {base} include a breaking change, which needs {need}")


def _git(repo: str, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(["git", "-C", repo, *args], capture_output=True, text=True)


def _git_ok(repo: str, *args: str) -> str:
    result = _git(repo, *args)
    if result.returncode != 0:
        raise ReleaseError(f"git {' '.join(args)} failed: {result.stderr.strip()}")
    return result.stdout


def _tags(repo: str) -> List[str]:
    return _git_ok(repo, "tag", "--list", "v*").split()


def _log(repo: str, base: Optional[str], ref: str) -> List[Commit]:
    span = f"{base}..{ref}" if base else ref
    out = _git_ok(repo, "log", "--format=%H%x1f%s%x1f%b%x1e", span)
    commits = []
    for record in out.split("\x1e"):
        record = record.strip("\n")
        if record:
            commit_hash, subject, body = record.split("\x1f", 2)
            commits.append((commit_hash, subject, body.strip()))
    return commits


def commits_since_last_final(repo: str, tag: str, ref: Optional[str] = None) -> Tuple[Optional[str], List[Commit]]:
    """The previous final release tag below `tag` (None for the first release) and
    the commits after it up to `ref` (default: the tag itself), newest first."""
    version = parse_tag(tag)
    finals = [v for v in _release_versions(_tags(repo)) if v.rc is None and v.key() < version.key()]
    base = str(max(finals, key=lambda v: v.key())) if finals else None
    return base, _log(repo, base, ref or tag)


def require_on_branch(repo: str, ref: str, branch: str) -> None:
    result = _git(repo, "merge-base", "--is-ancestor", f"{ref}^{{commit}}", branch)
    if result.returncode == 1:
        raise ReleaseError(f"{ref} is not on {branch}")
    if result.returncode != 0:
        raise ReleaseError(f"cannot compare {ref} with {branch}: {result.stderr.strip()}")


def check(repo: str, tag: str, branch: str, v1_validated: str, ref: Optional[str] = None) -> None:
    parse_tag(tag)
    if ref is not None and tag in _tags(repo):
        raise ReleaseError(f"{tag} already exists; a released version is never reused")
    require_on_branch(repo, ref or tag, branch)
    others = [t for t in _tags(repo) if t != tag]
    _, commits = commits_since_last_final(repo, tag, ref)
    breaking = any(is_breaking(f"{subject}\n\n{body}") for _, subject, body in commits)
    verify_tag(tag, others, breaking, v1_validated)


def next_version(base: Optional[Version], commits: Sequence[Commit]) -> Optional[Version]:
    """The version to propose after `base` (the last final release, None for the
    first release), or None when no commit since is worth a release. Breaking
    changes and features bump the minor number on 0.x; from 1.0.0 a breaking
    change bumps the major number. Fixes, performance work and reverts bump the
    patch number. Documentation, CI, tests and refactoring alone do not release."""
    if base is None:
        return Version(0, 1, 0, None)
    bump = None
    for _, subject, body in commits:
        match = _TYPE.match(subject)
        kind = match.group(1) if match else ""
        if is_breaking(f"{subject}\n\n{body}"):
            bump = "breaking"
            break
        if kind == "feat":
            bump = "minor"
        elif kind in ("fix", "perf", "revert") and bump is None:
            bump = "patch"
    if bump is None:
        return None
    if bump == "breaking":
        if base.major >= 1:
            return Version(base.major + 1, 0, 0, None)
        return Version(0, base.minor + 1, 0, None)
    if bump == "minor":
        return Version(base.major, base.minor + 1, 0, None)
    return Version(base.major, base.minor, base.patch + 1, None)


def propose(repo: str, ref: str) -> Optional[Tuple[str, Optional[str], List[Commit]]]:
    """(tag, previous final tag, commits since it) to propose for `ref`, or None."""
    finals = [v for v in _release_versions(_tags(repo)) if v.rc is None]
    base = max(finals, key=lambda v: v.key()) if finals else None
    base_tag = str(base) if base else None
    commits = _log(repo, base_tag, ref)
    version = next_version(base, commits)
    if version is None:
        return None
    return str(version), base_tag, commits


# Commit types that can change what the firmware does.
_FIRMWARE_TYPES = {"feat", "fix", "perf", "refactor", "revert", "build"}

_BASELINE_CHECKS = [
    "Flash the build over the previous release: pairings and settings survive.",
    "Reconnect a paired controller of each family you own: input reaches the host.",
]

_SCOPE_CHECKS = [
    (("bt", "ble"), "Bluetooth: reconnect after a power cycle and after the controller has been idle."),
    (("usb",), "USB: the host enumerates the receiver and a game or `evtest` sees input."),
    (("idle",), "Idle shutoff: a short timeout powers the controller off, and it comes back "
                "with its PS or Xbox button."),
    (("receiver",), "Receiver: pair a new controller and switch between the two families."),
    (("power",), "Power button: a controller press wakes or powers the host as configured."),
]


def hardware_checks(commits: Sequence[Commit]) -> List[str]:
    """The hardware checks the owner should do before approving, from what changed."""
    scopes = set()
    firmware = False
    for _, subject, _ in commits:
        match = _TYPE.match(subject)
        if match and match.group(1) in _FIRMWARE_TYPES:
            firmware = True
            if match.group(2):
                scopes.add(match.group(2)[1:-1])
    if not firmware:
        return ["No hardware check needed: nothing since the last release can change the firmware."]
    checks = list(_BASELINE_CHECKS)
    for names, text in _SCOPE_CHECKS:
        if scopes.intersection(names):
            checks.append(text)
    return checks


def build_summary(tag: str, base: Optional[str], commits: Sequence[Commit]) -> str:
    lines = [f"## Proposed release {tag}", ""]
    lines.append(f"Previous release: {base}." if base else "This is the first release.")
    lines += ["", f"{len(commits)} commit(s) since then:", ""]
    lines += [f"- {subject} ({commit_hash[:7]})" for commit_hash, subject, _ in commits]
    lines += ["", "### Check on hardware before approving", ""]
    lines += [f"- [ ] {check}" for check in hardware_checks(commits)]
    lines += ["", "Flash the `.uf2` from this run's artifacts, then Approve in the `release` "
              "environment (Review deployments). Rejecting publishes nothing."]
    return "\n".join(lines) + "\n"


def build_notes(tag: str, commits: Sequence[Commit], sha256: str) -> str:
    version = parse_tag(tag)
    groups = {"Breaking changes": [], "Features": [], "Fixes": [], "Other changes": []}
    for commit_hash, subject, body in commits:
        match = _TYPE.match(subject)
        kind = match.group(1) if match else ""
        if is_breaking(f"{subject}\n\n{body}"):
            name = "Breaking changes"
        elif kind == "feat":
            name = "Features"
        elif kind in ("fix", "perf"):
            name = "Fixes"
        else:
            name = "Other changes"
        groups[name].append(f"- {subject} ({commit_hash[:7]})")
    parts = []
    for name, lines in groups.items():
        if lines:
            parts.append(f"## {name}\n\n" + "\n".join(lines))
    install = [
        "## Install",
        "",
        f"Download `bc250rx-{tag}.uf2`, hold BOOTSEL while plugging the Pico W in, and "
        "copy the file to the `RPI-RP2` drive that appears.",
        "",
        f"SHA-256 of the `.uf2`: `{sha256}`",
    ]
    if version.rc is not None:
        install += ["", "This is a release candidate for testing, not a final release."]
    if version.major == 0:
        install += ["", "This is a 0.x release: the receiver has not completed hardware validation "
                    "yet, and behaviour may change between minor releases."]
    parts.append("\n".join(install))
    return "\n\n".join(parts) + "\n"


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0], allow_abbrev=False)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("check", "notes", "summary", "next"):
        cmd = sub.add_parser(name, allow_abbrev=False)
        cmd.add_argument("--repo", default=".")
        if name != "next":
            cmd.add_argument("--tag", required=True)
            cmd.add_argument("--ref", help="the commit to release, when the tag does not exist yet")
    sub.choices["next"].add_argument("--ref", default="HEAD")
    sub.choices["check"].add_argument("--branch", default="origin/main")
    sub.choices["notes"].add_argument("--sha256", required=True)
    args = parser.parse_args(argv)
    try:
        if args.command == "next":
            proposal = propose(args.repo, args.ref)
            if proposal:
                print(proposal[0])
        elif args.command == "check":
            check(args.repo, args.tag, args.branch, os.environ.get("V1_VALIDATED", ""), args.ref)
            print(f"{args.tag}: ok")
        elif args.command == "summary":
            parse_tag(args.tag)
            base, commits = commits_since_last_final(args.repo, args.tag, args.ref)
            sys.stdout.write(build_summary(args.tag, base, commits))
        else:
            if not _SHA256.fullmatch(args.sha256):
                raise ReleaseError("--sha256 must be 64 lowercase hex digits")
            parse_tag(args.tag)
            _, commits = commits_since_last_final(args.repo, args.tag, args.ref)
            sys.stdout.write(build_notes(args.tag, commits, args.sha256))
    except ReleaseError as err:
        print(f"error: {err}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
