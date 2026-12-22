"""Check that every stable API item of docs/ZEROMQ-API.md and docs/MESSAGEPACK-API.md has a test that exists.

    python3 tools/check_api_coverage.py [--source-directory DIRECTORY] [--complete] [--no-symbols]
    python3 tools/check_api_coverage.py [--source-directory DIRECTORY] [--complete-draft] [--complete-msgpack]
    python3 tools/check_api_coverage.py --list-stable [--source-directory DIRECTORY]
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
    or of another draft test file tests/test_Draft*.cpp (from L111; the draft test files build in the draft API
    build and in the transport test builds that turn the draft API on)
  - --complete (from v1.0.0, L057): every stable function, type, constant, macro and errno value of
    dep/libzmq/include/zmq.h, and every public class, enum, alias, function, constant, literal and sockopt option of
    dep/cppzmq/zmq.hpp and zmq_addon.hpp has a stable or deprecated row in docs/ZEROMQ-API.md (a row names it as
    written or with the zmq:: prefix, a function with or without its parentheses)
  - --complete-draft (from L111): every name that zmq.h declares only with ZMQ_BUILD_DRAFT_API has a draft row in
    docs/ZEROMQ-API.md
  - --complete-msgpack (from L111): every public adaptor header of dep/msgpack-c/include/msgpack/v1/adaptor (the headers
    outside detail/ that are no *_decl.hpp) is named by its path in the item of a row of docs/MESSAGEPACK-API.md, and
    every macro of the families MSGPACK_DEFINE, MSGPACK_BASE, MSGPACK_NVP and MSGPACK_ADD_ENUM and every configuration
    macro of MSGPACK_CONFIGURATION_MACROS has a row
The stable names are those a build of GCC in C++17 on Linux without ZMQ_BUILD_DRAFT_API compiles: the conditions of
the headers are evaluated as its preprocessor does, so a sockopt option behind a draft constant is no stable name.
--list-stable prints them.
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

# every draft test file, test_DraftApi.cpp among them: the prefix rule of the draft rows
DRAFT_TEST_PATTERN = re.compile(r'^tests/test_Draft\w*\.cpp$')

# the adaptor headers and the macros that --complete-msgpack compares with the rows of docs/MESSAGEPACK-API.md
MSGPACK_INCLUDE_DIRECTORY = 'dep/msgpack-c/include'
MSGPACK_ADAPTOR_DIRECTORY = 'msgpack/v1/adaptor'
MSGPACK_ADAPTOR_PATTERN = re.compile(r'msgpack/v1/adaptor/[\w/]+\.hpp')
MSGPACK_MACRO_PATTERN = re.compile(r'^\s*#\s*define\s+(MSGPACK_(?:DEFINE|BASE|NVP|ADD_ENUM)\w*)', re.MULTILINE)
MSGPACK_INTERNAL_MACRO_PATTERN = re.compile(r'_(?:HPP|IMPL|EACH_PROC)$')
MSGPACK_CONFIGURATION_MACROS = ('MSGPACK_NO_BOOST', 'MSGPACK_DEFAULT_API_VERSION', 'MSGPACK_USE_STD_VARIANT_ADAPTOR',
                                'MSGPACK_ENDIAN_LITTLE_BYTE', 'MSGPACK_ENDIAN_BIG_BYTE')

# the headers whose stable names --complete compares with the rows
LIBZMQ_HEADER = 'dep/libzmq/include/zmq.h'
CPPZMQ_HEADERS = ('dep/cppzmq/zmq.hpp', 'dep/cppzmq/zmq_addon.hpp')

# macros of zmq.h that are no API items: the export attribute, the base of the errno values, the stdint guard
IGNORED_MACROS = ('ZMQ_EXPORT', 'ZMQ_HAUSNUMERO', 'ZMQ_DEFINED_STDINT')

# public names of cppzmq that are no API items: the types behind the sockopt constants and zmq::from_handle, which are
# the names a program writes, and the socket or descriptor reference of the draft active_poller_t
IGNORED_CPP_NAMES = ('sockopt::integral_option', 'sockopt::array_option', 'from_handle_t', 'poller_ref_t')

# namespaces inside namespace zmq whose names are public
PUBLIC_NAMESPACES = ('sockopt', 'literals')

# macros of the build the stable names come from: GCC 7 in C++17 on Linux, ZMQ_BUILD_DRAFT_API not defined
BUILD_MACROS = {'__cplusplus': '201703L', '__GNUC__': '7', '__GNUC_MINOR__': '5', '__GXX_EXPERIMENTAL_CXX0X__': '1',
                '__linux__': '1', '__has_include': '1'}

# function-like operators of the preprocessor and their value in that build (GCC 7 has no __has_feature)
BUILTIN_FUNCTIONS = {'__has_include': '1', '__has_feature': '0'}

# number of macro expansion passes over one condition, enough for the nested version macros of the headers
MAXIMUM_EXPANSIONS = 32

# a C identifier
IDENTIFIER_PATTERN = re.compile(r'\b[A-Za-z_]\w*')

# the typedefs of zmq.h: a struct, a function type and a plain type
TYPE_PATTERNS = (r'\}\s*(zmq_\w+)\s*;', r'\btypedef\s+[\w\s*]+\(\s*(zmq_\w+)\s*\)',
                 r'\btypedef\s+[\w\s*]+?\b(zmq_\w+)\s*;')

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


def get_draft_tags(test_files, tag):
    """Return (tags, code) of the draft test files tests/test_Draft*.cpp that carry the tag, of every draft test file
    for the tag None, the tags of every draft test file without code when none carries the tag, None without any."""
    entries = [entry for path, entry in sorted(test_files.items()) if DRAFT_TEST_PATTERN.match(path)]
    if not entries:
        return None
    carriers = [entry for entry in entries if tag is None or tag in entry[0]]
    if not carriers:
        return set().union(*[tags for tags, _ in entries]), ''
    return set().union(*[tags for tags, _ in carriers]), '\n'.join(code for _, code in carriers)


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
            if tags_of_draft is None:
                tags_of_draft = get_draft_tags(test_files, None)
            if not row.tags:
                failures.append('%s: draft row %s has no test tag' % (where, label))
            elif tags_of_draft is None:
                failures.append('%s: draft row %s needs %s, which does not exist' % (where, label, DRAFT_TEST_FILE))
            for tag in row.tags:
                tags_of_draft = get_draft_tags(test_files, tag)
                if tags_of_draft is not None and tag not in tags_of_draft[0]:
                    failures.append('%s: draft tag %s of %s is not on a test case of %s' % (
                        where, tag, label, DRAFT_TEST_FILE))
                    failures[-1] += ' or of another tests/test_Draft*.cpp'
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


# ---------------------------------------------------------------------------------------------------------------------
# the stable names of the headers


def read_arguments(text, position):
    """Return the arguments of a call whose parenthesis opens at position and the position after it, None for none."""
    match = re.match(r'\s*\(', text[position:])
    if match is None:
        return None, position
    arguments = []
    depth = 0
    start = position + match.end()
    for index in range(start, len(text)):
        character = text[index]
        if character == '(':
            depth += 1
        elif character == ')' and depth > 0:
            depth -= 1
        elif character == ')':
            arguments.append(text[start:index].strip())
            return arguments, index + 1
        elif character == ',' and depth == 0:
            arguments.append(text[start:index].strip())
            start = index + 1
    return None, position


def expand_once(expression, macros):
    """Return an #if expression with every name replaced once: builtin calls, function-like and object-like macros."""
    output = []
    position = 0
    for match in IDENTIFIER_PATTERN.finditer(expression):
        if match.start() < position:
            continue
        name = match.group(0)
        output.append(expression[position:match.start()])
        position = match.end()
        definition = macros.get(name)
        arguments, end = read_arguments(expression, position)
        if name in BUILTIN_FUNCTIONS and arguments is not None:
            output.append(' %s ' % BUILTIN_FUNCTIONS[name])
            position = end
        elif isinstance(definition, tuple) and arguments is not None:
            parameters, body = definition
            for parameter, argument in zip(parameters, arguments):
                body = re.sub(r'\b%s\b' % re.escape(parameter), lambda _, value=argument: value, body)
            output.append('(%s)' % body)
            position = end
        elif isinstance(definition, str):
            output.append(' %s ' % definition)
        else:
            output.append(name)
    output.append(expression[position:])
    return ''.join(output)


