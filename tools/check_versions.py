"""Compare the version numbers of CMakeLists.txt, THIRD-PARTY.md, README.md and the submodules.

    python3 tools/check_versions.py [--source-directory DIRECTORY] [--strict]
    python3 tools/check_versions.py --no-boost BUILD_DIRECTORY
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
    sqlite3.h, configure.ac of libsodium)
A submodule that is not checked out cannot be asked for its tag and headers, that is only noted unless --strict is
given. Each version is printed, the exit code is 1 when one of them differs.

--no-boost checks a configured build directory instead: msgpack-c is used without Boost, so no Boost header or library
is in it. The compile database (configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON) must define MSGPACK_NO_BOOST in
every command that has the include directory of msgpack-c, and no command may define MSGPACK_USE_BOOST or name a Boost
include directory. No link line (CMakeFiles/*/link.txt of a Makefile build, build.ninja of a Ninja build, the *.rsp
response files of MinGW) may name a Boost library, and after a build no dependency file (*.d, depend.make,
compiler_depend.make, the deps of ninja) may list a Boost header. The exit code is 1 when one of them does.
"""

import argparse
import json
import os
import re
import shlex
import subprocess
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
    'catch2': ('Catch2',), 'sqlite-amalgamation': ('SQLite', 'sqlite-amalgamation'), 'libsodium': ('libsodium',),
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
    'dep/sqlite-amalgamation': ('sqlite3.h', ('#define SQLITE_VERSION +"([0-9.]+)"',)),
    'dep/libsodium-cmake/libsodium': ('configure.ac', (r'AC_INIT\(\[libsodium\],\[([0-9.]+)\]',)),
    'dep/zlib': ('zlib.h', ('#define ZLIB_VERSION "([0-9.]+)"',)),
    'dep/msgpack-c-c': ('include/msgpack/version_master.h',
                        ('#define MSGPACK_VERSION_MAJOR +([0-9]+)', '#define MSGPACK_VERSION_MINOR +([0-9]+)',
                         '#define MSGPACK_VERSION_REVISION +([0-9]+)')),
    'dep/openpgm': ('openpgm/pgm/version_generator.py',
                    ('pgm_major_version = ([0-9]+);', 'pgm_minor_version = ([0-9]+);', 'pgm_micro_version = ([0-9]+);')),
    'dep/norm': ('include/normVersion.h', ('#define VERSION "([0-9.]+)"',)),
}

# the last path components of the rows whose repository holds another pinned source too, so only their own name names
# them: the C library of msgpack-c shares its repository with the C++ library
OWN_NAMES_ONLY = ('msgpack-c-c',)


# the definition msgpack-cxx carries when MSGPACK_USE_BOOST is OFF, and the one that turns Boost on
NO_BOOST_DEFINITION = 'MSGPACK_NO_BOOST'
USE_BOOST_DEFINITION = 'MSGPACK_USE_BOOST'

# the include directory of msgpack-c, in the source tree and in the build tree
MSGPACK_INCLUDE_DIRECTORY = 'dep/msgpack-c/include'

# the options of a compile command that take an include directory
INCLUDE_OPTIONS = ('-I', '-isystem', '-iquote', '-idirafter')

# a path component of Boost: its header directory, a release directory, a library or a link option
BOOST_COMPONENT_PATTERN = re.compile(r'^(?:boost|boost[_-][0-9].*|(?:lib|-l)?boost_[a-z]\w*.*)$')

# the names of the dependency files a build leaves beside its object files
DEPENDENCY_FILE_NAMES = ('depend.make', 'compiler_depend.make')

# account with the forks of the dependencies, a fork keeps the name of its upstream repository
FORK_OWNER = 'mustafa-gokce'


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

    # the C library of msgpack-c tags c-7.0.2, OpenPGM tags release-5-3-128 with dashes between the numbers
    match = re.match(r'^(?:c-|release-)([0-9]+(?:[.-][0-9]+)+)$', text.strip())
    if match is not None:
        return match.group(1).replace('-', '.')
    return re.sub(r'^(?:v|cpp-)', '', text.strip())


