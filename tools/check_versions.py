"""Compare the version numbers of CMakeLists.txt, THIRD-PARTY.md, README.md and the submodules.

    python3 tools/check_versions.py [--source-directory DIRECTORY] [--strict]
    python3 tools/check_versions.py --self-test

netcom's own version is APP_VERSION_MAJOR, APP_VERSION_MINOR and APP_VERSION_BUILD of CMakeLists.txt. A release changes
the three lines and every statement of the version in README.md and THIRD-PARTY.md together. A statement is
"netcom version X.Y.Z", "netcom vX.Y.Z" or a line "Version: X.Y.Z" (a release named in other words, such as the
GIT_TAG of the FetchContent example, is not checked: it may be ahead of the build).

The version of every third-party source comes from the table of THIRD-PARTY.md (tools/check_submodules.py describes it).
Three other places must agree with the table:
  - README.md and the text of THIRD-PARTY.md: a name followed by a version ("libzmq 4.3.5", "Catch2 v3.7.1",
    "msgpack-c cpp-9.0.0") must name the pinned version, a shorter version such as "libzmq 4.3" is accepted
  - the tag of the checked out submodule at the pinned commit (the tag "1.0.20-FINAL" matches the pin 1.0.20)
  - the version the submodule's own headers state (zmq.h, zmq.hpp, version_master.hpp, catch_version_macros.hpp,
    configure.ac of libsodium)
A submodule that is not checked out cannot be asked for its tag and headers, that is only noted unless --strict is
given. Each version is printed, the exit code is 1 when one of them differs.
"""

import argparse
import os
import re
import sys
import tempfile

# the pin reader and the git helpers of check_submodules.py, which stands beside this file; the import leaves no
# __pycache__ in tools/
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_submodules  # noqa: E402

# the version lines of CMakeLists.txt
CMAKE_VERSION_PATTERN = re.compile(r'^\s*set\(APP_VERSION_(MAJOR|MINOR|BUILD) ([0-9]+)\)', re.MULTILINE)

# the statements of netcom's own version in a document
OWN_VERSION_PATTERNS = (
    re.compile(r'\bnetcom (?:version |v)([0-9]+\.[0-9]+\.[0-9]+)\b', re.IGNORECASE),
    re.compile(r'^\s*\**version\**\s*:\s*\**v?([0-9]+\.[0-9]+\.[0-9]+)\b', re.IGNORECASE | re.MULTILINE),
)

# the names a document uses for a source, by the last path component of its row
ALIASES = {
    'libzmq': ('libzmq',), 'cppzmq': ('cppzmq',), 'msgpack-c': ('msgpack-c', 'msgpack-cxx'),
    'catch2': ('Catch2',), 'libsodium': ('libsodium',),
}

# where the submodule's own headers state the version: path of the row, file, patterns of the parts or the whole
HEADER_VERSIONS = {
    'dep/libzmq': ('include/zmq.h', ('#define ZMQ_VERSION_MAJOR ([0-9]+)', '#define ZMQ_VERSION_MINOR ([0-9]+)',
                                     '#define ZMQ_VERSION_PATCH ([0-9]+)')),
    'dep/cppzmq': ('zmq.hpp', ('#define CPPZMQ_VERSION_MAJOR ([0-9]+)', '#define CPPZMQ_VERSION_MINOR ([0-9]+)',
                               '#define CPPZMQ_VERSION_PATCH ([0-9]+)')),
    'dep/msgpack-c': ('include/msgpack/version_master.hpp',
                      ('#define MSGPACK_VERSION_MAJOR +([0-9]+)', '#define MSGPACK_VERSION_MINOR +([0-9]+)',
                       '#define MSGPACK_VERSION_REVISION +([0-9]+)')),
    'dep/Catch2': ('src/catch2/catch_version_macros.hpp',
                   ('#define CATCH_VERSION_MAJOR ([0-9]+)', '#define CATCH_VERSION_MINOR ([0-9]+)',
                    '#define CATCH_VERSION_PATCH ([0-9]+)')),
    'dep/libsodium-cmake/libsodium': ('configure.ac', (r'AC_INIT\(\[libsodium\],\[([0-9.]+)\]',)),
}