def evaluate_condition(condition, macros):
    """Return the truth of an #if condition as the preprocessor sees it, None when it is no integer expression."""
    expression = re.sub(r'\bdefined\s*(?:\(\s*(\w+)\s*\)|(\w+))',
                        lambda match: ' 1 ' if (match.group(1) or match.group(2)) in macros else ' 0 ', condition)
    for _ in range(MAXIMUM_EXPANSIONS):
        expanded = expand_once(expression, macros)
        if expanded == expression:
            break
        expression = expanded

    # a name that is no macro counts as 0, then only numbers and operators are left for Python to evaluate
    expression = IDENTIFIER_PATTERN.sub(' 0 ', expression)
    expression = re.sub(r'\b((?:0[xX])?[0-9a-fA-F]+)[uUlL]+\b', r'\1', expression)
    if not re.match(r'^[0-9a-fA-FxX\s()+\-*/%<>=!&|^~]*$', expression):
        return None
    expression = expression.replace('&&', ' and ').replace('||', ' or ').replace('/', '//')
    expression = re.sub(r'!(?!=)', ' not ', expression)
    try:
        return bool(eval(expression, {'__builtins__': {}}, {}))
    except (SyntaxError, TypeError, ValueError, ZeroDivisionError):
        return None


def get_condition_value(name, argument, macros, errors):
    """Return the truth of an #if, #ifdef, #ifndef or #elif line, false for a condition that cannot be evaluated."""
    if name in ('ifdef', 'ifndef'):
        return (argument.split()[0] in macros) == (name == 'ifdef') if argument else False
    value = evaluate_condition(argument, macros)
    if value is None:
        errors.append('#%s %s' % (name, argument))
        return False
    return value


def record_macro(argument, macros):
    """Record the macro of a #define line: {name: value text} or {name: (parameters, body)} for a function-like one."""
    match = re.match(r'^(\w+)(?:\(([^)]*)\))?\s*(.*)$', argument)
    if match is None:
        return
    name, parameters, body = match.groups()
    if parameters is None:
        macros[name] = body
    else:
        macros[name] = ([parameter.strip() for parameter in parameters.split(',') if parameter.strip()], body)


