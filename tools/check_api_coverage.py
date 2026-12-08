"""Check that every stable API item of docs/ZEROMQ-API.md and docs/MESSAGEPACK-API.md has a test that exists.

    python3 tools/check_api_coverage.py [--source-directory DIRECTORY] [--no-symbols]
    python3 tools/check_api_coverage.py --self-test

Both documents have one table row per API item (docs/ZEROMQ-API.md: the stable items of zmq.h 4.3.5 and of cppzmq
4.11.0, docs/MESSAGEPACK-API.md: the format families and the msgpack-c API items netcom uses). The header row names the
five columns, which a document may repeat under every heading:

    | Item | Status | Test tag | Lecture | Example |
    |------|--------|----------|---------|---------|
    | `zmq_ctx_set`, `zmq_ctx_get` | stable | `[ApiContext]` | L011 | 03 |
    | `zmq::context_t` | stable | `[ApiContext]` | L011 | - |
    | `zmq_init`, `zmq_term` | deprecated | - | L010 | - |
    | `ZMQ_SERVER` | draft | `[DraftApi]` | L080 | - |
    | uint 8 (0xcc) | stable | example 20 | L030 | 20 |

Item: the names in backticks (a C function, type or constant, a qualified C++ name, a member such as
`zmq::socket_t::send`, a literal such as `zmq::literals::operator""_zbuf`); a cell without backticks is a description
that names no symbol. Status: stable (tested), deprecated (named by its lecture and not used, a test tag is optional)
or draft (tested by the build with LET_USE_DRAFT_API). Test tag: the Catch2 tags of the test cases that cover the
item, such as `[ApiContext]`, several separated by commas; in docs/MESSAGEPACK-API.md the words "example NN" name a
self-checking example (examples/NN_*.cpp) instead of a tag. Lecture: L and three digits. Example: - or the two digit
number of the example (examples/NN_*.cpp or a directory examples/NN_*/) that shows the item.

The checks, one failure line each, exit code 1 when there is one:
  - a stable row has a test tag (or example reference), every tag is on a TEST_CASE of tests/*.cpp, every example
    exists, the status is stable, deprecated or draft, the lecture has its form, no item has two rows
  - the last component of every item name occurs in the code (comments left out) of the test files that carry the
    tag, or of the example file, so a tag cannot stand for a test that never uses the item (--no-symbols leaves it out)
  - a draft row has a tag that is on a TEST_CASE of tests/test_DraftApi.cpp (the file builds with LET_USE_DRAFT_API)
"""

import argparse
import os
import re
import sys
import tempfile
from collections import namedtuple

# the two documents and the draft test file
ZEROMQ_DOCUMENT = 'docs/ZEROMQ-API.md'
MESSAGEPACK_DOCUMENT = 'docs/MESSAGEPACK-API.md'
DRAFT_TEST_FILE = 'tests/test_DraftApi.cpp'

# the Catch2 macros that define a test case
TEST_CASE_PATTERN = re.compile(r'\b(?:TEST_CASE|TEST_CASE_METHOD|TEMPLATE_TEST_CASE|TEMPLATE_TEST_CASE_METHOD|'
                               r'TEMPLATE_PRODUCT_TEST_CASE|SCENARIO|TEMPLATE_LIST_TEST_CASE)\s*\(')

# a Catch2 tag
TAG_PATTERN = re.compile(r'\[[^\[\]\s][^\[\]]*\]')

# a row of an API table: the item names, status, tags, lecture and example
Row = namedtuple('Row', 'document line items names status tags example_references lecture example')

# the status of a row: tested, tested by the draft build, or named by its lecture and never used (a test is optional)
STATUS_TYPES = ('stable', 'draft', 'deprecated')

# the words of the column headers
COLUMN_WORDS = {'item': 'item', 'status': 'status', 'tag': 'tag', 'lecture': 'lecture', 'example': 'example'}


def read_text(path):
    """Return the text of a file, None when it does not exist."""
    if not os.path.exists(path):
        return None
    with open(path, encoding='utf-8', errors='replace') as source:
        return source.read()


