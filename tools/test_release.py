"""Host test for release.py (tag checks and release notes).

Run: python3 -I tools/test_release.py
"""
import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SPEC = importlib.util.spec_from_file_location("release", os.path.join(HERE, "release.py"))
release = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(release)

V = release.parse_tag


class ParseTag(unittest.TestCase):
    def test_final_and_rc_tags(self):
        self.assertEqual(V("v0.1.0"), release.Version(0, 1, 0, None))
        self.assertEqual(V("v12.0.30"), release.Version(12, 0, 30, None))
        self.assertEqual(V("v0.2.0-rc.3"), release.Version(0, 2, 0, 3))

    def test_malformed_tags_are_rejected(self):
        for bad in ("0.1.0", "v1", "v1.2", "v1.2.3.4", "v01.2.3", "v1.02.3", "v1.2.03",
                    "v1.2.3-rc.0", "v1.2.3-rc", "v1.2.3-beta.1", "v1.2.3-rc.1+x", "V1.2.3", "v1.2.3 "):
            with self.assertRaises(release.ReleaseError, msg=bad):
                V(bad)

    def test_an_rc_sorts_below_its_final_and_above_older_releases(self):
        order = ["v0.1.0", "v0.2.0-rc.1", "v0.2.0-rc.2", "v0.2.0", "v0.10.0", "v1.0.0-rc.1", "v1.0.0"]
        keys = [V(t).key() for t in order]
        self.assertEqual(keys, sorted(keys))
        self.assertEqual(len(set(keys)), len(keys))

    def test_str_round_trips(self):
        for t in ("v0.1.0", "v0.2.0-rc.3", "v10.20.30"):
            self.assertEqual(str(V(t)), t)


class Breaking(unittest.TestCase):
    def test_bang_after_type_or_scope(self):
        for msg in ("feat!: drop the old record", "fix(flash)!: new layout", "refactor(a-b)!: x"):
            self.assertTrue(release.is_breaking(msg), msg)

    def test_footer(self):
        self.assertTrue(release.is_breaking("feat: x\n\nwhy\n\nBREAKING CHANGE: flash layout"))
        self.assertTrue(release.is_breaking("feat: x\n\nBREAKING-CHANGE: flash layout"))

    def test_ordinary_commits_are_not_breaking(self):
        for msg in ("feat: add idle shutoff", "fix(usb): handle a stall", "docs: mention BREAKING CHANGE rules",
                    "feat: wow!", "chore: a ! b\n\nsome body mentioning BREAKING CHANGE: inline"):
            self.assertFalse(release.is_breaking(msg), msg)


class Verify(unittest.TestCase):
    """verify_tag(tag, other_tags, breaking_since_base, v1_validated) -> None or raises."""

    def check(self, tag, others=(), breaking=False, v1="false"):
        return release.verify_tag(tag, list(others), breaking, v1)

    def test_first_release_is_accepted(self):
        self.check("v0.1.0")
        self.check("v0.1.0-rc.1")

    def test_must_be_higher_than_every_other_tag(self):
        self.check("v0.1.1", ["v0.1.0"])
        with self.assertRaisesRegex(release.ReleaseError, "not higher"):
            self.check("v0.1.0", ["v0.1.0"])
        with self.assertRaisesRegex(release.ReleaseError, "not higher"):
            self.check("v0.1.0", ["v0.2.0"])
        with self.assertRaisesRegex(release.ReleaseError, "not higher"):
            self.check("v0.2.0-rc.1", ["v0.2.0"])
        self.check("v0.2.0", ["v0.2.0-rc.1", "v0.1.0"])

    def test_non_release_tags_among_the_others_are_ignored(self):
        self.check("v0.1.0", ["nightly", "battery-presquash", "v1"])

    def test_breaking_change_needs_a_minor_bump_on_0x(self):
        self.check("v0.2.0", ["v0.1.0"], breaking=True)
        self.check("v0.2.0-rc.1", ["v0.1.0"], breaking=True)
        with self.assertRaisesRegex(release.ReleaseError, "breaking"):
            self.check("v0.1.1", ["v0.1.0"], breaking=True)
        with self.assertRaisesRegex(release.ReleaseError, "breaking"):
            self.check("v0.1.1-rc.1", ["v0.1.0"], breaking=True)

    def test_breaking_change_from_a_final_after_its_rc_is_judged_against_the_last_final(self):
        self.check("v0.2.0", ["v0.1.0", "v0.2.0-rc.1"], breaking=True)
        with self.assertRaisesRegex(release.ReleaseError, "breaking"):
            self.check("v0.1.1", ["v0.1.0", "v0.1.1-rc.1"], breaking=True)

    def test_breaking_change_needs_a_major_bump_from_1x(self):
        self.check("v2.0.0", ["v1.4.0"], breaking=True, v1="true")
        with self.assertRaisesRegex(release.ReleaseError, "breaking"):
            self.check("v1.5.0", ["v1.4.0"], breaking=True, v1="true")

    def test_breaking_change_is_irrelevant_for_the_first_release(self):
        self.check("v0.1.0", [], breaking=True)

    def test_major_one_is_locked_until_validated(self):
        for tag in ("v1.0.0", "v1.0.0-rc.1", "v2.3.4"):
            with self.assertRaisesRegex(release.ReleaseError, "V1_VALIDATED"):
                self.check(tag, ["v0.9.0"])
        for flag in ("", "false", "True", "yes", "1"):
            with self.assertRaisesRegex(release.ReleaseError, "V1_VALIDATED"):
                self.check("v1.0.0", ["v0.9.0"], v1=flag)
        self.check("v1.0.0", ["v0.9.0"], v1="true")

    def test_the_lock_does_not_touch_0x(self):
        self.check("v0.99.0", ["v0.98.0"], v1="")