def filter_branches(text, macros, errors):
    """Return the text of the branches the build compiles, the other lines and every directive blanked.

    macros holds the macros of the build. The #define and #undef lines of the compiled branches update it, so a header
    sees the macros of the headers read before it, as an #include would. Comments must be removed already. A condition
    that cannot be evaluated is appended to errors and counts as false.
    """
    lines = []
    stack = []
    for line in re.sub(r'\\\n', ' ', text).split('\n'):
        compiled = all(frame[0] for frame in stack)
        directive = re.match(r'^\s*#\s*(\w+)\s*(.*?)\s*$', line)
        if directive is None:
            lines.append(line if compiled else '')
            continue
        lines.append('')

        # each frame holds whether its branch is compiled and whether one of its branches was
        name, argument = directive.groups()
        if name in ('if', 'ifdef', 'ifndef'):
            value = compiled and get_condition_value(name, argument, macros, errors)
            stack.append([value, value or not compiled])
        elif name == 'elif' and stack:
            value = not stack[-1][1] and get_condition_value(name, argument, macros, errors)
            stack[-1] = [value, stack[-1][1] or value]
        elif name == 'else' and stack:
            stack[-1] = [not stack[-1][1], True]
        elif name == 'endif' and stack:
            stack.pop()
        elif name == 'define' and compiled:
            record_macro(argument, macros)
        elif name == 'undef' and compiled and argument:
            macros.pop(argument.split()[0], None)
    return '\n'.join(lines)


def get_c_names(header_text, macros, errors):
    """Return the stable names of zmq.h as {name: kind}: functions, types, constants, macros and errno values.

    macros holds the macros of the build and gets those of zmq.h, which cppzmq is read with.
    """
    names = {}
    build_macros = set(macros)
    code = filter_branches(remove_comments(header_text), macros, errors)
    for match in re.finditer(r'ZMQ_EXPORT\s+[^;{}]*?\b(zmq_\w+)\s*\(', code):
        names[match.group(1)] = 'function'
    for pattern in TYPE_PATTERNS:
        for match in re.finditer(pattern, code):
            names[match.group(1)] = 'type'
    for name, definition in macros.items():
        if name in build_macros or name in IGNORED_MACROS:
            continue
        if name.startswith('E') and 'ZMQ_HAUSNUMERO' in str(definition):
            names[name] = 'errno'
        elif name.startswith('ZMQ_'):
            names[name] = 'constant' if isinstance(definition, str) and definition else 'macro'
    return names


def get_cpp_names(header_texts, macros, errors):
    """Return the public names of the cppzmq headers as {name: kind}: classes, enums, aliases, functions, variables,
    sockopt options and the version macros."""
    names = {}
    for header_text in header_texts:
        known_macros = set(macros)
        code = filter_branches(remove_comments(header_text), macros, errors)

        # string and character literals cannot hold braces that matter here
        code = re.sub(r'"(?:[^"\\\n]|\\.)*"', '""', code)
        code = re.sub(r"'(?:[^'\\\n]|\\.)+'", "''", code)
        scope = []
        header = ''
        for character in code:
            if character == '{':
                kind, name = classify_scope(header)
                if kind in ('class', 'enum') and is_public(scope):
                    names[qualify(scope, name)] = kind
                elif kind == 'function' and is_public(scope) and name is not None:
                    names[qualify(scope, name)] = 'function'
                scope.append((kind, name))
                header = ''
            elif character == '}':
                if scope:
                    scope.pop()
                header = ''
            elif character == ';':
                if is_public(scope):
                    record_declaration(header, scope, names)
                header = ''
            else:
                header += character
        for match in re.finditer(r'\bZMQ_DEFINE_\w+\(\s*[^,()]+,\s*(\w+)\s*[,)]', code):
            names['sockopt::' + match.group(1)] = 'sockopt'
        for name in set(macros) - known_macros:
            if name.startswith('CPPZMQ_VERSION'):
                names[name] = 'constant'
    for name in IGNORED_CPP_NAMES:
        names.pop(name, None)
    return names


def is_public(scope):
    """Return True when the scopes are namespace zmq or one of its public namespaces, nothing else."""
    return bool(scope) and scope[0] == ('namespace', 'zmq') and all(
        kind == 'namespace' and name in PUBLIC_NAMESPACES for kind, name in scope[1:])


def qualify(scope, name):
    """Return a name relative to namespace zmq: sockopt::linger for a name in zmq::sockopt, else the name itself."""
    prefix = ''.join(inner_name + '::' for _, inner_name in scope[1:])
    return prefix + name


def strip_template_and_attributes(header):
    """Return a declaration header without its template<...> prefix, attributes and macros such as ZMQ_NODISCARD."""
    header = ' '.join(header.split())
    while header.startswith('template'):
        depth = 0
        for index, character in enumerate(header):
            depth += character == '<'
            depth -= character == '>'
            if depth == 0 and index > 8:
                header = header[index + 1:].strip()
                break
        else:
            break
    return re.sub(r'\b(?:ZMQ_NODISCARD|ZMQ_DEPRECATED\s*\([^)]*\)|ZMQ_CONSTEXPR_FN|ZMQ_CONSTEXPR_VAR|ZMQ_CONSTEXPR_IF|'
                  r'ZMQ_INLINE_VAR|ZMQ_EXPLICIT|inline|constexpr|static|extern)\b', ' ', header).strip()


def classify_scope(header):
    """Return (kind, name) of the thing a { opens: namespace, class, enum, function (named) or other."""
    header = strip_template_and_attributes(header)
    match = re.match(r'^namespace\s+(\w+)\s*$', header)
    if match:
        return 'namespace', match.group(1)
    match = re.match(r'^(?:enum\s+(?:class|struct)|enum|class|struct|union)\s+(\w+)\b', header)
    if match and '(' not in header.split(match.group(1))[0]:
        return ('enum' if header.startswith('enum') else 'class'), match.group(1)
    match = re.search(r'\boperator\s*""\s*(\w+)\s*\(', header)
    if match:
        return 'function', 'operator""' + match.group(1)
    match = re.search(r'(~?\w+)\s*\(', header)
    if match and match.group(1) not in ('if', 'for', 'while', 'switch', 'operator') and not match.group(
            1).startswith('ZMQ_'):
        before = header[:match.start()]
        if 'operator' not in before and 'operator' not in match.group(1):
            return 'function', match.group(1)
    return 'other', None