def read_text(source_directory, relative_path):
    """Return the text of a repository file, None when it does not exist."""
    path = os.path.join(source_directory, relative_path)
    if not os.path.exists(path):
        return None
    with open(path, encoding='utf-8') as source:
        return source.read()


def get_cmake_version(text):
    """Return the version text X.Y.Z of CMakeLists.txt, None when one of the three lines is missing."""
    parts = dict(CMAKE_VERSION_PATTERN.findall(text))
    if set(parts) != {'MAJOR', 'MINOR', 'BUILD'}:
        return None
    return '%s.%s.%s' % (parts['MAJOR'], parts['MINOR'], parts['BUILD'])


def get_own_versions(text):
    """Return the statements of netcom's version in a document as (line number, version)."""
    versions = []
    for pattern in OWN_VERSION_PATTERNS:
        for match in pattern.finditer(text):
            versions.append((text.count('\n', 0, match.start(1)) + 1, match.group(1)))
    return sorted(versions)


def normalize_version(text):
    """Return a version or tag without its v or cpp- prefix: v4.3.5 and cpp-9.0.0 give 4.3.5 and 9.0.0."""
    return re.sub(r'^(?:v|cpp-)', '', text.strip())


def get_names(pin):
    """Return the names a document may use for a pinned source."""
    last = pin.path.rstrip('/').split('/')[-1]
    names = list(ALIASES.get(last.lower(), ()))
    for name in (last, pin.repository.split('/')[-1]):
        if name and name not in names and name.lower() != 'libsodium-cmake':
            names.append(name)
    return names


def get_mentions(text, pin):
    """Return (line number, version) of every "name version" mention of a pinned source in prose lines."""
    mentions = []
    for name in get_names(pin):
        pattern = re.compile(r'(?<![\w-])%s(?![\w-])[ \t:=]{1,3}(?:version[ \t:]*)?(?:v|cpp-)?([0-9]+(?:\.[0-9]+)+)'
                             % re.escape(name), re.IGNORECASE)
        for line_number, line in enumerate(text.splitlines(), 1):

            # the table rows are the source of the pins, not mentions
            if line.lstrip().startswith('|'):
                continue
            for match in pattern.finditer(line):
                mentions.append((line_number, match.group(1)))
    return sorted(set(mentions))


def is_version_prefix(mentioned, pinned):
    """Return True when a mentioned version is the pinned one or its leading components (4.3 for 4.3.5)."""
    return pinned == mentioned or pinned.startswith(mentioned + '.')


def read_header_version(text, patterns):
    """Return the version text of a header, None when a pattern does not match."""
    parts = []
    for pattern in patterns:
        match = re.search(pattern, text)
        if match is None:
            return None
        parts.append(match.group(1))
    return '.'.join(parts)


def is_tag_of(tag, pinned_tag):
    """Return True when a git tag names the pinned tag: equal, or the pin followed by a suffix such as -FINAL."""
    return normalize_version(tag) == normalize_version(pinned_tag) or normalize_version(tag).startswith(
        normalize_version(pinned_tag) + '-')