def remove_comments(text):
    """Return the code without // and /* */ comments, line breaks kept; string literals are kept."""
    result = []
    position = 0
    length = len(text)
    while position < length:
        character = text[position]
        pair = text[position:position + 2]
        if pair == '//':
            end = text.find('\n', position)
            position = length if end < 0 else end
        elif pair == '/*':
            end = text.find('*/', position + 2)
            end = length if end < 0 else end + 2
            result.append('\n' * text.count('\n', position, end))
            position = end
        elif character in '"\'':
            end = position + 1
            while end < length and text[end] != character and text[end] != '\n':
                end += 2 if text[end] == '\\' else 1
            result.append(text[position:end + 1])
            position = end + 1
        else:
            result.append(character)
            position += 1
    return ''.join(result)


def get_test_tags(text):
    """Return the set of Catch2 tags of the test cases in the text of a test file."""
    tags = set()
    code = remove_comments(text)
    for match in TEST_CASE_PATTERN.finditer(code):

        # the arguments of the macro up to its closing parenthesis, parentheses inside string literals ignored
        depth = 1
        position = match.end()
        while position < len(code) and depth > 0:
            character = code[position]
            if character == '"':
                position += 1
                while position < len(code) and code[position] != '"':
                    position += 2 if code[position] == '\\' else 1
            elif character == '(':
                depth += 1
            elif character == ')':
                depth -= 1
            position += 1
        for literal in re.findall(r'"((?:[^"\\]|\\.)*)"', code[match.end():position]):
            tags.update(TAG_PATTERN.findall(literal))
    return tags


def clean_cell(text):
    """Return the text of a table cell without emphasis."""
    return text.replace('*', '').strip()


def split_row(line):
    """Return the cells of a markdown table row."""
    return [clean_cell(cell) for cell in line.strip().strip('|').split('|')]


def get_item_names(cell):
    """Return the names of the item cell: the code spans, without a trailing parameter list."""
    names = []
    for span in re.findall(r'`([^`]+)`', cell):
        span = span.strip()
        match = re.match(r'^((?:[A-Za-z_]\w*::)*(?:operator""\s*_\w+|[A-Za-z_]\w*))\s*(?:\(.*\))?$', span)
        if match is not None:
            names.append(re.sub(r'\s+', '', match.group(1)))
    return names


def read_rows(document, text):
    """Return the rows of the API tables of a document and the problems found in them."""
    rows = []
    problems = []
    columns = None
    for line_number, line in enumerate(text.splitlines(), 1):
        if not line.lstrip().startswith('|'):
            columns = None
            continue
        cells = split_row(line)

        # the header row names the columns, the separator row has no letters
        if columns is None:
            found = {}
            for index, cell in enumerate(cells):
                for word, name in COLUMN_WORDS.items():
                    if word in cell.lower() and name not in found:
                        found[name] = index
            if 'item' in found and 'status' in found and 'tag' in found:
                columns = found
            continue
        if not re.search(r'[A-Za-z0-9]', ''.join(cells)):
            continue

        def cell_of(name):
            """Return the text of a column in this row, empty when the row is short or has no such column."""
            index = columns.get(name)
            return cells[index] if index is not None and index < len(cells) else ''

        item_cell = cell_of('item')
        names = get_item_names(item_cell)
        tag_cell = cell_of('tag').replace('`', '')
        tags = TAG_PATTERN.findall(tag_cell)
        references = re.findall(r'\bexample\s+([0-9]{2})\b', tag_cell, re.IGNORECASE)
        example = cell_of('example').replace('`', '')
        rows.append(Row(document, line_number, item_cell.replace('`', ''), names, cell_of('status').lower(), tags,
                        references, cell_of('lecture'), '' if example in ('-', '') else example))
    return rows, problems