def record_declaration(header, scope, names):
    """Record the name of a declaration that ends with ; at namespace scope: alias, typedef, forward class, variable,
    function."""
    header = strip_template_and_attributes(header)
    match = re.match(r'^using\s+(\w+)\s*=', header)
    if match:
        names[qualify(scope, match.group(1))] = 'alias'
        return
    match = re.match(r'^typedef\s+.*?(\w+)\s*$', header)
    if match:
        names[qualify(scope, match.group(1))] = 'alias'
        return
    match = re.match(r'^(?:class|struct)\s+(\w+)\s*$', header)
    if match:
        names[qualify(scope, match.group(1))] = 'class'
        return
    match = re.match(r'^[\w:<>,\s*&]*?\b(\w+)\s*=[^=]', header)
    if match:
        names[qualify(scope, match.group(1))] = 'variable'
        return
    kind, name = classify_scope(header)
    if kind == 'function' and name is not None and not header.startswith(('using', 'static_assert')):
        names[qualify(scope, name)] = 'function'


def get_stable_names(source_directory):
    """Return ({name: kind} of zmq.h, {name: kind} of cppzmq, the #if lines that cannot be evaluated).

    The headers are read as a build of GCC in C++17 on Linux without ZMQ_BUILD_DRAFT_API compiles them, a missing header
    gives None.
    """
    c_text = read_text(os.path.join(source_directory, LIBZMQ_HEADER))
    cpp_texts = [read_text(os.path.join(source_directory, header)) for header in CPPZMQ_HEADERS]
    macros = dict(BUILD_MACROS)
    errors = []
    c_names = None if c_text is None else get_c_names(c_text, macros, errors)
    cpp_names = None
    if c_text is not None and all(text is not None for text in cpp_texts):
        cpp_names = get_cpp_names(cpp_texts, macros, errors)
    return c_names, cpp_names, errors


def normalize_row_name(name):
    """Return the name of a row for the comparison with the headers: without the zmq:: prefix."""
    return name[len('zmq::'):] if name.startswith('zmq::') else name


def check_complete(source_directory, rows):
    """Return the failures of --complete: stable header names without a stable or deprecated row."""
    c_names, cpp_names, errors = get_stable_names(source_directory)
    failures = ['a condition of the headers cannot be evaluated: %s' % error for error in errors]
    if c_names is None:
        failures.append('%s is missing, --complete needs the pinned submodule' % LIBZMQ_HEADER)
    if cpp_names is None:
        failures.append('%s is missing, --complete needs the pinned submodules' % ' or '.join(CPPZMQ_HEADERS))
    covered = set()
    for row in rows:
        if row.document == ZEROMQ_DOCUMENT and row.status in ('stable', 'deprecated'):
            covered.update(normalize_row_name(name) for name in row.names)
    for names, header in ((c_names, LIBZMQ_HEADER), (cpp_names, 'cppzmq')):
        for name, kind in sorted((names or {}).items()):
            if name not in covered:
                failures.append('stable %s %s of %s has no row in %s' % (kind, name, header, ZEROMQ_DOCUMENT))
    return failures


def get_draft_names(source_directory):
    """Return ({name: kind} of the names that zmq.h declares only with ZMQ_BUILD_DRAFT_API, the #if lines that cannot
    be evaluated), None for the names when the header is missing."""
    c_text = read_text(os.path.join(source_directory, LIBZMQ_HEADER))
    if c_text is None:
        return None, []
    errors = []
    stable_names = get_c_names(c_text, dict(BUILD_MACROS), errors)
    draft_names = get_c_names(c_text, dict(BUILD_MACROS, ZMQ_BUILD_DRAFT_API='1'), errors)
    return {name: kind for name, kind in draft_names.items() if name not in stable_names}, errors


def check_complete_draft(source_directory, rows):
    """Return the failures of --complete-draft: draft names of zmq.h without a draft row."""
    draft_names, errors = get_draft_names(source_directory)
    failures = ['a condition of the headers cannot be evaluated: %s' % error for error in errors]
    if draft_names is None:
        return failures + ['%s is missing, --complete-draft needs the pinned submodule' % LIBZMQ_HEADER]
    covered = set()
    for row in rows:
        if row.document == ZEROMQ_DOCUMENT and row.status == 'draft':
            covered.update(normalize_row_name(name) for name in row.names)
    for name, kind in sorted(draft_names.items()):
        if name not in covered:
            failures.append('draft %s %s of %s has no draft row in %s' % (kind, name, LIBZMQ_HEADER, ZEROMQ_DOCUMENT))
    return failures