def check_pin(source_directory, pin, gitlinks, strict, lines, failures):
    """Compare the version of one pinned source with its tag and its headers."""
    pinned_version = normalize_version(pin.tag) if pin.tag else None
    lines.append('%s: %s' % (pin.path, pin.pin))
    commit, reason = check_submodules.get_pinned_commit(source_directory, pin.path, gitlinks)
    directory = os.path.join(source_directory, pin.path)
    checked_out = os.path.exists(os.path.join(directory, '.git'))
    if pin.tag is None:
        lines.append('%s: pinned by commit, no tag to compare' % pin.path)
    elif commit is None:
        lines.append('%s: gitlink unknown (%s), tag not compared' % (pin.path, reason))
        if strict:
            failures.append('%s has no gitlink to read the tag from' % pin.path)
    elif not checked_out:
        lines.append('%s: not checked out, tag not compared' % pin.path)
        if strict:
            failures.append('%s is not checked out' % pin.path)
    else:
        code, output = check_submodules.run_git(directory, 'tag', '--points-at', commit)
        tags = output.split()
        if code != 0 or not tags:

            # a shallow clone of a nested submodule fetches no tags at all
            _, all_tags = check_submodules.run_git(directory, 'tag')
            hint = '' if all_tags.strip() else ', the checkout has no tags (git -C %s fetch --tags)' % pin.path
            lines.append('%s: no tag at the pinned commit in this checkout%s' % (pin.path, hint))
            if strict:
                failures.append('%s has no tag at %s%s' % (pin.path, commit[:12], hint))
        elif not any(is_tag_of(tag, pin.tag) for tag in tags):
            failures.append('%s: the tags at %s are %s, THIRD-PARTY.md pins %s' % (
                pin.path, commit[:12], ', '.join(tags), pin.tag))
        else:
            lines.append('%s: tag %s' % (pin.path, ', '.join(tags)))

    # the version the headers of the submodule state
    if pin.path in HEADER_VERSIONS and checked_out and pinned_version is not None:
        header_file, patterns = HEADER_VERSIONS[pin.path]
        text = read_text(directory, header_file)
        header_version = None if text is None else read_header_version(text, patterns)
        if header_version is None:
            failures.append('%s: no version found in %s' % (pin.path, header_file))
        else:
            lines.append('%s/%s: %s' % (pin.path, header_file, header_version))
            if not is_version_prefix(header_version, pinned_version) and not is_version_prefix(
                    pinned_version, header_version):
                failures.append('%s states version %s in %s, THIRD-PARTY.md pins %s' % (
                    pin.path, header_version, header_file, pin.pin))


def check_gitmodules_urls(source_directory, pins, failures):
    """Compare the repository of every row with the url of .gitmodules."""
    text = read_text(source_directory, '.gitmodules')
    if text is None:
        return
    urls = {}
    for match in re.finditer(r'path\s*=\s*(\S+)\s*\n\s*url\s*=\s*(\S+)', text):
        urls[match.group(1)] = match.group(2)
    for pin in pins:
        if pin.path in urls and pin.repository and pin.repository.lower() not in urls[pin.path].lower():
            failures.append('%s: .gitmodules url %s does not name %s' % (pin.path, urls[pin.path], pin.repository))


def check(source_directory, strict):
    """Return (lines to print, failures) of the comparison of every version."""
    lines = []
    failures = []

    # version of CMakeLists.txt
    cmake_text = read_text(source_directory, 'CMakeLists.txt')
    cmake_version = None if cmake_text is None else get_cmake_version(cmake_text)
    if cmake_version is None:
        return lines, ['CMakeLists.txt: APP_VERSION_MAJOR, APP_VERSION_MINOR or APP_VERSION_BUILD is missing']
    lines.append('CMakeLists.txt: %s' % cmake_version)

    # statements of netcom's version in the documents
    documents = {}
    for relative_path in ('README.md', 'THIRD-PARTY.md'):
        text = read_text(source_directory, relative_path)
        if text is None:
            failures.append('%s is missing' % relative_path)
            continue
        documents[relative_path] = text
        statements = get_own_versions(text)
        if not statements:
            lines.append('%s: no statement of the netcom version' % relative_path)
        for line_number, version in statements:
            lines.append('%s:%d: %s' % (relative_path, line_number, version))
            if version != cmake_version:
                failures.append('%s:%d has version %s instead of %s' % (relative_path, line_number, version,
                                                                         cmake_version))

    # the pinned sources
    pins, problems = check_submodules.read_pins(documents.get('THIRD-PARTY.md', ''))
    failures += problems if 'THIRD-PARTY.md' in documents else []
    gitlinks = check_submodules.read_gitlinks(source_directory) or {}
    for pin in pins:
        check_pin(source_directory, pin, gitlinks, strict, lines, failures)
        if pin.tag is None:
            continue
        for relative_path, text in sorted(documents.items()):
            for line_number, version in get_mentions(text, pin):
                lines.append('%s:%d: %s %s' % (relative_path, line_number, get_names(pin)[0], version))
                if not is_version_prefix(version, normalize_version(pin.tag)):
                    failures.append('%s:%d names %s %s, THIRD-PARTY.md pins %s' % (
                        relative_path, line_number, get_names(pin)[0], version, pin.pin))
    check_gitmodules_urls(source_directory, pins, failures)
    return lines, failures