class Notes(unittest.TestCase):
    COMMITS = [
        ("aaaaaaa1", "feat(idle): switch idle controllers off", ""),
        ("bbbbbbb2", "fix(usb): handle a stall", ""),
        ("ccccccc3", "docs: restructure the README", ""),
        ("ddddddd4", "refactor!: new flash layout", ""),
        ("eeeeeee5", "perf: faster scan", ""),
        ("fffffff6", "feat: new thing", "BREAKING CHANGE: pairings are lost"),
        ("1111111a", "wip stuff without a type", ""),
    ]

    def notes(self, tag="v0.2.0", commits=None, sha="ab" * 32):
        return release.build_notes(tag, self.COMMITS if commits is None else commits, sha)

    def test_groups_in_a_fixed_order(self):
        text = self.notes()
        order = [text.index(h) for h in ("## Breaking changes", "## Features", "## Fixes", "## Other changes")]
        self.assertEqual(order, sorted(order))

    def test_commits_land_in_the_right_group_with_short_hashes(self):
        text = self.notes()
        section = {}
        for block in text.split("## ")[1:]:
            title, _, body = block.partition("\n")
            section[title] = body
        self.assertIn("refactor!: new flash layout (ddddddd)", section["Breaking changes"])
        self.assertIn("feat: new thing (fffffff)", section["Breaking changes"])
        self.assertNotIn("feat: new thing", section["Features"])
        self.assertIn("feat(idle): switch idle controllers off (aaaaaaa)", section["Features"])
        self.assertIn("fix(usb): handle a stall (bbbbbbb)", section["Fixes"])
        self.assertIn("perf: faster scan (eeeeeee)", section["Fixes"])
        self.assertIn("docs: restructure the README (ccccccc)", section["Other changes"])
        self.assertIn("wip stuff without a type (1111111)", section["Other changes"])

    def test_empty_groups_are_omitted(self):
        text = self.notes(commits=[("aaaaaaa1", "fix: a bug", "")])
        self.assertNotIn("## Breaking changes", text)
        self.assertNotIn("## Features", text)
        self.assertIn("## Fixes", text)

    def test_no_commits_still_produces_the_footer(self):
        text = self.notes(commits=[])
        self.assertNotIn("##  ", text)
        self.assertIn("RPI-RP2", text)

    def test_footer_has_flashing_steps_checksum_and_asset_name(self):
        text = self.notes()
        self.assertIn("bc250rx-v0.2.0.uf2", text)
        self.assertIn("BOOTSEL", text)
        self.assertIn("ab" * 32, text)
        self.assertIn("SHA-256", text)

    def test_0x_releases_carry_the_validation_caveat_and_1x_do_not(self):
        self.assertIn("hardware validation", self.notes("v0.2.0"))
        self.assertNotIn("hardware validation", self.notes("v1.0.0"))

    def test_rc_is_marked_as_a_test_build(self):
        self.assertIn("release candidate", self.notes("v0.2.0-rc.1"))
        self.assertNotIn("release candidate", self.notes("v0.2.0"))


def c(subject, body=""):
    return ("a" * 40, subject, body)


