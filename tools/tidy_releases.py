"""Tidy the GitHub releases of this repository. Run by .github/workflows/tidy-releases.yml.

1. Every full release gets its notes from CHANGELOG.md again, with the changes of the pre-releases
   before it (tools/release_notes.py). Its "## Install" part stays as it is.
2. --verify: a full release whose tag is on a commit GitHub calls unverified gets a commit that
   GitHub signs: the same files, one commit on top. The tag moves there; the downloads stay.
3. --delete: pre-releases whose changes are in a full release's notes are deleted, downloads
   included. Their tags stay. A pre-release newer than the last full release is kept.

Usage: python tools/tidy_releases.py OWNER/REPO [--verify] [--delete] [--dry-run]
Uses the gh command, signed in with write access to the repository.
"""
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from release_notes import notes, tags, test_builds  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
INSTALL = '## Install'


def new_body(old, text, tag):
    """A release's text with its notes made anew; None when CHANGELOG.md does not know the tag."""
    body = notes(text, tag)
    if not body:
        return None
    at = (old or '').replace('\r\n', '\n').find(INSTALL)
    return body + '\n' + ('\n' + old.replace('\r\n', '\n')[at:].strip() + '\n' if at >= 0 else '')


def plan(releases, text):
    """(full releases to refresh, pre-releases that can go): lists of releases. A pre-release only
    goes when a published full release carries its changes."""
    full = [r for r in releases if not r['prerelease'] and not r['draft'] and r['tag_name'] in tags(text)]
    carried = {build for r in full for build in test_builds(text, r['tag_name'])}
    return full, [r for r in releases if r['prerelease'] and r['tag_name'] in carried]


def api(path, method='GET', data=None):
    command = ['gh', 'api', '-X', method, path] + (['--input', '-'] if data is not None else [])
    done = subprocess.run(command, input=json.dumps(data) if data is not None else None,
                          capture_output=True, text=True, encoding='utf-8')
    if done.returncode:
        raise RuntimeError(f'{method} {path}: {done.stderr.strip() or done.stdout.strip()}')
    return json.loads(done.stdout) if done.stdout.strip() else None


def verify(repo, tag):
    """Moves `tag` to a commit signed by GitHub with the same files; says what it did."""
    commit = api(f'repos/{repo}/commits/{tag}')
    if commit['commit']['verification']['verified']:
        return 'verified already'
    signed = api(f'repos/{repo}/git/commits', 'POST',
                 {'message': f'Release {tag}', 'tree': commit['commit']['tree']['sha'], 'parents': [commit['sha']]})
    if not signed['verification']['verified']:
        return 'left as it is: GitHub did not sign the new commit'
    api(f'repos/{repo}/git/refs/tags/{tag}', 'PATCH', {'sha': signed['sha'], 'force': True})
    return f"now on verified commit {signed['sha'][:7]}"


def main(argv):
    options = {a for a in argv[1:] if a.startswith('--')}
    names = [a for a in argv[1:] if not a.startswith('--')]
    if len(names) != 1 or options - {'--verify', '--delete', '--dry-run'}:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    repo, dry = names[0], '--dry-run' in options
    text = (ROOT / 'CHANGELOG.md').read_text(encoding='utf-8')
    full, old = plan(api(f'repos/{repo}/releases?per_page=100'), text)
    failed = 0
    for release in full:
        tag = release['tag_name']
        body = new_body(release['body'], text, tag)
        if not dry:
            api(f"repos/{repo}/releases/{release['id']}", 'PATCH', {'body': body})
        print(f"{tag}: notes updated, with {', '.join(test_builds(text, tag)) or 'no test builds'}")
        if '--verify' in options and not dry:
            try:
                print(f'{tag}: {verify(repo, tag)}')
            except RuntimeError as error: # the notes and the clean-up do not depend on it
                failed = 1
                print(f'{tag}: could not verify: {error}')
    for release in old if '--delete' in options else []:
        if not dry:
            api(f"repos/{repo}/releases/{release['id']}", 'DELETE')
        print(f"{release['tag_name']}: pre-release deleted (its changes are in a full release's notes)")
    return failed


if __name__ == '__main__':
    sys.exit(main(sys.argv))