def get_msgpack_items(source_directory):
    """Return (public adaptor headers relative to the include directory, macros of the families), None for both when
    the adaptor directory of the pinned submodule is missing."""
    include_directory = os.path.join(source_directory, MSGPACK_INCLUDE_DIRECTORY)
    adaptor_directory = os.path.join(include_directory, MSGPACK_ADAPTOR_DIRECTORY)
    if not os.path.isdir(adaptor_directory):
        return None, None
    headers = []
    macros = set(MSGPACK_CONFIGURATION_MACROS)
    for directory, subdirectories, names in os.walk(include_directory):
        subdirectories.sort()
        for name in sorted(names):
            path = os.path.join(directory, name)
            relative_path = os.path.relpath(path, include_directory).replace(os.sep, '/')
            if not name.endswith('.hpp'):
                continue
            macros.update(macro for macro in MSGPACK_MACRO_PATTERN.findall(read_text(path) or '')
                          if MSGPACK_INTERNAL_MACRO_PATTERN.search(macro) is None)
            inside = relative_path.startswith(MSGPACK_ADAPTOR_DIRECTORY + '/')
            if inside and '/detail/' not in relative_path and not name.endswith('_decl.hpp'):
                headers.append(relative_path)
    return headers, macros


def check_complete_msgpack(source_directory, rows):
    """Return the failures of --complete-msgpack: adaptor headers and macros of msgpack-c without a row."""
    headers, macros = get_msgpack_items(source_directory)
    if headers is None:
        return ['%s/%s is missing, --complete-msgpack needs the pinned submodule' % (MSGPACK_INCLUDE_DIRECTORY,
                                                                                    MSGPACK_ADAPTOR_DIRECTORY)]
    covered_headers = set()
    covered_names = set()
    for row in rows:
        if row.document == MESSAGEPACK_DOCUMENT:
            covered_headers.update(MSGPACK_ADAPTOR_PATTERN.findall(row.items))
            covered_names.update(row.names)
    failures = ['adaptor header %s has no row in %s' % (header, MESSAGEPACK_DOCUMENT) for header in headers
                if header not in covered_headers]
    failures += ['macro %s has no row in %s' % (macro, MESSAGEPACK_DOCUMENT) for macro in sorted(macros)
                 if macro not in covered_names]
    return failures


def get_all_rows(source_directory):
    """Return the rows of both documents, a missing document gives no rows."""
    rows = []
    for document in (ZEROMQ_DOCUMENT, MESSAGEPACK_DOCUMENT):
        text = read_text(os.path.join(source_directory, document))
        if text is not None:
            rows += read_rows(document, text)[0]
    return rows


def check(source_directory, complete, check_symbols):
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
    if complete:
        failures += check_complete(source_directory, all_rows)
    return lines, failures


# ---------------------------------------------------------------------------------------------------------------------
# self-test

FIXTURE_ZMQ_H = """
#ifndef __ZMQ_H_INCLUDED__
#define __ZMQ_H_INCLUDED__
#define ZMQ_VERSION_MAJOR 4
#define ZMQ_VERSION_MINOR 3
#define ZMQ_VERSION_PATCH 5
#define ZMQ_MAKE_VERSION(major, minor, patch) \\
    ((major) *10000 + (minor) *100 + (patch))
#define ZMQ_VERSION ZMQ_MAKE_VERSION (ZMQ_VERSION_MAJOR, ZMQ_VERSION_MINOR, ZMQ_VERSION_PATCH)
#if defined _WIN32
#define ZMQ_EXPORT __declspec(dllimport)
#elif (defined __GNUC__ && __GNUC__ >= 4) || defined __INTEL_COMPILER
#define ZMQ_EXPORT __attribute__ ((visibility ("default")))
#else
#define ZMQ_EXPORT
#endif
#define ZMQ_HAUSNUMERO 156384712
#ifndef ENOTSUP
#define ENOTSUP (ZMQ_HAUSNUMERO + 1)
#endif
#define EFSM (ZMQ_HAUSNUMERO + 51)
#define ZMQ_PAIR 0
#define ZMQ_PUB 1
/* #define ZMQ_COMMENTED 9 */
typedef struct zmq_msg_t
{
    unsigned char _[64];
} zmq_msg_t;
typedef void (zmq_free_fn) (void *data_, void *hint_);
#if defined _WIN32
typedef unsigned int zmq_socket_fd_t;
#else
typedef int zmq_fd_t;
#endif
ZMQ_EXPORT void *zmq_ctx_new (void);
ZMQ_EXPORT int
zmq_ctx_set (void *context_, int option_, int optval_);
ZMQ_EXPORT void *zmq_threadstart (zmq_thread_fn *func_, void *arg_);
#define ZMQ_HAVE_TIMERS
#ifdef ZMQ_BUILD_DRAFT_API
#define ZMQ_SERVER 12
#define ZMQ_ROUTER_NOTIFY 97
ZMQ_EXPORT int zmq_draft_call (void);
typedef struct zmq_poller_event_t
{
    short events;
} zmq_poller_event_t;
#else
#define ZMQ_NOT_DRAFT 99
#endif
#if defined(ZMQ_BUILD_DRAFT_API) && ZMQ_VERSION >= ZMQ_MAKE_VERSION(4, 3, 3)
#define ZMQ_RADIO 14
#endif
#if ZMQ_VERSION >= ZMQ_MAKE_VERSION(4, 3, 0) || defined(ZMQ_BUILD_DRAFT_API)
#define ZMQ_SINCE_4_3 8
#elif ZMQ_VERSION >= ZMQ_MAKE_VERSION(4, 2, 0)
#define ZMQ_SINCE_4_2 9
#endif
#ifndef ZMQ_BUILD_DRAFT_API
#define ZMQ_ONLY_STABLE 7
#endif
#undef ZMQ_EXPORT
#endif
"""