def get_names(pin):
    """Return the names a document may use for a pinned source."""
    last = pin.path.rstrip('/').split('/')[-1]
    names = list(ALIASES.get(last.lower(), ()))
    for name in (last, pin.repository.split('/')[-1]):
        if name and name not in names and name.lower() != 'libsodium-cmake':
            names.append(name)

    # the name of a repository that holds another pinned source as well stands for that other source
    if last.lower() in OWN_NAMES_ONLY:
        names = [name for name in names if name != pin.repository.split('/')[-1]]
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
    """Compare the repository of every row with the url of .gitmodules, which names it or its fork."""
    text = read_text(source_directory, '.gitmodules')
    if text is None:
        return
    urls = {}
    for match in re.finditer(r'path\s*=\s*(\S+)\s*\n\s*url\s*=\s*(\S+)', text):
        urls[match.group(1)] = match.group(2)
    for pin in pins:
        if pin.path not in urls or not pin.repository:
            continue
        fork = '%s/%s' % (FORK_OWNER, pin.repository.split('/')[-1])
        if not any(name.lower() in urls[pin.path].lower() for name in (pin.repository, fork)):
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
# no Boost in a build


def is_boost_path(path):
    """Return True when a path has a component named after Boost: boost, boost_1_83_0, libboost_system.a."""
    return any(BOOST_COMPONENT_PATTERN.match(component) for component in re.split(r'[\\/]', path.lower()))


def split_arguments(text):
    """Return the arguments of a command line or of a response file."""
    return shlex.split(text, posix=os.name != 'nt')


def get_command_arguments(entry):
    """Return the arguments of an entry of compile_commands.json, the response files (@file of MinGW) read in."""
    arguments = list(entry['arguments']) if 'arguments' in entry else split_arguments(entry.get('command', ''))
    expanded = []
    for argument in arguments:
        path = os.path.join(entry.get('directory', ''), argument[1:])
        if argument.startswith('@') and os.path.exists(path):
            with open(path, encoding='utf-8', errors='replace') as source:
                expanded += split_arguments(source.read())
        else:
            expanded.append(argument)
    return expanded


def get_option_values(arguments, options):
    """Return the values of the options of a command line, given as -Ivalue or as -I value."""
    values = []
    for index, argument in enumerate(arguments):
        for option in options:
            if argument == option and index + 1 < len(arguments):
                values.append(arguments[index + 1])
            elif argument.startswith(option) and argument != option:
                values.append(argument[len(option):])
    return values


def check_compile_commands(build_directory, lines, failures):
    """Check the compile database: MSGPACK_NO_BOOST wherever msgpack-c is included, no Boost directory or switch."""
    path = os.path.join(build_directory, 'compile_commands.json')
    if not os.path.exists(path):
        failures.append('%s holds no compile_commands.json, configure with -DCMAKE_EXPORT_COMPILE_COMMANDS=ON'
                        % build_directory)
        return
    with open(path, encoding='utf-8') as source:
        entries = json.load(source)
    with_msgpack = 0
    for entry in entries:
        arguments = get_command_arguments(entry)
        name = os.path.basename(entry.get('file', '?'))
        definitions = [value.split('=')[0] for value in get_option_values(arguments, ('-D',))]
        directories = [value.replace('\\', '/').rstrip('/') for value in get_option_values(arguments, INCLUDE_OPTIONS)]
        for directory in directories:
            if is_boost_path(directory):
                failures.append('%s is compiled with the Boost include directory %s' % (name, directory))
        if USE_BOOST_DEFINITION in definitions:
            failures.append('%s is compiled with %s' % (name, USE_BOOST_DEFINITION))
        if any(directory.endswith(MSGPACK_INCLUDE_DIRECTORY) for directory in directories):
            with_msgpack += 1
            if NO_BOOST_DEFINITION not in definitions:
                failures.append('%s includes msgpack-c without %s' % (name, NO_BOOST_DEFINITION))
    lines.append('compile_commands.json: %d commands, %d with the msgpack-c include directory' % (
        len(entries), with_msgpack))
    if not with_msgpack:
        failures.append('no compile command has the msgpack-c include directory %s' % MSGPACK_INCLUDE_DIRECTORY)


def read_link_lines(build_directory):
    """Return the link lines of a Makefile or Ninja build as (file, line), the response files of MinGW included."""
    link_lines = []
    for directory, _, names in os.walk(build_directory):
        for name in sorted(names):
            if name == 'link.txt' or name.endswith('.rsp'):
                path = os.path.join(directory, name)
                with open(path, encoding='utf-8', errors='replace') as source:
                    link_lines += [(path, line) for line in source.read().splitlines() if line.strip()]

    # a link statement of ninja is a build line of a LINKER rule with its indented variables
    ninja_file = os.path.join(build_directory, 'build.ninja')
    if os.path.exists(ninja_file):
        with open(ninja_file, encoding='utf-8', errors='replace') as source:
            statement = None
            for line in source.read().splitlines() + ['']:
                if statement is not None and line.startswith(' '):
                    statement += ' ' + line.split('=', 1)[-1]
                    continue
                if statement is not None:
                    link_lines.append((ninja_file, statement))
                    statement = None
                if re.match(r'^build\s.*:\s*\w*_LINKER_\w*\s', line):
                    statement = line
    return link_lines


