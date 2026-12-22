"""Print a release's section of CHANGELOG.md, for the text of its GitHub release.

The section is the one headed `## <tag>` (anything after the tag on that line is allowed, such as a
date), up to the next `## ` heading. The CI publish job puts it above the download instructions.
A full release also carries the sections of the pre-releases since the full release before it (those
that say "(pre-release)"), so their changes stay on GitHub once the pre-releases are deleted
(tools/tidy_releases.py).

Usage: python tools/release_notes.py TAG [CHANGELOG]
Exits 1 when the tag has no section or an empty one, so a release cannot go out without notes.
"""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent


def section(text, tag):
    """The body of `## tag` in `text`, stripped; None when there is no such heading."""
    lines = None
    for line in text.splitlines():
        if line.startswith('## '):
            if lines is not None:
                break
            words = line[3:].split()
            if words and words[0] == tag:
                lines = []
        elif lines is not None:
            lines.append(line)
    return None if lines is None else '\n'.join(lines).strip()


PRE = '(pre-release)'


def tags(text):
    """The tags of CHANGELOG.md's sections, newest first."""
    return [line[3:].split()[0] for line in text.splitlines() if line.startswith('## ') and line[3:].split()]


def is_pre(text, tag):
    return PRE in (section(text, tag) or '')


def test_builds(text, tag):
    """The pre-releases a full release `tag` takes in, newest first; none for a pre-release."""
    order = tags(text)
    if tag not in order or is_pre(text, tag):
        return []
    found = []
    for older in order[order.index(tag) + 1:]:
        if not is_pre(text, older):
            break
        found.append(older)
    return found


def notes(text, tag):
    """section(), and for a full release the changes of its test builds under it."""
    body = section(text, tag)
    builds = test_builds(text, tag)
    if not body or not builds:
        return body
    parts = [body, '## Changes from the test builds before it']
    for build in builds:
        # Without the line that calls it a pre-release.
        lines = [line for line in section(text, build).splitlines() if PRE not in line]
        parts.append(f'### {build}\n\n' + '\n'.join(lines).strip())
    return '\n\n'.join(parts)


def main(argv):
    if len(argv) not in (2, 3):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    path = Path(argv[2]) if len(argv) == 3 else ROOT / 'CHANGELOG.md'
    body = notes(path.read_text(encoding='utf-8'), argv[1])
    if not body:
        print(f'{path.name} has no section for {argv[1]} (a "## {argv[1]}" heading with text under it)',
              file=sys.stderr)
        return 1
    sys.stdout.buffer.write((body + '\n').encode('utf-8'))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