# ---------------------------------------------------------------------------------------------------------------------
# self-test


def write_fixture_documents(source, commits, version='1.2.3', readme_extra=''):
    """Write CMakeLists.txt, README.md and THIRD-PARTY.md of the fixture."""
    with open(os.path.join(source, 'CMakeLists.txt'), 'w', encoding='utf-8') as output:
        output.write('cmake_minimum_required(VERSION 3.16)\nset(APP_VERSION_MAJOR %s)\nset(APP_VERSION_MINOR %s)\n'
                     'set(APP_VERSION_BUILD %s)\n' % tuple(version.split('.')))
    with open(os.path.join(source, 'README.md'), 'w', encoding='utf-8') as output:
        output.write('# netcom\n\nVersion: %s\n\nThe library needs library 1.2 and CMake 3.16.\n%s' % (
            version, readme_extra))
    with open(os.path.join(source, 'THIRD-PARTY.md'), 'w', encoding='utf-8') as output:
        output.write('# Third-party sources\n\nnetcom v%s uses library v1.2.3.\n\n'
                     '| Path | Repository | Pin | Commit | Licence |\n|---|---|---|---|---|\n'
                     '| dep/library | owner/library | v1.2.3 | %s | MIT |\n'
                     '| dep/wrapper | owner/wrapper | commit | %s | ISC |\n' % (
                         version, commits['library'], commits['wrapper']))


