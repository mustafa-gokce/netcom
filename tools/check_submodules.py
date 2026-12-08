"""Check that every git submodule of the repository sits at the commit that THIRD-PARTY.md pins.

    python3 tools/check_submodules.py [--source-directory DIRECTORY] [--strict]
    python3 tools/check_submodules.py --self-test

THIRD-PARTY.md has one markdown table row per submodule. The header row names the columns, in any order and with any
other columns between them (header words, case does not matter):

    | Path | Repository | Pin | Commit | Licence | ... |
    |------|------------|-----|--------|---------|-----|
    | dep/libzmq | zeromq/libzmq | v4.3.5 | 622fc6dde99ee172ebaa9c8628d85a7a1995a21d | MPL-2.0 | ... |

Path is the column whose header holds "path", Repository "repository" or "upstream", Pin "pin", "tag" or "version",
Commit "commit" or "hash". The path cell may be in backticks. The pin of a submodule without tags is the word commit.
The commit is the full hash or its first 7 to 40 characters. A path inside a submodule (dep/libsodium-cmake/libsodium
is a submodule of the wrapper) is looked up in the checked out submodule that holds it.

The checks, one failure line each, exit code 1 when there is one:
  - the gitlink of every row sits at its commit, and every gitlink of the index has a row
  - .gitmodules and the gitlinks list the same paths
  - a checked out submodule has the pinned commit as HEAD and no modified tracked file (dep/ is never modified)
A submodule that is not checked out cannot be compared with its HEAD, that is only noted unless --strict is given.
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
from collections import namedtuple

# one pinned third-party source: path, repository (owner/name), pin text, tag (None when the pin is a commit), commit
Pin = namedtuple('Pin', 'path repository pin tag commit')

# header words of the THIRD-PARTY.md columns
PATH_WORDS = ('path', 'submodule', 'directory')
REPOSITORY_WORDS = ('repository', 'upstream')
PIN_WORDS = ('pin', 'tag', 'version')
COMMIT_WORDS = ('commit', 'hash')

# pin texts that say there is no tag
NO_TAG_PINS = ('', '-', 'commit', 'none', 'n/a')

# git file mode of a gitlink
GITLINK_MODE = '160000'

# number of hex digits of a full commit hash and of the shortest accepted abbreviation
FULL_HASH_SIZE = 40
MINIMUM_HASH_SIZE = 7


def run_git(directory, *arguments):
    """Return (exit code, standard output) of a git command in a directory, (127, '') without git."""
    # no prompt, untranslated output, and no index refresh: a check writes nothing into the submodules
    environment = dict(os.environ, LC_ALL='C', GIT_TERMINAL_PROMPT='0', GIT_OPTIONAL_LOCKS='0')
    try:
        result = subprocess.run(['git', '-C', directory] + list(arguments), stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, universal_newlines=True, env=environment)
    except OSError:
        return 127, ''
    return result.returncode, result.stdout


def clean_cell(text):
    """Return the text of a table cell without markdown decoration: backticks, emphasis and links."""
    text = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', text)
    return text.replace('`', '').replace('*', '').strip()


def split_row(line):
    """Return the cells of a markdown table row."""
    return [clean_cell(cell) for cell in line.strip().strip('|').split('|')]


def find_column(header, words):
    """Return the index of the first header cell that holds one of the words, None when there is none."""
    for index, cell in enumerate(header):
        if any(word in cell.lower() for word in words):
            return index
    return None


def read_pins(text):
    """Return the pins of the submodule table of THIRD-PARTY.md and the problems found while reading it."""
    pins = []
    problems = []
    header = None
    for line in text.splitlines():
        if not line.lstrip().startswith('|'):
            header = None
            continue
        cells = split_row(line)

        # the header row names the columns, the separator row has no letters
        if header is None:
            columns = [find_column(cells, words) for words in (PATH_WORDS, REPOSITORY_WORDS, PIN_WORDS, COMMIT_WORDS)]
            if columns[0] is not None and columns[3] is not None:
                header = columns
            continue
        if not re.search(r'[A-Za-z0-9]', ''.join(cells)):
            continue
        path_index, repository_index, pin_index, commit_index = header
        path = cells[path_index] if path_index < len(cells) else ''
        if not path.startswith('dep/'):
            continue
        commit_match = re.search(r'\b[0-9a-fA-F]{%d,%d}\b' % (MINIMUM_HASH_SIZE, FULL_HASH_SIZE),
                                 cells[commit_index] if commit_index < len(cells) else '')
        if commit_match is None:
            problems.append('%s: THIRD-PARTY.md has no commit hash in its row' % path)
            continue
        pin = cells[pin_index] if pin_index is not None and pin_index < len(cells) else ''
        repository = cells[repository_index] if repository_index is not None and repository_index < len(cells) else ''
        tag = None if pin.lower() in NO_TAG_PINS or pin.lower().startswith('commit') else pin
        pins.append(Pin(path.rstrip('/'), repository, pin, tag, commit_match.group(0).lower()))
    if not pins:
        problems.append('THIRD-PARTY.md has no submodule table with a path and a commit column')
    return pins, problems


def read_gitlinks(source_directory, relative_directory=''):
    """Return {path: commit} of the gitlinks of the index of a repository, None when git cannot list them."""
    directory = os.path.join(source_directory, relative_directory)
    code, output = run_git(directory, 'ls-files', '--stage')
    if code != 0:
        return None
    gitlinks = {}
    for line in output.splitlines():
        fields, _, path = line.partition('\t')
        mode, commit = fields.split()[0:2]
        if mode == GITLINK_MODE:
            gitlinks[path] = commit
    return gitlinks


def read_gitmodules_paths(source_directory):
    """Return the paths of .gitmodules, None when the file is missing."""
    path = os.path.join(source_directory, '.gitmodules')
    if not os.path.exists(path):
        return None
    with open(path, encoding='utf-8') as source:
        return re.findall(r'^\s*path\s*=\s*(\S+)\s*$', source.read(), re.MULTILINE)


def find_owner(path, gitlinks):
    """Return the longest gitlink path that holds path (itself or a parent), None when there is none."""
    candidates = [link for link in gitlinks if path == link or path.startswith(link + '/')]
    return max(candidates, key=len) if candidates else None


def get_pinned_commit(source_directory, path, gitlinks):
    """Return (commit of the gitlink, None) or (None, the reason it cannot be known) for a pinned path."""
    owner = find_owner(path, gitlinks)
    if owner is None:
        return None, 'no gitlink in the index'
    if owner == path:
        return gitlinks[path], None

    # a gitlink inside a submodule is only known when that submodule is checked out
    inner = read_gitlinks(source_directory, owner)
    if inner is None or path[len(owner) + 1:] not in inner:
        return None, 'inside %s, which is not checked out' % owner
    return inner[path[len(owner) + 1:]], None


def check(source_directory, strict):
    """Return (lines to print, failures) of the comparison of THIRD-PARTY.md, the index and the work tree."""
    lines = []
    failures = []
    third_party = os.path.join(source_directory, 'THIRD-PARTY.md')
    if not os.path.exists(third_party):
        return lines, ['THIRD-PARTY.md is missing']
    with open(third_party, encoding='utf-8') as source:
        pins, problems = read_pins(source.read())
    failures += problems
    gitlinks = read_gitlinks(source_directory)
    if gitlinks is None:
        return lines, failures + ['git cannot list the index of %s' % source_directory]

    # every row against its gitlink
    for pin in pins:
        commit, reason = get_pinned_commit(source_directory, pin.path, gitlinks)
        if commit is None:
            lines.append('%s: not compared, %s' % (pin.path, reason))
            if strict or reason == 'no gitlink in the index':
                failures.append('%s has no gitlink to compare with (%s)' % (pin.path, reason))
            continue
        if not commit.startswith(pin.commit):
            failures.append('%s is at %s, THIRD-PARTY.md pins %s' % (pin.path, commit, pin.commit))
            continue
        lines.append('%s: %s%s' % (pin.path, commit[:12], ' (%s)' % pin.tag if pin.tag else ''))

        # a checked out submodule must have the pinned commit as HEAD and be unmodified
        directory = os.path.join(source_directory, pin.path)
        code, head = run_git(directory, 'rev-parse', 'HEAD') if os.path.isdir(directory) else (1, '')
        if code != 0 or not os.path.exists(os.path.join(directory, '.git')):
            lines.append('%s: not checked out, HEAD not compared' % pin.path)
            if strict:
                failures.append('%s is not checked out' % pin.path)
            continue
        if head.strip() != commit:
            failures.append('%s: HEAD is %s, the gitlink is %s' % (pin.path, head.strip(), commit))
        _, changes = run_git(directory, 'status', '--porcelain', '--untracked-files=no')
        if changes.strip():
            failures.append('%s has modified files, dep/ is never modified: %s' % (
                pin.path, changes.strip().splitlines()[0]))

    # gitlinks and .gitmodules without a row
    pinned_paths = set(pin.path for pin in pins)
    for path in sorted(gitlinks):
        if path not in pinned_paths:
            failures.append('%s is a gitlink without a row in THIRD-PARTY.md' % path)
    module_paths = read_gitmodules_paths(source_directory)
    if module_paths is None:
        failures.append('.gitmodules is missing')
    else:
        for path in sorted(set(module_paths) - set(gitlinks)):
            failures.append('%s is in .gitmodules but not a gitlink of the index' % path)
        for path in sorted(set(gitlinks) - set(module_paths)):
            failures.append('%s is a gitlink but not in .gitmodules' % path)
    return lines, failures


# ---------------------------------------------------------------------------------------------------------------------
# self-test


def make_repository(directory, name, commits=1, tag=None):
    """Create a small git repository with the given number of commits and return its last commit hash."""
    os.makedirs(directory)
    options = ['-c', 'user.name=self-test', '-c', 'user.email=self-test@example.invalid', '-c',
               'commit.gpgsign=false']
    run_git(directory, 'init', '-q')
    commit = ''
    for index in range(commits):
        with open(os.path.join(directory, 'file.txt'), 'w', encoding='utf-8') as output:
            output.write('%s %d\n' % (name, index))
        run_git(directory, 'add', 'file.txt')
        run_git(directory, *(options + ['commit', '-q', '-m', 'commit %d' % index]))
        _, commit = run_git(directory, 'rev-parse', 'HEAD')
    if tag is not None:
        run_git(directory, *(options + ['tag', tag]))
    return commit.strip()


def make_fixture(root, with_nested=True):
    """Create a repository with two submodules, one with a nested one, and return the commits and the table text."""
    library = make_repository(os.path.join(root, 'library'), 'library', 2, 'v1.2.3')
    wrapper_directory = os.path.join(root, 'wrapper')
    nested = make_repository(os.path.join(root, 'nested'), 'nested', 1, '1.0.20-FINAL')
    wrapper = make_repository(wrapper_directory, 'wrapper', 1)
    if with_nested:
        run_git(wrapper_directory, 'update-index', '--add', '--cacheinfo', '%s,%s,libsodium' % (GITLINK_MODE, nested))
    source = os.path.join(root, 'source')
    os.makedirs(os.path.join(source, 'dep'))
    run_git(source, 'init', '-q')
    for name, commit in (('library', library), ('wrapper', wrapper)):
        run_git(source, 'update-index', '--add', '--cacheinfo', '%s,%s,dep/%s' % (GITLINK_MODE, commit, name))
    with open(os.path.join(source, '.gitmodules'), 'w', encoding='utf-8') as output:
        output.write('[submodule "dep/library"]\n\tpath = dep/library\n\turl = https://github.com/owner/library.git\n'
                     '[submodule "dep/wrapper"]\n\tpath = dep/wrapper\n\turl = https://github.com/owner/wrapper.git\n')
    return source, {'library': library, 'wrapper': wrapper, 'nested': nested}


def write_third_party(source, commits, library_commit=None, extra_row=''):
    """Write THIRD-PARTY.md of the fixture."""
    text = ('# Third-party sources\n\n| Path | Repository | Pin | Commit | Licence |\n|---|---|---|---|---|\n'
            '| `dep/library` | owner/library | v1.2.3 | `%s` | MIT |\n'
            '| dep/wrapper | owner/wrapper | commit | %s | ISC |\n' % (
                library_commit or commits['library'], commits['wrapper'][:12]) + extra_row + '\nText after.\n')
    with open(os.path.join(source, 'THIRD-PARTY.md'), 'w', encoding='utf-8') as output:
        output.write(text)


def self_test():
    """Check the table reader and the comparison on repositories made in a temporary directory, return the exit code."""
    failures = []

    # table reader: columns in another order, links, a short hash, rows that are not dep/
    table = ('Intro\n\n| Licence | Commit | Source | Tag |\n|---|---|---|---|\n| MIT | x | y | z |\n\n'
             '| Pinned version | Commit | Upstream | Path |\n| --- | --- | --- | --- |\n'
             '| v4.3.5 | [622fc6dde99e](https://example.invalid) | zeromq/libzmq | `dep/libzmq` |\n'
             '| commit | 9b2848dfc1b9 | robinlinden/libsodium-cmake | dep/libsodium-cmake |\n'
             '| 1.0.20 | 93a7d0d41fe2e32409b5d00386946f491750b7de | jedisct1/libsodium '
             '| dep/libsodium-cmake/libsodium |\n'
             '| 1 | abc | other | docs/something |\n')
    pins, problems = read_pins(table)
    expected = [Pin('dep/libzmq', 'zeromq/libzmq', 'v4.3.5', 'v4.3.5', '622fc6dde99e'),
                Pin('dep/libsodium-cmake', 'robinlinden/libsodium-cmake', 'commit', None, '9b2848dfc1b9'),
                Pin('dep/libsodium-cmake/libsodium', 'jedisct1/libsodium', '1.0.20', '1.0.20',
                    '93a7d0d41fe2e32409b5d00386946f491750b7de')]
    if pins != expected or problems:
        failures.append('table reader gave %r and %r' % (pins, problems))
    if not read_pins('no table here\n')[1]:
        failures.append('a text without a table is accepted')
    if not read_pins('| Path | Commit |\n|---|---|\n| dep/a | none |\n')[1]:
        failures.append('a row without a hash is accepted')

    with tempfile.TemporaryDirectory() as root:
        source, commits = make_fixture(root)

        # the pinned state passes
        write_third_party(source, commits)
        lines, found = check(source, False)
        if found or len(lines) != 4 or not lines[0].startswith('dep/library: %s (v1.2.3)' % commits['library'][:12]):
            failures.append('pinned state: %r %r' % (lines, found))

        # a wrong commit, an unknown gitlink, a missing row and a missing .gitmodules entry fail
        write_third_party(source, commits, library_commit=commits['wrapper'])
        _, found = check(source, False)
        if len(found) != 1 or 'dep/library is at' not in found[0]:
            failures.append('wrong commit: %r' % found)
        write_third_party(source, commits)
        run_git(source, 'update-index', '--add', '--cacheinfo', '%s,%s,dep/extra' % (GITLINK_MODE, commits['nested']))
        _, found = check(source, False)
        if sorted(found) != ['dep/extra is a gitlink but not in .gitmodules',
                             'dep/extra is a gitlink without a row in THIRD-PARTY.md']:
            failures.append('unknown gitlink: %r' % found)
        run_git(source, 'update-index', '--force-remove', 'dep/extra')
        write_third_party(source, commits, extra_row='| dep/missing | owner/missing | v1 | %s | MIT |\n' % ('a' * 40))
        _, found = check(source, False)
        if found != ['dep/missing has no gitlink to compare with (no gitlink in the index)']:
            failures.append('row without gitlink: %r' % found)

        # a checked out submodule: its HEAD must be the gitlink and it must be unmodified
        write_third_party(source, commits)
        os.rename(os.path.join(root, 'library'), os.path.join(source, 'dep', 'library'))
        _, found = check(source, True)
        if found != ['dep/wrapper is not checked out']:
            failures.append('checked out submodule: %r' % found)
        with open(os.path.join(source, 'dep', 'library', 'file.txt'), 'a', encoding='utf-8') as output:
            output.write('local change\n')
        _, found = check(source, False)
        if len(found) != 1 or 'has modified files' not in found[0]:
            failures.append('modified submodule: %r' % found)
        run_git(os.path.join(source, 'dep', 'library'), 'checkout', '-q', '--', 'file.txt')
        run_git(os.path.join(source, 'dep', 'library'), 'checkout', '-q', 'HEAD~1')
        _, found = check(source, False)
        if not any('HEAD is' in failure for failure in found):
            failures.append('moved HEAD: %r' % found)

        # a gitlink inside a checked out submodule is compared through that submodule
        os.rename(os.path.join(root, 'wrapper'), os.path.join(source, 'dep', 'wrapper'))
        run_git(os.path.join(source, 'dep', 'library'), 'checkout', '-q', commits['library'])
        nested_row = '| dep/wrapper/libsodium | jedisct1/libsodium | 1.0.20 | %s | ISC |\n' % commits['nested']
        write_third_party(source, commits, extra_row=nested_row)
        lines, found = check(source, False)
        if not any(line.startswith('dep/wrapper/libsodium: %s' % commits['nested'][:12]) for line in lines):
            failures.append('nested gitlink: %r %r' % (lines, found))

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def main():
    """Print the pinned commits and compare them with the gitlinks."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source-directory', default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                        help='root of the repository (default the repository of this tool)')
    parser.add_argument('--strict', action='store_true', help='a submodule that is not checked out is a failure')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()
    lines, failures = check(os.path.abspath(arguments.source_directory), arguments.strict)

    # notify the user
    for line in lines:
        print(line)
    for failure in failures:
        print('submodule mismatch: %s' % failure)
    if failures:
        return 1
    print('submodules match THIRD-PARTY.md')
    return 0


if __name__ == '__main__':
    sys.exit(main())