FIXTURE_ZMQ_HPP = """
#ifndef __ZMQ_HPP_INCLUDED__
#define __ZMQ_HPP_INCLUDED__
#if defined(_MSVC_LANG)
#define CPPZMQ_LANG _MSVC_LANG
#else
#define CPPZMQ_LANG __cplusplus
#endif
#if CPPZMQ_LANG >= 201103L
#define ZMQ_CPP11
#endif
#if defined(ZMQ_CPP11) && !defined(__llvm__) && !defined(__INTEL_COMPILER) \\
    && defined(__GNUC__) && __GNUC__ < 5
#define ZMQ_CPP11_PARTIAL
#endif
#define CPPZMQ_VERSION_MAJOR 4
#define CPPZMQ_VERSION \\
    ZMQ_MAKE_VERSION(CPPZMQ_VERSION_MAJOR, 11, 0)
namespace zmq
{
#ifdef ZMQ_CPP11
namespace detail
{
template<class T> struct is_range : std::false_type { };
}
#endif
class error_t : public std::exception
{
  public:
    const char *what() const noexcept;
};
namespace detail {
inline int poll(zmq_pollitem_t *items_, size_t nitems_, long timeout_)
{
    return 0;
}
}
#ifdef ZMQ_CPP11
ZMQ_NODISCARD inline int poll(zmq_pollitem_t *items, size_t nitems, std::chrono::milliseconds timeout)
{
    return 0;
}
#else
inline int poll(zmq_pollitem_t *items, size_t nitems, long timeout = -1)
{
    {
    return 0;
}
#endif
#ifdef ZMQ_CPP11_PARTIAL
class partial_only_t
{
};
#endif
template<class T> class trivial
{
};
enum class ctxopt
{
    blocky = 1
};
using send_result_t = std::optional<size_t>;
typedef int fd_t;
struct from_handle_t
{
    struct _private
    {
    };
};
ZMQ_CONSTEXPR_VAR from_handle_t from_handle = from_handle_t(from_handle_t::_private());
namespace literals
{
constexpr const_buffer operator""_zbuf(const char *str, size_t len) noexcept
{
    return const_buffer(str, len);
}
}
#if defined(ZMQ_BUILD_DRAFT_API) && defined(ZMQ_CPP11) && defined(ZMQ_HAVE_POLLER)
class draft_only_t
{
};
#endif
#if ZMQ_VERSION >= ZMQ_MAKE_VERSION(4, 3, 0) \\
    || (defined(ZMQ_BUILD_DRAFT_API) && ZMQ_VERSION >= ZMQ_MAKE_VERSION(4, 2, 3))
class since_4_3_t
{
};
#elif ZMQ_VERSION >= ZMQ_MAKE_VERSION(4, 2, 0)
class since_4_2_t
{
};
#endif
namespace sockopt
{
template<int Opt, class T, bool BoolUnit = false> struct integral_option
{
};
ZMQ_DEFINE_INTEGRAL_OPT(ZMQ_LINGER, linger, int);
#ifdef ZMQ_PAIR
ZMQ_DEFINE_INTEGRAL_OPT(ZMQ_PAIR, affinity, uint64_t);
#endif
#ifdef ZMQ_ROUTER_NOTIFY
ZMQ_DEFINE_INTEGRAL_OPT(ZMQ_ROUTER_NOTIFY, router_notify, int);
#endif
}
}
#endif
"""