class NextVersion(unittest.TestCase):
    def nxt(self, base, commits):
        result = release.next_version(None if base is None else V(base), commits)
        return None if result is None else str(result)

    def test_the_first_release_is_0_1_0_whatever_the_commits(self):
        self.assertEqual(self.nxt(None, [c("docs: readme")]), "v0.1.0")
        self.assertEqual(self.nxt(None, [c("feat: a"), c("fix: b")]), "v0.1.0")

    def test_nothing_releasable_proposes_nothing(self):
        self.assertIsNone(self.nxt("v0.1.0", []))
        self.assertIsNone(self.nxt("v0.1.0", [c("docs: x"), c("chore: y"), c("ci: z"), c("test: t"),
                                              c("build: b"), c("refactor: r"), c("style stuff")]))

    def test_a_fix_bumps_the_patch(self):
        self.assertEqual(self.nxt("v0.3.1", [c("fix(bt): x"), c("docs: y")]), "v0.3.2")
        self.assertEqual(self.nxt("v0.3.1", [c("perf: x")]), "v0.3.2")
        self.assertEqual(self.nxt("v0.3.1", [c("revert: x")]), "v0.3.2")

    def test_a_feature_bumps_the_minor_and_resets_the_patch(self):
        self.assertEqual(self.nxt("v0.3.1", [c("fix: a"), c("feat(idle): b")]), "v0.4.0")

    def test_a_breaking_change_bumps_the_minor_on_0x(self):
        self.assertEqual(self.nxt("v0.3.1", [c("fix!: a")]), "v0.4.0")
        self.assertEqual(self.nxt("v0.3.1", [c("docs: a", "BREAKING CHANGE: layout")]), "v0.4.0")

    def test_from_1x_a_breaking_change_bumps_the_major(self):
        self.assertEqual(self.nxt("v1.2.3", [c("feat!: a")]), "v2.0.0")
        self.assertEqual(self.nxt("v1.2.3", [c("feat: a")]), "v1.3.0")
        self.assertEqual(self.nxt("v1.2.3", [c("fix: a")]), "v1.2.4")

    def test_a_proposal_always_passes_its_own_check(self):
        for base, commits in (("v0.3.1", [c("feat!: a")]), ("v0.3.1", [c("fix: a")]), ("v1.2.3", [c("feat!: a")])):
            tag = self.nxt(base, commits)
            release.verify_tag(tag, [base], any(release.is_breaking(f"{s}\n\n{b}") for _, s, b in commits), "true")


class HardwareChecks(unittest.TestCase):
    def test_firmware_changes_always_get_the_baseline_checks(self):
        checks = release.hardware_checks([c("fix: a")])
        text = "\n".join(checks)
        self.assertIn("previous release", text)
        self.assertIn("pairings and settings", text)

    def test_scopes_add_their_own_checks_once(self):
        checks = release.hardware_checks([c("fix(bt): a"), c("feat(bt): b"), c("fix(usb): c"), c("feat(idle): d")])
        text = "\n".join(checks)
        self.assertEqual(text.count("Bluetooth:"), 1)
        self.assertIn("USB:", text)
        self.assertIn("Idle shutoff:", text)
        self.assertNotIn("Power button:", text)

    def test_unknown_scopes_only_get_the_baseline(self):
        self.assertEqual(release.hardware_checks([c("fix(weird): a")]), release.hardware_checks([c("fix: a")]))

    def test_every_commit_type_that_can_change_the_firmware_gets_the_baseline(self):
        for kind in ("feat", "fix", "perf", "refactor", "revert", "build"):
            checks = release.hardware_checks([c(f"{kind}: a")])
            self.assertEqual(len(checks), 2, kind)
            self.assertNotIn("No hardware check", checks[0], kind)

    def test_changes_that_cannot_affect_the_firmware_need_no_hardware_check(self):
        checks = release.hardware_checks([c("docs: a"), c("ci: b"), c("test: c"), c("chore: d")])
        self.assertEqual(len(checks), 1)
        self.assertIn("No hardware check", checks[0])