def find_example_files(source_directory, number):
    """Return the files of examples/NN_*: the .cpp file, or the .cpp files of the directory."""
    examples = os.path.join(source_directory, 'examples')
    files = []
    if not os.path.isdir(examples):
        return files
    for name in sorted(os.listdir(examples)):
        if not name.startswith(number + '_'):
            continue
        path = os.path.join(examples, name)
        if os.path.isfile(path) and name.endswith('.cpp'):
            files.append(path)
        elif os.path.isdir(path):
            files += [os.path.join(path, inner) for inner in sorted(os.listdir(path)) if inner.endswith('.cpp')]
    return files


def get_symbol(name):
    """Return the identifier a test must use for an item name: its last component, the suffix of a literal."""
    last = name.split('::')[-1]
    return last[len('operator""'):] if last.startswith('operator""') else last


def uses_symbol(code, symbol):
    """Return True when the code uses the identifier as a whole word."""
    return re.search(r'(?<![\w])%s(?![\w])' % re.escape(symbol), code) is not None


def check_rows(source_directory, rows, allow_example_references, check_symbols):
    """Return the failures of the rows of one document against the tests and the examples."""
    failures = []
    test_files = {}
    tests_directory = os.path.join(source_directory, 'tests')
    if os.path.isdir(tests_directory):
        for directory, _, names in os.walk(tests_directory):
            for name in sorted(names):
                if name.endswith('.cpp'):
                    path = os.path.join(directory, name)
                    text = read_text(path) or ''
                    test_files[os.path.relpath(path, source_directory).replace(os.sep, '/')] = (
                        get_test_tags(text), remove_comments(text))
    seen = {}
    for row in rows:
        where = '%s:%d' % (row.document, row.line)
        label = row.items or '(no item)'
        if not row.names and not row.items.strip():
            failures.append('%s: the row has no item' % where)
        if row.status not in STATUS_TYPES:
            failures.append('%s: %s has status "%s", not %s' % (where, label, row.status, ' or '.join(STATUS_TYPES)))
            continue
        if not re.match(r'^L[0-9]{3}$', row.lecture):
            failures.append('%s: %s has lecture "%s", not L and three digits' % (where, label, row.lecture))
        for name in row.names:
            key = (row.document, normalize_row_name(name))
            if key in seen:
                failures.append('%s: %s is already in line %d' % (where, name, seen[key]))
            seen[key] = row.line

        # the files that must use the item: the test files of its tags, the example files of its references
        holders = []
        if row.status == 'draft':
            tags_of_draft = test_files.get(DRAFT_TEST_FILE)
            if not row.tags:
                failures.append('%s: draft row %s has no test tag' % (where, label))
            elif tags_of_draft is None:
                failures.append('%s: draft row %s needs %s, which does not exist' % (where, label, DRAFT_TEST_FILE))
            for tag in row.tags:
                if tags_of_draft is not None and tag not in tags_of_draft[0]:
                    failures.append('%s: draft tag %s of %s is not on a test case of %s' % (
                        where, tag, label, DRAFT_TEST_FILE))
                elif tags_of_draft is not None:
                    holders.append(tags_of_draft[1])
        else:
            if row.status == 'stable' and not row.tags and not row.example_references:
                failures.append('%s: stable row %s has no test tag' % (where, label))
            if row.example_references and not allow_example_references:
                failures.append('%s: %s names an example instead of a test tag, only %s may' % (
                    where, label, MESSAGEPACK_DOCUMENT))
            for tag in row.tags:
                files = [code for tags, code in test_files.values() if tag in tags]
                if not files:
                    failures.append('%s: test tag %s of %s is on no test case in tests/' % (where, tag, label))
                holders += files
            for number in row.example_references:
                files = find_example_files(source_directory, number)
                if not files:
                    failures.append('%s: example %s of %s does not exist in examples/' % (where, number, label))
                holders += [remove_comments(read_text(path) or '') for path in files]
        if row.example:
            if not re.match(r'^[0-9]{2}$', row.example):
                failures.append('%s: %s has example "%s", not two digits' % (where, label, row.example))
            elif not find_example_files(source_directory, row.example):
                failures.append('%s: example %s of %s does not exist in examples/' % (where, row.example, label))

        # a tag stands for a test that really uses the item
        if check_symbols and holders:
            for name in row.names:
                if not any(uses_symbol(code, get_symbol(name)) for code in holders):
                    failures.append('%s: %s does not occur in the tests or examples of %s' % (
                        where, get_symbol(name), ', '.join(row.tags + ['example ' + number for number in
                                                                       row.example_references])))
    return failures