FIXTURE_ZMQ_ADDON_HPP = 'namespace zmq\n{\nclass multipart_t\n{\n};\n}\n'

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
        LIBZMQ_HEADER: FIXTURE_ZMQ_H,
        CPPZMQ_HEADERS[0]: FIXTURE_ZMQ_HPP,
        CPPZMQ_HEADERS[1]: FIXTURE_ZMQ_ADDON_HPP,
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

    # conditions as the preprocessor of the build evaluates them, macros of the conditions expanded
    macros = dict(BUILD_MACROS, ZMQ_VERSION_MAJOR='4', VERSION='MAKE(VERSION_MAJOR, 3, 5)', EMPTY='',
                  MAKE=(['major', 'minor', 'patch'], '((major) *10000 + (minor) *100 + (patch))'),
                  VERSION_MAJOR='ZMQ_VERSION_MAJOR')
    for condition, expected in (('VERSION >= MAKE(4, 3, 0)', True), ('VERSION < MAKE(4, 3, 0)', False),
                                ('defined(EMPTY) && !defined NOT_DEFINED', True), ('NOT_DEFINED', False),
                                ('__cplusplus >= 201703L && __GNUC__ > 5', True), ('!(1 || 0) || 7 != 7', False),
                                ('__has_include(<optional>) && !__has_feature(cxx_rvalue_references)', True),
                                ('defined(_WIN32) || (defined __GNUC__ && __GNUC__ >= 4)', True),
                                ('0x10 == 16 && 10 / 3 == 3', True), ('1 ? 2 : 3', None), ('EMPTY >', None)):
        if evaluate_condition(condition, macros) != expected:
            failures.append('condition %s is %r' % (condition, evaluate_condition(condition, macros)))

    # the names of the fixture headers: draft blocks, #elif and #else branches, multi-line declarations, comments
    macros = dict(BUILD_MACROS)
    errors = []
    c_names = get_c_names(FIXTURE_ZMQ_H, macros, errors)
    expected_c = {'zmq_ctx_new': 'function', 'zmq_ctx_set': 'function', 'zmq_threadstart': 'function',
                  'zmq_msg_t': 'type', 'zmq_free_fn': 'type', 'zmq_fd_t': 'type', 'ZMQ_VERSION_MAJOR': 'constant',
                  'ZMQ_VERSION_MINOR': 'constant', 'ZMQ_VERSION_PATCH': 'constant', 'ZMQ_VERSION': 'constant',
                  'ZMQ_MAKE_VERSION': 'macro', 'ZMQ_HAVE_TIMERS': 'macro', 'ZMQ_PAIR': 'constant',
                  'ZMQ_PUB': 'constant', 'ZMQ_NOT_DRAFT': 'constant', 'ZMQ_SINCE_4_3': 'constant',
                  'ZMQ_ONLY_STABLE': 'constant', 'ENOTSUP': 'errno', 'EFSM': 'errno'}
    if c_names != expected_c:
        failures.append('C names differ: missing %s, extra %s' % (sorted(set(expected_c) - set(c_names)),
                                                                  sorted(set(c_names) - set(expected_c))))
    cpp_names = get_cpp_names([FIXTURE_ZMQ_HPP, FIXTURE_ZMQ_ADDON_HPP], macros, errors)
    expected_cpp = {'error_t': 'class', 'poll': 'function', 'ctxopt': 'enum', 'send_result_t': 'alias',
                    'fd_t': 'alias', 'trivial': 'class', 'from_handle': 'variable',
                    'literals::operator""_zbuf': 'function', 'since_4_3_t': 'class', 'sockopt::linger': 'sockopt',
                    'sockopt::affinity': 'sockopt', 'CPPZMQ_VERSION_MAJOR': 'constant', 'CPPZMQ_VERSION': 'constant',
                    'multipart_t': 'class'}
    if cpp_names != expected_cpp or errors:
        failures.append('cppzmq names differ: missing %s, extra %s, errors %r' % (
            sorted(set(expected_cpp) - set(cpp_names)), sorted(set(cpp_names) - set(expected_cpp)), errors))

    with tempfile.TemporaryDirectory() as root:
        make_fixture(root)

        # every row of the fixture has its test, the symbols occur, the example exists
        lines, found = check(root, False, True)
        if found or lines != ['docs/ZEROMQ-API.md: 8 rows, 6 stable, 1 draft, 1 deprecated',
                              'docs/MESSAGEPACK-API.md: 2 rows, 2 stable, 0 draft, 0 deprecated']:
            failures.append('clean fixture: %r %r' % (lines, found))

        # --complete lists what the documents miss, a deprecated row covers its name
        _, found = check(root, True, True)
        missing = sorted(failure.split(' of ')[0] for failure in found)
        if missing != ['stable alias fd_t', 'stable alias send_result_t', 'stable class error_t',
                       'stable class multipart_t', 'stable class since_4_3_t', 'stable class trivial',
                       'stable constant CPPZMQ_VERSION', 'stable constant CPPZMQ_VERSION_MAJOR',
                       'stable constant ZMQ_NOT_DRAFT', 'stable constant ZMQ_ONLY_STABLE',
                       'stable constant ZMQ_SINCE_4_3', 'stable constant ZMQ_VERSION',
                       'stable constant ZMQ_VERSION_MAJOR', 'stable constant ZMQ_VERSION_MINOR',
                       'stable constant ZMQ_VERSION_PATCH', 'stable enum ctxopt', 'stable errno EFSM',
                       'stable function poll', 'stable macro ZMQ_HAVE_TIMERS', 'stable macro ZMQ_MAKE_VERSION',
                       'stable sockopt sockopt::affinity', 'stable sockopt sockopt::linger', 'stable type zmq_fd_t',
                       'stable type zmq_free_fn', 'stable type zmq_msg_t', 'stable variable from_handle']:
            failures.append('--complete: %r' % missing)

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
            _, found = check(root, False, True)
            if not any(expected in failure for failure in found):
                failures.append('defect "%s" not found, got %r' % (name, found))
            replace_in_fixture(root, relative_path, new, old)
        _, found = check(root, False, True)
        if found:
            failures.append('fixture not restored: %r' % found)

        # --no-symbols leaves the symbol check out, a missing document and a missing draft test file fail
        replace_in_fixture(root, 'docs/ZEROMQ-API.md', '`ENOTSUP` | stable', '`EALREADYUNUSED` | stable')
        if check(root, False, False)[1]:
            failures.append('--no-symbols still fails')
        os.remove(os.path.join(root, DRAFT_TEST_FILE))
        os.remove(os.path.join(root, MESSAGEPACK_DOCUMENT))
        _, found = check(root, False, False)
        if not any('needs tests/test_DraftApi.cpp' in failure for failure in found) or not any(
                'docs/MESSAGEPACK-API.md is missing' == failure for failure in found):
            failures.append('missing files: %r' % found)

    # a draft row may name the tag of any draft test file, its symbol must occur in the file of the tag
    with tempfile.TemporaryDirectory() as root:
        make_fixture(root)
        replace_in_fixture(root, ZEROMQ_DOCUMENT, '| `ZMQ_SERVER` | draft | `[DraftApi]` | L080 | - |\n',
                           '| `ZMQ_SERVER` | draft | `[DraftApi]` | L080 | - |\n'
                           '| `ZMQ_RADIO` | draft | `[DraftMulticast]` | L111 | - |\n')
        _, found = check(root, False, True)
        if not any('draft tag [DraftMulticast] of ZMQ_RADIO is not on a test case of tests/test_DraftApi.cpp or of '
                   'another tests/test_Draft*.cpp' in failure for failure in found):
            failures.append('draft tag of no draft file: %r' % found)
        path = os.path.join(root, 'tests', 'test_DraftMulticast.cpp')
        with open(path, 'w', encoding='utf-8') as output:
            output.write('TEST_CASE("Radio", "[DraftMulticast]")\n{\n    int type = ZMQ_DISH;\n}\n')
        _, found = check(root, False, True)
        if found != ['docs/ZEROMQ-API.md:13: ZMQ_RADIO does not occur in the tests or examples of [DraftMulticast]']:
            failures.append('symbol of a second draft file: %r' % found)
        replace_in_fixture(root, 'tests/test_DraftMulticast.cpp', 'ZMQ_DISH', 'ZMQ_RADIO')
        os.remove(os.path.join(root, DRAFT_TEST_FILE))
        _, found = check(root, False, True)
        if found != ['docs/ZEROMQ-API.md:12: draft tag [DraftApi] of ZMQ_SERVER is not on a test case of '
                     'tests/test_DraftApi.cpp or of another tests/test_Draft*.cpp']:
            failures.append('second draft file alone: %r' % found)

        # --complete-draft lists the draft names of zmq.h without a draft row
        found = check_complete_draft(root, get_all_rows(root))
        if found != ['draft %s of dep/libzmq/include/zmq.h has no draft row in docs/ZEROMQ-API.md' % name for name in (
                'constant ZMQ_ROUTER_NOTIFY', 'function zmq_draft_call', 'type zmq_poller_event_t')]:
            failures.append('--complete-draft: %r' % found)

        # --complete-msgpack lists the adaptor headers and the macros without a row
        if check_complete_msgpack(root, get_all_rows(root)) != [
                'dep/msgpack-c/include/msgpack/v1/adaptor is missing, --complete-msgpack needs the pinned submodule']:
            failures.append('--complete-msgpack without the submodule')
        fixture_headers = {'msgpack/v1/adaptor/vector.hpp': '', 'msgpack/v1/adaptor/vector_decl.hpp': '',
                           'msgpack/v1/adaptor/detail/cpp11_define.hpp': '#define MSGPACK_DEFINE_MAP_IMPL(...)\n',
                           'msgpack/v1/adaptor/cpp17/byte.hpp': '',
                           'msgpack/adaptor/define_decl.hpp': '#define MSGPACK_DEFINE(...) x\n'
                                                              '#define MSGPACK_DEFINE_DECL_HPP\n#  define MSGPACK_NVP(a, b)\n'}
        for relative_path, header_text in fixture_headers.items():
            path = os.path.join(root, MSGPACK_INCLUDE_DIRECTORY, relative_path)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w', encoding='utf-8') as output:
                output.write(header_text)
        replace_in_fixture(root, MESSAGEPACK_DOCUMENT, '| `msgpack::pack` | stable',
                           '| `std::vector` (`msgpack/v1/adaptor/vector.hpp`) | deprecated | - | L036 | - |\n'
                           '| `MSGPACK_NVP(name, value)`, `MSGPACK_NO_BOOST` | deprecated | - | L036 | - |\n'
                           '| `msgpack::pack` | stable')
        expected = ['adaptor header msgpack/v1/adaptor/cpp17/byte.hpp has no row in docs/MESSAGEPACK-API.md']
        expected += ['macro %s has no row in docs/MESSAGEPACK-API.md' % macro for macro in (
            'MSGPACK_DEFAULT_API_VERSION', 'MSGPACK_DEFINE', 'MSGPACK_ENDIAN_BIG_BYTE', 'MSGPACK_ENDIAN_LITTLE_BYTE',
            'MSGPACK_USE_STD_VARIANT_ADAPTOR')]
        found = check_complete_msgpack(root, get_all_rows(root))
        if found != expected:
            failures.append('--complete-msgpack: %r' % found)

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
    parser.add_argument('--complete', action='store_true',
                        help='also fail for a stable item of zmq.h or cppzmq that has no row (from v1.0.0)')
    parser.add_argument('--complete-draft', action='store_true',
                        help='also fail for a draft name of zmq.h that has no draft row (from L143)')
    parser.add_argument('--complete-msgpack', action='store_true',
                        help='also fail for an adaptor header or a macro of msgpack-c that has no row (from L143)')
    parser.add_argument('--no-symbols', action='store_true',
                        help='do not check that the tests of a tag use the item names')
    parser.add_argument('--list-stable', action='store_true',
                        help='print the stable names of zmq.h and cppzmq, one per line, and stop')
    parser.add_argument('--self-test', action='store_true', help='run the built-in checks')
    arguments = parser.parse_args()
    if arguments.self_test:
        return self_test()
    source_directory = os.path.abspath(arguments.source_directory)
    if arguments.list_stable:
        c_names, cpp_names, errors = get_stable_names(source_directory)
        if c_names is None or cpp_names is None:
            print('the headers of dep/libzmq and dep/cppzmq are missing')
            return 1
        for names, header in ((c_names, 'zmq.h'), (cpp_names, 'cppzmq')):
            for name, kind in sorted(names.items()):
                print('%-8s %-9s %s' % (header, kind, name))
        for error in errors:
            print('a condition of the headers cannot be evaluated: %s' % error)
        return 1 if errors else 0
    lines, failures = check(source_directory, arguments.complete, not arguments.no_symbols)
    if arguments.complete_draft:
        failures += check_complete_draft(source_directory, get_all_rows(source_directory))
    if arguments.complete_msgpack:
        failures += check_complete_msgpack(source_directory, get_all_rows(source_directory))

    # notify the user
    for line in lines:
        print(line)
    for failure in failures:
        print('api coverage: %s' % failure)
    if failures:
        return 1
    print('api coverage complete' if arguments.complete else 'every stable row has its test')
    return 0


if __name__ == '__main__':
    sys.exit(main())