class HardwareChecksFromPaths(unittest.TestCase):
    def test_a_mislabelled_firmware_change_still_gets_its_checks(self):
        text = "\n".join(release.hardware_checks([c("docs: tidy")], paths=["src/bt/platform.cpp"]))
        self.assertIn("pairings and settings", text)
        self.assertIn("Bluetooth:", text)

    def test_paths_that_cannot_change_the_firmware_need_no_check(self):
        paths = ["README.md", "docs/side-channel.md", ".github/workflows/ci.yml", "tests/compat_test.cpp",
                 "tools/release.py", "CONTRIBUTING.md", "LICENSE"]
        checks = release.hardware_checks([c("docs: a")], paths=paths)
        self.assertEqual(len(checks), 1)
        self.assertIn("No hardware check", checks[0])

    def test_an_unknown_path_is_treated_as_firmware(self):
        for path in ("pico_sdk_import.cmake", "CMakeLists.txt", "cmake/x.cmake", "something-new"):
            checks = release.hardware_checks([c("docs: a")], paths=[path])
            self.assertEqual(len(checks), 2, path)

    def test_paths_select_the_area_checks(self):
        cases = {
            "src/usb/identity.cpp": "USB:",
            "src/core/idle_store.cpp": "Idle shutoff:",
            "src/core/pairing_slots.cpp": "Receiver:",
            "src/core/identity_record.cpp": "Receiver:",
            "src/core/power_policy.cpp": "Power button:",
        }
        for path, label in cases.items():
            text = "\n".join(release.hardware_checks([c("chore: a")], paths=[path]))
            self.assertIn(label, text, path)

    def test_the_first_release_has_no_previous_release_to_upgrade_from(self):
        text = "\n".join(release.hardware_checks([c("feat: a")], paths=["src/main.cpp"], first_release=True))
        self.assertIn("first release", text)
        self.assertNotIn("previous release", text)
        self.assertIn("power cycle", text)

    def test_the_summary_uses_the_first_release_checks(self):
        text = release.build_summary("v0.1.0", None, [c("feat: a")], ["src/main.cpp"])
        self.assertNotIn("previous release", text.replace("Previous release", ""))


class ReauditFixes(unittest.TestCase):
    def test_version_names_are_limited_to_the_32_bytes_the_firmware_reports(self):
        ok = "v0.0.1" + "0" * 26
        self.assertEqual(len(ok), 32)
        V(ok)
        with self.assertRaisesRegex(release.ReleaseError, "32"):
            V(ok + "0")

    def test_an_rc_proposal_is_refused_once_its_final_release_exists(self):
        release.verify_tag("v0.1.0-rc.1", [], False, "false")
        with self.assertRaisesRegex(release.ReleaseError, "not higher"):
            release.verify_tag("v0.1.0-rc.1", ["v0.1.0"], False, "false")

    def test_config_headers_and_patches_map_to_their_area(self):
        cases = {
            "src/tusb_config.h": "USB:",
            "src/btstack_config.h": "Bluetooth:",
            "patches/btstack-fix.patch": "Bluetooth:",
            "src/usb/identity_switch.cpp": "Receiver:",
        }
        for path, label in cases.items():
            text = "\n".join(release.hardware_checks([c("chore: unscoped")], paths=[path]))
            self.assertIn(label, text, path)

    def test_the_summary_names_the_release_artifact_not_the_dev_build(self):
        text = release.build_summary("v0.2.0", "v0.1.0", [c("fix: a")], ["src/main.cpp"])
        self.assertIn("bc250rx-release", text)
        self.assertIn("bc250rx-v0.2.0-release.uf2", text)


class Summary(unittest.TestCase):
    def test_lists_the_version_the_commits_and_the_checks(self):
        text = release.build_summary("v0.2.0", "v0.1.0", [c("feat(idle): add shutoff"), c("docs: x")])
        self.assertIn("v0.2.0", text)
        self.assertIn("v0.1.0", text)
        self.assertIn("feat(idle): add shutoff", text)
        self.assertIn("Idle shutoff:", text)
        self.assertIn("Approve", text)

    def test_first_release_has_no_previous_version(self):
        text = release.build_summary("v0.1.0", None, [c("feat: a")])
        self.assertIn("first release", text)


def git(repo, *args):
    env = {
        "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@example.invalid",
        "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@example.invalid",
        "PATH": os.environ.get("PATH", ""), "HOME": repo,
        "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_SYSTEM": os.devnull,
    }
    return subprocess.run(["git", "-C", repo, *args], check=True, capture_output=True, text=True, env=env).stdout