def normalize_row_name(name):
    """Return the name of a row for the comparison with the headers: without the zmq:: prefix."""
    return name[len('zmq::'):] if name.startswith('zmq::') else name


def check(source_directory, check_symbols):
    """Return (lines to print, failures) of the coverage check."""
    lines = []
    failures = []
    all_rows = []
    for document, allow_examples in ((ZEROMQ_DOCUMENT, False), (MESSAGEPACK_DOCUMENT, True)):
        text = read_text(os.path.join(source_directory, document))
        if text is None:
            failures.append('%s is missing' % document)
            continue
        rows, problems = read_rows(document, text)
        failures += problems
        if not rows:
            failures.append('%s has no API table (header Item, Status, Test tag, Lecture, Example)' % document)
        all_rows += rows
        counts = tuple(len([row for row in rows if row.status == status]) for status in STATUS_TYPES)
        lines.append('%s: %d rows, %d stable, %d draft, %d deprecated' % ((document, len(rows)) + counts))
        failures += check_rows(source_directory, rows, allow_examples, check_symbols)
    return lines, failures


# ---------------------------------------------------------------------------------------------------------------------
# self-test

FIXTURE_TEST = """
#include <catch2/catch_test_macros.hpp>
// zmq_ctx_old is only mentioned in this comment
TEST_CASE("Context options (set)", "[ApiContext][fast]")
{
    zmq_ctx_new();
    zmq_ctx_set(nullptr, 0, 0);
    zmq::context_t context;
    msgpack::pack(buffer, 1);
    CHECK(ENOTSUP != 0);
}
TEST_CASE("Sockets", "[ApiSocket]")
{
    using namespace zmq::literals;
    int type = ZMQ_PAIR + ZMQ_PUB;
    zmq::const_buffer buffer = "x"_zbuf;
    (void) type;
}
"""

FIXTURE_DRAFT_TEST = """
TEST_CASE("Draft", "[DraftApi]")
{
    int type = ZMQ_SERVER;
}
"""

FIXTURE_ZEROMQ_DOCUMENT = """# ZeroMQ API

Text before the table.

| Item | Status | Test tag | Lecture | Example |
|------|--------|----------|---------|---------|
| `zmq_ctx_new`, `zmq_ctx_set` | stable | `[ApiContext]` | L011 | 03 |
| `ZMQ_PAIR`, `ZMQ_PUB` | stable | `[ApiSocket]` | L012 | - |
| `ENOTSUP` | stable | `[ApiContext]` | L011 | - |
| tcp, ipc, inproc | stable | `[ApiSocket]` | L012 | - |
| `zmq_threadstart` | deprecated | - | L010 | - |
| `ZMQ_SERVER` | draft | `[DraftApi]` | L080 | - |

## Second table

| Item | Status | Test tag | Lecture | Example |
|---|---|---|---|---|
| `zmq::context_t` | stable | `[ApiContext]` | L011 | - |
| `zmq::literals::operator""_zbuf` | stable | `[ApiSocket]` | L012 | - |
"""

FIXTURE_MESSAGEPACK_DOCUMENT = """# MessagePack API

| Item | Status | Test tag | Lecture | Example |
|---|---|---|---|---|
| uint 8 (`0xcc`) | stable | example 20 | L030 | 20 |
| `msgpack::pack` | stable | `[ApiSocket]` | L033 | - |
"""

FIXTURE_EXAMPLE = '// shows the format\nint main() { return 0; }\n'