def read_dependency_paths(build_directory):
    """Return the headers the dependency files of a build list, and the number of files read."""
    paths = set()
    count = 0
    for directory, _, names in os.walk(build_directory):
        for name in names:
            if name.endswith('.d') or name in DEPENDENCY_FILE_NAMES:
                count += 1
                with open(os.path.join(directory, name), encoding='utf-8', errors='replace') as source:
                    paths.update(re.findall(r'[^\s:\\]*[\\/][^\s:]*\.(?:h|hpp|hxx|ipp)\b', source.read()))

    # ninja keeps the dependencies in its own log, ninja -t deps prints them
    if os.path.exists(os.path.join(build_directory, '.ninja_deps')):
        try:
            result = subprocess.run(['ninja', '-C', build_directory, '-t', 'deps'], stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, universal_newlines=True)
        except OSError:
            result = None
        if result is not None and result.returncode == 0:
            count += 1
            paths.update(line.strip() for line in result.stdout.splitlines() if line.startswith('    '))
    return paths, count


def check_no_boost(build_directory):
    """Return (lines to print, failures) of the check that no Boost header or library is in a build."""
    lines = []
    failures = []
    if not os.path.isdir(build_directory):
        return lines, ['%s is no build directory' % build_directory]
    check_compile_commands(build_directory, lines, failures)

    # link lines
    link_lines = read_link_lines(build_directory)
    for path, line in link_lines:
        for argument in line.split():
            if is_boost_path(argument):
                failures.append('%s links %s' % (os.path.relpath(path, build_directory), argument))
    lines.append('link lines: %d' % len(link_lines))
    if not link_lines:
        failures.append('%s has no link line (link.txt, a response file or build.ninja)' % build_directory)

    # headers of a build that has run
    paths, count = read_dependency_paths(build_directory)
    boost_headers = sorted(path for path in paths if is_boost_path(path))
    if boost_headers:
        failures.append('the sources include %d Boost headers, the first is %s' % (len(boost_headers),
                                                                                  boost_headers[0]))
    if paths:
        lines.append('dependency files: %d, %d headers' % (count, len(paths)))
    else:
        lines.append('dependency files: no header listed, the build has not run yet, headers not checked')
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