class RepoIntegration(unittest.TestCase):
    """The git-reading parts, against a throwaway repository."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = self.tmp.name
        git(self.repo, "init", "-q", "-b", "main")
        self.n = 0

    def tearDown(self):
        self.tmp.cleanup()

    def commit(self, message):
        self.n += 1
        git(self.repo, "commit", "-q", "--allow-empty", "-m", message)

    def test_range_collects_commits_since_the_last_final_release(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.commit("fix: two")
        self.commit("feat!: three")
        git(self.repo, "tag", "v0.2.0-rc.1")
        self.commit("fix: four")
        git(self.repo, "tag", "v0.2.0")
        base, commits = release.commits_since_last_final(self.repo, "v0.2.0")
        self.assertEqual(base, "v0.1.0")
        self.assertEqual([c[1] for c in commits], ["fix: four", "feat!: three", "fix: two"])
        self.assertTrue(all(len(c[0]) == 40 for c in commits))

    def test_first_release_covers_the_whole_history(self):
        self.commit("feat: one")
        self.commit("fix: two")
        git(self.repo, "tag", "v0.1.0")
        base, commits = release.commits_since_last_final(self.repo, "v0.1.0")
        self.assertIsNone(base)
        self.assertEqual(len(commits), 2)

    def test_the_tagged_commit_must_be_on_main(self):
        self.commit("feat: one")
        git(self.repo, "checkout", "-q", "-b", "side")
        self.commit("feat: off main")
        git(self.repo, "tag", "v0.1.0")
        with self.assertRaisesRegex(release.ReleaseError, "not on main"):
            release.require_on_branch(self.repo, "v0.1.0", "main")
        git(self.repo, "checkout", "-q", "main")
        git(self.repo, "merge", "-q", "--ff-only", "side")
        release.require_on_branch(self.repo, "v0.1.0", "main")

    def test_check_runs_end_to_end(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.commit("feat!: break")
        git(self.repo, "tag", "v0.1.1")
        with self.assertRaisesRegex(release.ReleaseError, "breaking"):
            release.check(self.repo, "v0.1.1", "main", "false")
        git(self.repo, "tag", "v0.2.0")
        release.check(self.repo, "v0.2.0", "main", "false")

    def test_next_proposes_from_the_last_final_release(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.assertIsNone(release.propose(self.repo, "HEAD"))
        self.commit("docs: only docs")
        self.assertIsNone(release.propose(self.repo, "HEAD"))
        self.commit("fix: a fix")
        self.assertEqual(release.propose(self.repo, "HEAD")[0], "v0.1.1")
        self.commit("feat: a feature")
        tag, base, commits = release.propose(self.repo, "HEAD")
        self.assertEqual((tag, base, len(commits)), ("v0.2.0", "v0.1.0", 4 - 1))

    def test_a_release_candidate_does_not_count_as_the_base(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.commit("feat: two")
        git(self.repo, "tag", "v0.2.0-rc.1")
        self.assertEqual(release.propose(self.repo, "HEAD")[0], "v0.2.0")

    def test_the_first_release_is_proposed_without_any_tag(self):
        self.commit("docs: start")
        tag, base, commits = release.propose(self.repo, "HEAD")
        self.assertEqual((tag, base, len(commits)), ("v0.1.0", None, 1))

    def test_check_refuses_a_ref_for_a_tag_that_already_exists(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.commit("feat: two")
        with self.assertRaisesRegex(release.ReleaseError, "already exists"):
            release.check(self.repo, "v0.1.0", "main", "false", ref="HEAD")

    def test_check_accepts_a_ref_for_a_tag_that_does_not_exist_yet(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.commit("feat!: break")
        release.check(self.repo, "v0.2.0", "main", "false", ref="HEAD")
        with self.assertRaisesRegex(release.ReleaseError, "breaking"):
            release.check(self.repo, "v0.1.1", "main", "false", ref="HEAD")
    def released_file(self, *tags):
        path = os.path.join(self.repo, ".released")
        with open(path, "w") as f:
            f.write("".join(t + "\n" for t in tags))
        return path

    def test_the_baseline_is_the_last_published_release_not_any_tag(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.commit("fix: two")
        git(self.repo, "tag", "v1.0.0")  # a stray tag that was never released
        self.commit("fix: three")
        tag, base, commits = release.propose(self.repo, "HEAD", released=["v0.1.0"])
        self.assertEqual((tag, base, len(commits)), ("v0.1.1", "v0.1.0", 2))
        release.check(self.repo, "v0.1.1", "main", "false", ref="HEAD", released=["v0.1.0"])

    def test_an_unreleased_tag_with_the_proposed_name_is_still_a_conflict(self):
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        self.commit("fix: two")
        git(self.repo, "tag", "v0.1.1")  # left over, never released
        self.commit("fix: three")
        tag = release.propose(self.repo, "HEAD", released=["v0.1.0"])[0]
        self.assertEqual(tag, "v0.1.1")
        with self.assertRaisesRegex(release.ReleaseError, "already exists"):
            release.check(self.repo, tag, "main", "false", ref="HEAD", released=["v0.1.0"])

    def test_changed_paths_since_the_last_release(self):
        with open(os.path.join(self.repo, "a.txt"), "w") as f:
            f.write("a")
        git(self.repo, "add", "a.txt")
        self.commit("feat: one")
        git(self.repo, "tag", "v0.1.0")
        os.makedirs(os.path.join(self.repo, "src", "bt"))
        with open(os.path.join(self.repo, "src", "bt", "x.cpp"), "w") as f:
            f.write("x")
        git(self.repo, "add", "src/bt/x.cpp")
        self.commit("docs: mislabelled")
        self.assertEqual(release.changed_paths(self.repo, "v0.1.0", "HEAD"), ["src/bt/x.cpp"])
        self.assertEqual(release.changed_paths(self.repo, None, "HEAD"), ["a.txt", "src/bt/x.cpp"])
    def test_a_stale_approval_fails_the_recheck_for_the_same_commit(self):
        self.commit("feat: one")
        released = []
        release.check(self.repo, "v0.1.0-rc.1", "main", "false", ref="HEAD", released=released)
        release.check(self.repo, "v0.1.0", "main", "false", ref="HEAD", released=released)
        git(self.repo, "tag", "v0.1.0")  # the final shipped first
        with self.assertRaises(release.ReleaseError):
            release.check(self.repo, "v0.1.0-rc.1", "main", "false", ref="HEAD", released=["v0.1.0"])


class Cli(unittest.TestCase):
    def run_cli(self, *args, env=None):
        merged = {"PATH": os.environ.get("PATH", "")}
        merged.update(env or {})
        return subprocess.run([sys.executable, "-I", os.path.join(HERE, "release.py"), *args],
                              capture_output=True, text=True, env=merged)

    def test_bad_tag_exits_nonzero_with_a_message(self):
        result = self.run_cli("check", "--tag", "1.0")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("1.0", result.stderr)

    def test_notes_prints_markdown(self):
        with tempfile.TemporaryDirectory() as repo:
            git(repo, "init", "-q", "-b", "main")
            git(repo, "commit", "-q", "--allow-empty", "-m", "feat: hello")
            git(repo, "tag", "v0.1.0")
            result = self.run_cli("notes", "--tag", "v0.1.0", "--repo", repo, "--sha256", "cd" * 32)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("feat: hello", result.stdout)
        self.assertIn("cd" * 32, result.stdout)

    def test_next_prints_the_proposed_tag_or_nothing(self):
        with tempfile.TemporaryDirectory() as repo:
            git(repo, "init", "-q", "-b", "main")
            git(repo, "commit", "-q", "--allow-empty", "-m", "feat: hello")
            git(repo, "tag", "v0.1.0")
            quiet = self.run_cli("next", "--repo", repo)
            git(repo, "commit", "-q", "--allow-empty", "-m", "fix: more")
            result = self.run_cli("next", "--repo", repo)
            summary = self.run_cli("summary", "--repo", repo, "--tag", "v0.1.1", "--ref", "HEAD")
        self.assertEqual((quiet.returncode, quiet.stdout), (0, ""))
        self.assertEqual((result.returncode, result.stdout.strip()), (0, "v0.1.1"))
        self.assertEqual(summary.returncode, 0, summary.stderr)
        self.assertIn("fix: more", summary.stdout)
    def test_released_file_sets_the_baseline(self):
        with tempfile.TemporaryDirectory() as repo:
            git(repo, "init", "-q", "-b", "main")
            git(repo, "commit", "-q", "--allow-empty", "-m", "feat: hello")
            git(repo, "tag", "v0.1.0")
            git(repo, "commit", "-q", "--allow-empty", "-m", "fix: more")
            git(repo, "tag", "v5.0.0")
            released = os.path.join(repo, "released.txt")
            with open(released, "w") as f:
                f.write("v0.1.0\n")
            result = self.run_cli("next", "--repo", repo, "--released", released)
        self.assertEqual((result.returncode, result.stdout.strip()), (0, "v0.1.1"), result.stderr)

if __name__ == "__main__":
    unittest.main()