def make_fixture(root):
    """Write the fixture repository: both documents, tests, examples and the two headers."""
    files = {
        ZEROMQ_DOCUMENT: FIXTURE_ZEROMQ_DOCUMENT,
        MESSAGEPACK_DOCUMENT: FIXTURE_MESSAGEPACK_DOCUMENT,
        'tests/test_ApiContext.cpp': FIXTURE_TEST,
        DRAFT_TEST_FILE: FIXTURE_DRAFT_TEST,
        'examples/03_hello.cpp': FIXTURE_EXAMPLE,
        'examples/20_msgpack_scalars.cpp': '// cc\nint main() { return 0; }\n',
    }
    for relative_path, text in files.items():
        path = os.path.join(root, relative_path)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8') as output:
            output.write(text)


def replace_in_fixture(root, relative_path, old, new):
    """Change one text of a fixture file."""
    path = os.path.join(root, relative_path)
    with open(path, encoding='utf-8') as source:
        text = source.read()
    with open(path, 'w', encoding='utf-8') as output:
        output.write(text.replace(old, new))


def self_test():
    """Check the readers and the checks on a fixture repository in a temporary directory, return the exit code."""
    failures = []

    # test tags: macros with several string literals, comments and parentheses inside strings
    tags = get_test_tags('// TEST_CASE("x", "[Comment]")\nTEST_CASE("a (b)", "[One][Two]") {}\n'
                         'TEMPLATE_TEST_CASE("t", "[Three]", int) {}\nSCENARIO("s", "[Four]") {}\n')
    if tags != {'[One]', '[Two]', '[Three]', '[Four]'}:
        failures.append('test tags %r' % sorted(tags))
    if remove_comments('a // b\nc /* d\ne */ f "// not" \'/*\'') != 'a \nc \n f "// not" \'/*\'':
        failures.append('remove_comments %r' % remove_comments('a // b\nc /* d\ne */ f "// not"'))
    if get_item_names('`zmq_send`, `zmq::socket_t::send(const_buffer)` and `a b` and `T<int>` and '
                      '`zmq::literals::operator""_zbuf`') != ['zmq_send', 'zmq::socket_t::send',
                                                              'zmq::literals::operator""_zbuf']:
        failures.append('item names')
    if get_symbol('zmq::literals::operator""_zbuf') != '_zbuf' or get_symbol('zmq::socket_t::send') != 'send':
        failures.append('symbols of item names')

    with tempfile.TemporaryDirectory() as root:
        make_fixture(root)

        # every row of the fixture has its test, the symbols occur, the example exists
        lines, found = check(root, True)
        if found or lines != ['docs/ZEROMQ-API.md: 8 rows, 6 stable, 1 draft, 1 deprecated',
                              'docs/MESSAGEPACK-API.md: 2 rows, 2 stable, 0 draft, 0 deprecated']:
            failures.append('clean fixture: %r %r' % (lines, found))

        # one defect at a time
        defects = (
            ('docs/ZEROMQ-API.md', '`[ApiSocket]` | L012 | - |\n| `ENOTSUP`',
             '`[ApiMissing]` | L012 | - |\n| `ENOTSUP`', 'ZMQ_PAIR',
             'test tag [ApiMissing] of ZMQ_PAIR, ZMQ_PUB is on no test case'),
            ('docs/ZEROMQ-API.md', '`zmq_ctx_new`, `zmq_ctx_set` | stable | `[ApiContext]` | L011 | 03',
             '`zmq_ctx_new`, `zmq_ctx_set` | stable | `[ApiContext]` | L011 | 04', 'example 04',
             'example 04 of zmq_ctx_new, zmq_ctx_set does not exist'),
            ('docs/ZEROMQ-API.md', '| `ENOTSUP` | stable | `[ApiContext]` | L011 |',
             '| `ENOTSUP` | stable | - | L011 |', 'no test tag', 'stable row ENOTSUP has no test tag'),
            ('docs/ZEROMQ-API.md', '| `ENOTSUP` | stable |', '| `ENOTSUP` | maybe |', 'status',
             'ENOTSUP has status "maybe"'),
            ('docs/ZEROMQ-API.md', '`zmq_threadstart` | deprecated | -', '`zmq_threadstart` | deprecated | `[ApiGone]`',
             'deprecated tag', 'test tag [ApiGone] of zmq_threadstart is on no test case'),
            ('tests/test_ApiContext.cpp', '"x"_zbuf', '"x"', 'literal', '_zbuf does not occur'),
            ('docs/ZEROMQ-API.md', 'L011 | -', 'L11 | -', 'lecture', 'has lecture "L11"'),
            ('docs/ZEROMQ-API.md', '| `ENOTSUP` | stable', '| `ZMQ_PUB` | stable', 'duplicate',
             'ZMQ_PUB is already in line'),
            ('docs/ZEROMQ-API.md', '| `ENOTSUP` | stable', '| `zmq::ZMQ_PUB` | stable', 'duplicate with prefix',
             'zmq::ZMQ_PUB is already in line'),
            ('docs/ZEROMQ-API.md', '`ZMQ_SERVER` | draft | `[DraftApi]`', '`ZMQ_SERVER` | draft | `[ApiContext]`',
             'draft tag', 'draft tag [ApiContext] of ZMQ_SERVER is not on a test case of tests/test_DraftApi.cpp'),
            ('docs/ZEROMQ-API.md', '`ENOTSUP` | stable | `[ApiContext]`', '`EALREADYUNUSED` | stable | `[ApiContext]`',
             'symbol', 'EALREADYUNUSED does not occur in the tests or examples of [ApiContext]'),
            ('docs/ZEROMQ-API.md', '`ENOTSUP` | stable | `[ApiContext]`', '`zmq_ctx_old` | stable | `[ApiContext]`',
             'comment', 'zmq_ctx_old does not occur'),
            ('docs/MESSAGEPACK-API.md', 'example 20 | L030 | 20', 'example 21 | L030 | 20', 'example reference',
             'example 21 of uint 8 (0xcc) does not exist'),
            ('docs/ZEROMQ-API.md', '`ZMQ_PAIR`, `ZMQ_PUB` | stable | `[ApiSocket]`',
             '`ZMQ_PAIR`, `ZMQ_PUB` | stable | example 03', 'example in zeromq document',
             'only docs/MESSAGEPACK-API.md may'),
        )
        for relative_path, old, new, name, expected in defects:
            replace_in_fixture(root, relative_path, old, new)
            _, found = check(root, True)
            if not any(expected in failure for failure in found):
                failures.append('defect "%s" not found, got %r' % (name, found))
            replace_in_fixture(root, relative_path, new, old)
        _, found = check(root, True)
        if found:
            failures.append('fixture not restored: %r' % found)

        # --no-symbols leaves the symbol check out, a missing document and a missing draft test file fail
        replace_in_fixture(root, 'docs/ZEROMQ-API.md', '`ENOTSUP` | stable', '`EALREADYUNUSED` | stable')
        if check(root, False)[1]:
            failures.append('--no-symbols still fails')
        os.remove(os.path.join(root, DRAFT_TEST_FILE))
        os.remove(os.path.join(root, MESSAGEPACK_DOCUMENT))
        _, found = check(root, False)
        if not any('needs tests/test_DraftApi.cpp' in failure for failure in found) or not any(
                'docs/MESSAGEPACK-API.md is missing' == failure for failure in found):
            failures.append('missing files: %r' % found)

    # notify the user
    for failure in failures:
        print('self-test failed: %s' % failure)
    if failures:
        return 1
    print('self-test passed')
    return 0


def main():
    """Check the coverage tables and print the result."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source-directory', default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                        help='root of the repository (default the repository of this tool)')
    parser.add_argument('--no-symbols', action='store_true',
                        help='do not check that the tests of a tag use the item names')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()
    source_directory = os.path.abspath(arguments.source_directory)
    lines, failures = check(source_directory, not arguments.no_symbols)

    # notify the user
    for line in lines:
        print(line)
    for failure in failures:
        print('api coverage: %s' % failure)
    if failures:
        return 1
    print('every stable row has its test')
    return 0


if __name__ == '__main__':
    sys.exit(main())