def write_fixture_build(build, compile_flags='-DMSGPACK_NO_BOOST', link_line='g++ a.o -o tool libsodium.a',
                        headers='/src/dep/msgpack-c/include/msgpack.hpp'):
    """Write the compile database, a link line, a response file and a dependency file of a fixture build."""
    target_directory = os.path.join(build, 'CMakeFiles', 'tool.dir')
    os.makedirs(target_directory, exist_ok=True)
    entries = [
        {'directory': build, 'file': '/src/a.cpp',
         'command': 'g++ %s -isystem /src/dep/msgpack-c/include -o a.o -c /src/a.cpp' % compile_flags},
        {'directory': build, 'file': '/src/b.c', 'arguments': ['gcc', '-I/src/dep/libzmq/include', '-c', '/src/b.c']},
        {'directory': build, 'file': '/src/c.cpp',
         'command': 'g++ @CMakeFiles/tool.dir/includes_CXX.rsp -c /src/c.cpp'},
    ]
    with open(os.path.join(build, 'compile_commands.json'), 'w', encoding='utf-8') as output:
        json.dump(entries, output)
    with open(os.path.join(target_directory, 'includes_CXX.rsp'), 'w', encoding='utf-8') as output:
        output.write('-DMSGPACK_NO_BOOST -isystem /src/dep/msgpack-c/include\n')
    with open(os.path.join(target_directory, 'link.txt'), 'w', encoding='utf-8') as output:
        output.write(link_line + '\n')
    with open(os.path.join(target_directory, 'a.cpp.o.d'), 'w', encoding='utf-8') as output:
        output.write('a.o: /src/a.cpp \\\n %s \\\n /usr/include/c++/7/vector /usr/include/stdio.h\n' % headers)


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
    if [normalize_version(text) for text in ('c-7.0.2', 'release-5-3-128', '1.0.20-FINAL')] != [
            '7.0.2', '5.3.128', '1.0.20-FINAL']:
        failures.append('normalize_version of the C library, OpenPGM and libsodium')
    c_pin = check_submodules.Pin('dep/msgpack-c-c', 'msgpack/msgpack-c', 'c-7.0.2', 'c-7.0.2', 'e' * 12)
    if get_names(c_pin) != ['msgpack-c-c'] or get_mentions('msgpack-c cpp-9.0.0 and msgpack-c-c 7.0.1\n', c_pin) != [
            (1, '7.0.1')]:
        failures.append('names of the C library %r' % get_names(c_pin))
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
    if read_header_version('#define SQLITE_VERSION        "3.54.1"\n', HEADER_VERSIONS['dep/sqlite-amalgamation'][1]
                           ) != '3.54.1':
        failures.append('sqlite3.h version')
    if read_header_version('AC_INIT([libsodium],[1.0.20],[x])', HEADER_VERSIONS['dep/libsodium-cmake/libsodium'][1]
                           ) != '1.0.20':
        failures.append('configure.ac version')
    if read_header_version('#define ZLIB_VERSION "1.4"\n', HEADER_VERSIONS['dep/zlib'][1]) != '1.4':
        failures.append('zlib.h version')
    openpgm_text = ('const unsigned pgm_major_version = 5;\nconst unsigned pgm_minor_version = 3;\n'
                    'const unsigned pgm_micro_version = 128;\n')
    if read_header_version(openpgm_text, HEADER_VERSIONS['dep/openpgm'][1]) != '5.3.128':
        failures.append('version_generator.py version')
    if read_header_version('#define VERSION "1.5.9"\n', HEADER_VERSIONS['dep/norm'][1]) != '1.5.9':
        failures.append('normVersion.h version')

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

    # the url names the upstream repository or its fork, not another repository
    with tempfile.TemporaryDirectory() as source:
        for url, expected in (('https://github.com/zeromq/libzmq.git', 0),
                              ('https://github.com/%s/libzmq.git' % FORK_OWNER, 0),
                              ('https://github.com/%s/cppzmq.git' % FORK_OWNER, 1),
                              ('https://github.com/another/libzmq.git', 1)):
            with open(os.path.join(source, '.gitmodules'), 'w') as handle:
                handle.write('[submodule "dep/libzmq"]\n\tpath = dep/libzmq\n\turl = %s\n' % url)
            found = []
            check_gitmodules_urls(source, [check_submodules.Pin('dep/libzmq', 'zeromq/libzmq', 'v4.3.5', 'v4.3.5',
                                                                '622fc6d')], found)
            if len(found) != expected:
                failures.append('url %s: %r' % (url, found))

    # a build without Boost passes, each way Boost can come in fails
    if not (is_boost_path('/usr/include/boost') and is_boost_path('C:/local/boost_1_83_0/include') and
            is_boost_path('libboost_system-mt.a') and is_boost_path('-lboost_filesystem') and
            not is_boost_path('/data/builds/boosted/dep/msgpack-c/include') and not is_boost_path('-lsodium')):
        failures.append('is_boost_path')
    with tempfile.TemporaryDirectory() as build:
        write_fixture_build(build)
        lines, found = check_no_boost(build)
        if found or lines != ['compile_commands.json: 3 commands, 2 with the msgpack-c include directory',
                              'link lines: 2', 'dependency files: 1, 2 headers']:
            failures.append('build without Boost: %r %r' % (lines, found))
        for arguments, expected in (
                ({'compile_flags': ''}, 'a.cpp includes msgpack-c without MSGPACK_NO_BOOST'),
                ({'compile_flags': '-DMSGPACK_NO_BOOST -DMSGPACK_USE_BOOST'},
                 'a.cpp is compiled with MSGPACK_USE_BOOST'),
                ({'compile_flags': '-DMSGPACK_NO_BOOST -I/usr/include/boost'},
                 'a.cpp is compiled with the Boost include directory /usr/include/boost'),
                ({'link_line': 'g++ a.o -o tool -lboost_system'}, 'links -lboost_system'),
                ({'headers': '/usr/include/boost/optional.hpp'},
                 'the sources include 1 Boost headers, the first is /usr/include/boost/optional.hpp')):
            write_fixture_build(build, **arguments)
            _, found = check_no_boost(build)
            if not any(expected in failure for failure in found):
                failures.append('build with Boost (%s): %r' % (expected, found))
        os.remove(os.path.join(build, 'compile_commands.json'))
        _, found = check_no_boost(build)
        if not any('CMAKE_EXPORT_COMPILE_COMMANDS' in failure for failure in found):
            failures.append('build without a compile database: %r' % found)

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
    parser.add_argument('--no-boost', metavar='BUILD_DIRECTORY',
                        help='check a configured build directory for Boost instead of the versions')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()
    if arguments.no_boost is not None:
        lines, failures = check_no_boost(os.path.abspath(arguments.no_boost))
        failure_prefix = 'boost reachable'
        success_text = 'no Boost header or library in this build'
    else:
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
