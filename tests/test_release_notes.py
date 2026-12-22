"""tools/release_notes.py: a tag's section of CHANGELOG.md, the text of its GitHub release."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from paths import ROOT

sys.path.insert(0, str(ROOT / 'tools'))
from release_notes import notes, section, test_builds  # noqa: E402
from tidy_releases import new_body, plan  # noqa: E402

CHANGELOG = """# Changelog

Intro text.

## v0.2 (2026-11-09)

- Second.
  Wrapped line.

## v0.10

- Tenth.

## v0.1

- First.
"""


class SectionTests(unittest.TestCase):
    def test_section_runs_to_the_next_heading(self):
        self.assertEqual(section(CHANGELOG, 'v0.2'), '- Second.\n  Wrapped line.')

    def test_last_section_runs_to_the_end(self):
        self.assertEqual(section(CHANGELOG, 'v0.1'), '- First.')

    def test_tag_must_match_whole(self):
        self.assertEqual(section(CHANGELOG, 'v0.10'), '- Tenth.')
        self.assertIsNone(section(CHANGELOG, 'v0'))
        self.assertIsNone(section(CHANGELOG, 'v0.3'))

    def test_repository_changelog_has_a_section_for_each_tag(self):
        tags = subprocess.run(['git', 'tag', '-l', 'v*'], cwd=ROOT, capture_output=True, text=True)
        if tags.returncode != 0:
            self.skipTest('git is not available')
        text = (ROOT / 'CHANGELOG.md').read_text(encoding='utf-8')
        for tag in tags.stdout.split():
            self.assertTrue(section(text, tag), f'CHANGELOG.md has no section for {tag}')


BUILDS = """# Changelog

## v0.6

This is a test build (pre-release).

- Six.

## v0.5

- Five.

## v0.4.1

This is a test build (pre-release).

- Four, one.

## v0.4

- Four.
"""


def release(tag, pre=False, body='', draft=False):
    return {'id': tag, 'tag_name': tag, 'prerelease': pre, 'draft': draft, 'body': body}


class TestBuildTests(unittest.TestCase):
    def test_full_release_carries_the_test_builds_before_it(self):
        self.assertEqual(test_builds(BUILDS, 'v0.5'), ['v0.4.1'])
        self.assertEqual(test_builds(BUILDS, 'v0.4'), [])
        body = notes(BUILDS, 'v0.5')
        self.assertIn('### v0.4.1\n\n- Four, one.', body)
        self.assertNotIn('(pre-release)', body) # the publish job would take it for one

    def test_pre_release_is_its_own_section(self):
        self.assertEqual(notes(BUILDS, 'v0.6'), section(BUILDS, 'v0.6'))

    def test_tidy_keeps_the_newest_pre_release_and_unknown_ones(self):
        all_releases = [release('v0.6', True), release('v0.5'), release('v0.4.1', True), release('v0.4'),
                        release('other', True)]
        full, old = plan(all_releases, BUILDS)
        self.assertEqual([r['tag_name'] for r in full], ['v0.5', 'v0.4'])
        self.assertEqual([r['tag_name'] for r in old], ['v0.4.1'])

    def test_tidy_deletes_nothing_without_the_full_release(self):
        self.assertEqual(plan([release('v0.4.1', True), release('v0.5', draft=True)], BUILDS)[1], [])

    def test_tidy_keeps_the_install_part(self):
        body = new_body('- Old.\r\n\r\n## Install\r\n\r\nUnzip.\r\n', BUILDS, 'v0.4')
        self.assertEqual(body, '- Four.\n\n## Install\n\nUnzip.\n')


class CommandTests(unittest.TestCase):
    def run_tool(self, *args):
        return subprocess.run([sys.executable, str(ROOT / 'tools' / 'release_notes.py'), *args],
                              capture_output=True, text=True, encoding='utf-8')

    def test_prints_the_section(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'CHANGELOG.md'
            path.write_text(CHANGELOG, encoding='utf-8')
            result = self.run_tool('v0.1', str(path))
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stdout, '- First.\n')

    def test_missing_or_empty_section_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'CHANGELOG.md'
            path.write_text(CHANGELOG + '\n## v0.5\n\n', encoding='utf-8')
            self.assertEqual(self.run_tool('v0.4', str(path)).returncode, 1)
            self.assertEqual(self.run_tool('v0.5', str(path)).returncode, 1)


if __name__ == '__main__':
    unittest.main()