def self_test():
    """Check the readers and the comparison on repositories made in a temporary directory, return the exit code."""
    failures = []

    # readers
    if get_cmake_version('set(APP_VERSION_MAJOR 1)\nset(APP_VERSION_MINOR 0)\nset(APP_VERSION_BUILD 7)\n') != '1.0.7':
        failures.append('cmake version')
    if get_cmake_version('set(APP_VERSION_MAJOR 1)\nset(APP_VERSION_MINOR 0)\n') is not None:
        failures.append('cmake version without build')
    if get_own_versions('netcom v0.1.0 and netcom version 0.2.0\nVersion: 0.3.0\nGIT_TAG v1.0.0\n') != [
            (1, '0.1.0'), (1, '0.2.0'), (2, '0.3.0')]:
        failures.append('own versions')
    if [normalize_version(text) for text in ('v4.3.5', 'cpp-9.0.0', '3.54.1')] != ['4.3.5', '9.0.0', '3.54.1']:
        failures.append('normalize_version')
    pin = check_submodules.Pin('dep/msgpack-c', 'msgpack/msgpack-c', 'cpp-9.0.0', 'cpp-9.0.0', 'e' * 12)
    text = ('Uses msgpack-c cpp-9.0.0, msgpack-cxx 9.0.0 and msgpack-c version 8.0.0.\n| msgpack-c 1.0.0 |\n'
            'msgpack-cpp 3\n')
    if get_mentions(text, pin) != [(1, '8.0.0'), (1, '9.0.0')]:
        failures.append('mentions %r' % get_mentions(text, pin))
    if not (is_version_prefix('4.3', '4.3.5') and not is_version_prefix('4.3', '4.30.1') and
            is_version_prefix('4.3.5', '4.3.5')):
        failures.append('is_version_prefix')
    if not (is_tag_of('1.0.20-FINAL', '1.0.20') and is_tag_of('v4.3.5', 'v4.3.5') and not is_tag_of('1.0.2', '1.0.20')):
        failures.append('is_tag_of')
    zmq_header = '#define ZMQ_VERSION_MAJOR 4\n#define ZMQ_VERSION_MINOR 3\n#define ZMQ_VERSION_PATCH 5\n'
    if read_header_version(zmq_header, HEADER_VERSIONS['dep/libzmq'][1]) != '4.3.5':
        failures.append('zmq.h version')
    if read_header_version('AC_INIT([libsodium],[1.0.20],[x])', HEADER_VERSIONS['dep/libsodium-cmake/libsodium'][1]
                           ) != '1.0.20':
        failures.append('configure.ac version')

    with tempfile.TemporaryDirectory() as root:
        source, commits = check_submodules.make_fixture(root, with_nested=False)
        write_fixture_documents(source, commits)

        # the agreeing state passes, and with the submodule checked out as well
        lines, found = check(source, False)
        if found or 'CMakeLists.txt: 1.2.3' not in lines or 'README.md:3: 1.2.3' not in lines:
            failures.append('agreeing state: %r %r' % (lines, found))
        os.rename(os.path.join(root, 'library'), os.path.join(source, 'dep', 'library'))
        lines, found = check(source, False)
        if found or 'dep/library: tag v1.2.3' not in lines:
            failures.append('checked out state: %r %r' % (lines, found))
        _, found = check(source, True)
        if found:
            failures.append('strict state: %r' % found)

        # one disagreement at a time
        write_fixture_documents(source, commits, version='1.2.4')
        with open(os.path.join(source, 'CMakeLists.txt'), 'w', encoding='utf-8') as output:
            output.write('set(APP_VERSION_MAJOR 1)\nset(APP_VERSION_MINOR 2)\nset(APP_VERSION_BUILD 3)\n')
        _, found = check(source, False)
        if sorted(found) != ['README.md:3 has version 1.2.4 instead of 1.2.3',
                             'THIRD-PARTY.md:3 has version 1.2.4 instead of 1.2.3']:
            failures.append('document versions: %r' % found)
        write_fixture_documents(source, commits, readme_extra='Built on library 1.3.0.\n')
        _, found = check(source, False)
        if found != ['README.md:6 names library 1.3.0, THIRD-PARTY.md pins v1.2.3']:
            failures.append('dependency mention: %r' % found)
        write_fixture_documents(source, commits)
        run_git = check_submodules.run_git
        run_git(os.path.join(source, 'dep', 'library'), 'tag', '-d', 'v1.2.3')
        run_git(os.path.join(source, 'dep', 'library'), '-c', 'user.name=self-test', '-c',
                'user.email=self-test@example.invalid', 'tag', 'v9.9.9')
        _, found = check(source, False)
        if len(found) != 1 or 'the tags at' not in found[0]:
            failures.append('wrong tag: %r' % found)
        run_git(os.path.join(source, 'dep', 'library'), 'tag', '-d', 'v9.9.9')
        lines, found = check(source, False)
        if found or 'dep/library: no tag at the pinned commit in this checkout, the checkout has no tags (git -C ' \
                    'dep/library fetch --tags)' not in lines:
            failures.append('no tag: %r %r' % (lines, found))
        run_git(os.path.join(source, 'dep', 'library'), 'tag', 'v0.0.1', 'HEAD~1')
        lines, found = check(source, False)
        if found or 'dep/library: no tag at the pinned commit in this checkout' not in lines:
            failures.append('no tag at the commit: %r %r' % (lines, found))
        _, found = check(source, True)
        if found != ['dep/library has no tag at %s' % commits['library'][:12]]:
            failures.append('no tag, --strict: %r' % found)
        run_git(os.path.join(source, 'dep', 'library'), 'tag', '-d', 'v0.0.1')
        os.remove(os.path.join(source, 'CMakeLists.txt'))
        _, found = check(source, False)
        if len(found) != 1 or 'APP_VERSION_MAJOR' not in found[0]:
            failures.append('missing CMakeLists.txt: %r' % found)


    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def main():
    """Print the versions and compare them."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source-directory', default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                        help='root of the repository (default the repository of this tool)')
    parser.add_argument('--strict', action='store_true', help='a submodule that is not checked out is a failure')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()
    lines, failures = check(os.path.abspath(arguments.source_directory), arguments.strict)
    failure_prefix = 'version mismatch'
    success_text = 'versions match'

    # notify the user
    for line in lines:
        print(line)
    for failure in failures:
        print('%s: %s' % (failure_prefix, failure))
    if failures:
        return 1
    print(success_text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
