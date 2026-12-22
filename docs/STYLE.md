# Coding Style

This document describes the coding and commenting style of netcom. Every C++ file in `core/`, `message/`, `transport/`,
`security/`, `patterns/`, `apps/`, `tests/`, `examples/` and `fuzz/` follows it, and so does every change. The code is
plain C++17 with the standard library, ZeroMQ 4.3.5 with cppzmq, MessagePack, libsodium and SQLite, and nothing else.
There is no Qt. The house style is the one of sercom, the serial library of the first course, with the changes that a
network library needs. Section 14 lists the rules that netcom adds; the rules of sercom that concern only its serial
port, its firmware or Qt do not apply.

Three tools check what a program can count:

1. `tools/analysis/check_format.sh` compares every C++ file with the output of clang-format 18 and
   `tools/analysis/clang-format.yaml`. `--fix` rewrites the files.
2. `python3 tools/analysis/check_style.py` checks the comments, the countable idioms, the include graph and the
   repository checks. Every finding names the rule number used below, for example `R-084`. Section 13 lists its rules.
3. `tools/run_static_analysis.sh` runs both of them, cppcheck and clang-tidy.

The other rules are checked by reading. When a case is not covered here, copy what `core/` does.

## 1. Layout

- A `.h` or `.cpp` file is exactly the output of `clang-format --style=file:tools/analysis/clang-format.yaml -i <file>`
  with clang-format 18: four spaces, 100 columns, braces on their own line only for classes,
  structs and functions, one argument per line once a call or a declaration wraps (R-001).
- `*` and `&` bind to the name: `const uint8_t *data`, `Socket::Socket &socket` (R-002).
- One blank line between top-level items, never two; no blank line right after `{` or right before `}` inside a body;
  one blank line inside the namespace braces (R-003).
- Files are committed with LF line ends (R-004).

Format first, then build: the formatter lays out broken code too.

## 2. Files and includes

- Each library keeps `include/` and `src/` side by side: `transport/include/Socket.h` pairs with
  `transport/src/Socket.cpp`. Every header has its source file, except `CurveKeyPair.h`, which holds one struct, and the
  test doubles `MockClock.h` and `MockPlayer.h`; directories are lowercase, files are named after their class in
  PascalCase (R-005, R-006).
- The guard is `NETCOM_<STEM>_H`, the stem in upper snake case, closed with its name. Nothing comes before it, no file
  comment and no `#pragma once` (R-007, R-008).
- A source file opens with its own header alone, followed by a blank line (R-009).
- Includes form groups in this order, one blank line between them: the standard library, the platform (only in the
  platform sources of `apps/common`), third-party code, the other libraries of netcom, the own library. Each group is
  sorted (R-010, R-011).
- netcom headers are included by a path relative to the including file, across libraries too (R-012). Third-party
  headers come through the wrapper targets as system includes.
- Conditional compilation tests definedness with `#if defined(X)` and values with a plain `#if`; `#ifndef` appears only
  in the guard (R-019). A header looks the same in every build (R-022).

```cpp
#include "../include/ControlServer.h"

#include <algorithm>
#include <vector>

#include <zmq.hpp>

#include "../../core/include/Utils.h"
```

## 3. Namespaces and program files

- A library file lives in `namespace netcom::<FileStem> {` and closes with `} // namespace netcom::<FileStem>`; the
  contents are not indented and the main class is named like the file, so code that uses them writes `Socket::Socket`,
  `Definitions::SocketStatusType` (R-014). Forward declarations are used only where the other header would include this
  one (R-015).
- `using namespace std::chrono_literals;` is the only using-directive in a header, and only the settings headers have
  it; a function may open with `using namespace netcom;`. There are no `using X::Y;` declarations (R-016).
- The `.cpp` defines the members in the order the header declares them (R-017). File-local helpers sit in one unnamed
  `namespace {` right after the file namespace opens, each under its block comment (R-018).
- A source outside `tests/` defines no class or struct, except the small `Mock<Thing>` doubles that an example or a fuzz
  target keeps in its one file; program classes are header and source pairs in `apps/` (R-250).
- A program file declares its functions first, each under a one-sentence block comment, `main` included, and takes
  `char *argv[]` (R-251).

```cpp
/*
 * Main entry point of the executable.
 */
int main(int argc, char *argv[]);
```

## 4. Declarations

- A header declares; every body lives in the `.cpp`, and `= default` and `= delete` are the only bodies a header holds.
  The test doubles in `tests/MockClock.h` and `tests/MockPlayer.h` are the exception, their bodies stay in the header
  (R-020). Library code has no templates, no typedefs and no constexpr functions (R-021).
- Every function, enum and struct, and the first constructor of a class, has a block comment directly above it.
  Overloads and further constructors share the first one (R-023).
- `[[nodiscard]]` comes first on every getter and helper that returns a value; never on a `void` function and not on an
  enum converter (R-024).
- A by-value parameter has no `const` in the declaration and has it in the definition (R-025). Class types are passed as
  `const T &`; scalars, enums, `std::string_view` and chrono durations by value. There is no `std::move` sink and no
  `const_cast` (R-026). A pointer never carries a top-level `const` (R-027).
- A second result goes through a non-const reference parameter; a function that can fail returns a `bool` or a status
  enum. Pointer parameters are for objects and byte buffers only, never for an optional output (R-028).
- Every parameter has a name; a setter's parameter is named after its property (R-029). A default argument lives in the
  declaration as an explicit empty value; an empty argument at a call site is `std::vector<uint8_t>()` or
  `std::string()`, never `{}` (R-030).
- A header holds, in this order: constants, each enum with its converters, free functions, structs, then classes with a
  base before the classes derived from it (R-031). A setter follows its getter (R-032).
- `virtual` stands in the base class only. A redefinition says `final` in a leaf class and `override` only where other
  classes still derive (R-033).

## 5. Classes and members

- No comment stands above `class X`. The block comment of the first constructor describes the class; the first
  `public:` section holds the constructors and the destructor (R-034, R-035).
- The copy and move members follow as two commented pairs, `delete` in every class that is not a value class and
  `default` in the value classes (R-036).
- Every constructor with parameters is `explicit`; a constructor without parameters is never `explicit` (R-037).
- The destructor follows the constructors without a comment. A non-copyable class defines it in the `.cpp`. A leaf class
  that owns a socket, a thread or a worker ends it in its destructor with `stop()`, `close()` or `cleanUp()` under a
  one-line comment, such as `// invoke clean up procedure`; a leaf worker says why its thread must end first, such as
  `// NOTE: the thread uses the members of this class, so it must end before they are destroyed` (R-038).
- Every class that nothing derives from is `final` (R-039).
- Access sections repeat per group of members; the data members form the last section of their own (R-040). Every data
  member has an aligned trailing lowercase comment without a full stop; a reference says `// reference to <owner>` or
  `// reference for <service>` (R-041).
- A member fixed at construction is `const` and set in the initializer list; there are no default member initializers
  (R-042). The initializer list names one member per line, every scalar and enum is set, and the body is `{}` (R-043).
- An object created once is a plain member. A `std::unique_ptr` holds only an object that is created again at run time,
  created with `this->x.reset(new X(...));` under a comment and released with `this->x.reset(nullptr);` (R-044, R-242).
- Only a lock is `mutable` (R-045). A struct is a commented aggregate with commented fields, every scalar initialized
  (R-046, R-047). Every member and own method is reached through `this->` (R-048).
- A new member, flag or wire field comes only when the existing state cannot express the case (R-049).

```cpp
private:
    const Clock::Clock &clock;                      // reference for clock
    ControlHandler::ControlHandler &controlHandler; // reference for control handler
    Socket::Socket socket;                          // REP socket of the control endpoint
    uint64_t requestCount;                          // answered control requests
```

## 6. Comments

- A block comment opens with `/*`, holds one complete sentence per line as ` * Sentence.` and closes with ` */`; no
  empty ` *` lines, lists or tags (R-050). A `//` comment is one line; two `//` lines never follow each other (R-051).
- The comment of a function, other than a constructor or an enum converter, starts with the verb of its kind: `Get ...`,
  `Set ...`, `Listen for ...`, `Send ...`, `Maintain ...`, `Convert ... to ...`, `Find ...`. An enum converter says
  `<Enum in words> to string.` and `String to <enum in words>.`, or `<Enum in words> to integer.` and
  `Integer to <enum in words>.` (R-052, R-121).
- Destructors, special members, overloads, includes, namespace lines and access specifiers carry no comment of their own
  (R-053, R-054).
- Every block of a function body opens with one lowercase `//` line that says what the block does: every block after a
  blank line, the first block of every body and every one-statement accessor (`// expose <thing>`). Only the bodies of
  converters stay bare (R-055, R-056, R-122).
- The comment of a short conditional stands above the `if`, not inside its block (R-057). A body comment is lowercase,
  short, without closing punctuation, and says what, not why (R-058).
- Comments are imperative; a guard states its requirement or names its check. Fixed phrases: `// notify the user`,
  `// warn the user`, `// expose <thing>`, `// notify listeners about <thing>`, `// keep track of <things>`,
  `// do not proceed further`, `// iterate over ...`, and `// <thing> <done> successfully` above a final `return true;`
  (R-059).
- A comment line follows a blank line or opens a block; it never follows code and is never followed by a blank line
  (R-060). `// NOTE: <lowercase clause>` marks a real trap and stays rare; there is no TODO or FIXME (R-061).
- More than one sentence inside a body is a block comment. Statements carry no trailing comments (R-062, R-063).
- A comment changes together with its code (R-064). A platform limit is noted in one line where the code depends on it
  (R-065). Analyzer findings are fixed in the code; there are no suppressions beyond a bare trailing `// NOLINT` (R-066).

## 7. Function bodies

- Guards come first, one requirement each under its lowercase comment, with an early return and no `else` after them; a
  computed value and its check share one block (R-067, R-068).
- A commented branch is split as `}`, blank line, `// comment`, `else if (...) {` (R-069).
- Every local that is not a pointer and does not change is `const` (R-070). One declaration per line, `=` for values
  and `()` for constructor arguments, scalars initialized, no `T x{}` (R-071).
- A member is used directly; a snapshot gets its own name, `current<X>` or `my<X>` (R-072).
- Casts are `static_cast`; `reinterpret_cast` only views a byte buffer as characters and back (R-073).
- Integer literals carry no suffix, hex digits are upper case, no digit separators (R-074). Pointers are compared with
  `nullptr`, emptiness is `.empty()`, a bool is tested bare and an integer against an explicit value (R-075).
- A ternary only picks a value; it never acts and never nests (R-076). An empty value is returned as `return {};`
  (R-077).
- A result kept on purpose but not used is `[[maybe_unused]] const T name = call();`; never a cast to `void` (R-078,
  R-079). Increments are prefix (R-080).
- Every `case X: {` is braced with its `break;` or `return` inside; `case X::UNKNOWN:` stands on top of a braced
  `default: {` (R-081). No magic numbers: a value comes from a settings or definitions constant or from a named
  function-local `static constexpr` (R-082). Containers and `std::string`, no local C arrays with C string functions
  (R-083).
- A search result is checked by a not-found guard before it is exposed (R-249).

## 8. Loops and algorithms

- There is no range-based `for`. The algorithm says what the loop does: `std::for_each`, `std::any_of`, `std::all_of`,
  `std::find_if`, `std::count_if`, `std::accumulate`, `std::transform` (R-084). An index `for` stays where the index is
  the point; a `while` drives input and parse loops with an explicit advance (R-085, R-086).
- Read-only algorithms take `cbegin()` and `cend()` (R-087). `std::accumulate` starts with a value of the result type
  (R-088). A lambda names its captures, always has `()` and takes class types by const reference (R-089).
- `std::min`, `std::max` and `std::clamp` with one type (R-090). The result of an algorithm has its iterator type
  spelled out; `auto` holds only lambdas (R-091).

## 9. Names and types

- Names are full words: `message`, `buffer`, `length`, `index`; never `msg`, `buf`, `len`, `idx`, and no member prefixes
  (R-092). Limits are `MAXIMUM_` and `MINIMUM_`, never `MAX` or `MIN` (R-093).
- A known acronym is written as a word in camelCase and PascalCase names (`isTcpEndpoint`, `CurveKeys`, `ZapHandler`)
  and in upper case in UPPER_SNAKE constants and enum values; `CRC` stays upper case (`getCRC32`); `Id` is a word
  (R-094). A converter's parameter is named after the type it converts, never `raw...` (R-095).
- The unit lives in the chrono type, the constant suffix or the comment, never in a camelCase name (R-096). Containers
  are plural, numbers of things end in `Count` (R-097, R-098).
- A boolean member is an adjective or participle; accessors are `getX() const` and `setX(...)`; `is` only names a
  function that tests its argument (R-099, R-100).
- A function that writes to the wire is `sendX`; housekeeping is `maintain()`, teardown `cleanUp()` (R-101). A
  notification is answered by `onReceivedX` on a handler interface; a keyed lookup is `get<Thing>With<Key>()` (R-102,
  R-103).
- Integers with a size on the wire or in memory have a fixed width, sizes and indexes are `size_t`; `int` stays for the
  values of C and library interfaces, exit codes and small local constants and counters; never `unsigned`, `long` or
  `short` (R-104, R-105). Durations and time points are `std::chrono::milliseconds` with chrono literals (R-106). An
  enum converter to a string returns `std::string_view` built with `return {"NAME"};` (R-107).

## 10. Constants, enums and converters

- A settings header holds one declaration per line with a trailing lowercase comment (R-108). A literal constant is
  `constexpr UPPER_SNAKE` at namespace scope; a value that comes from the build is read once into a PascalCase constant
  (R-109, R-110, R-115). A duration constant is `constexpr std::chrono::milliseconds NAME_MSEC = 250ms;` with
  `_TIMEOUT_MSEC`, `_PERIOD_MSEC` or `_DELAY_MSEC` (R-111).
- A source file has no constants at file scope; a constant of one function is a function-local `static constexpr`
  (R-114). `static_assert` checks follow the namespace at the end of the header (R-154).
- Every enum is `enum class Name : uint8_t`, or `: uint16_t` where its values or their field need two bytes, and its
  name ends in `Type` (R-116, R-117). A value enum has a block comment, `UNKNOWN = 0` first and every value numbered
  with a trailing comment (R-118 to R-120). After each enum come `from<Enum>` and `to<Enum>` (R-121); of a string
  converter `from` is a braced switch and `to` an `if` chain that ends in `UNKNOWN`, of an integer converter `from` is a
  `static_cast` and `to` a braced switch (R-122, R-123). Enums of the whole protocol live in
  `core/include/Definitions.h` (R-124 to R-126).

## 11. Errors and logging

- There are no exceptions; a failure is a `bool`, an empty value or a `...StatusType` value (R-127). The boundary files
  of section 14 are the only places that catch.
- A log message with arguments is built into a named `const std::string` under `// notify the user` or `// warn the
  user`, then logged; there are two levels, debug and warning, and output goes only through `Utils::logDebug`,
  `Utils::logWarning`, `Utils::printLine` and `Utils::printErrorLine`; the message layer does not log (R-128, R-129).
- `Socket` logs `Starting the socket <name> on <endpoint>`, `Started the ...`, `Closing the ...` and
  `Closed the ...`. A secret key, a password or a token is never logged and never a constant (R-130).
- Text is built from strings with `std::to_string`, never with `snprintf` (R-131). Every invalid input is rejected with
  a warning that names the argument and the reason; a library returns a status instead of clamping silently (R-132).

## 12. Tests

- A feature has `tests/test_<Feature>.cpp` with the fixture `class Test<Feature>`; test doubles are `Mock<Thing>` above
  the fixture, and every file keeps its own mocks and helpers (R-158, R-159). A test file includes only
  `<catch2/catch_all.hpp>` from Catch2, states `using namespace netcom;` after the includes and runs every test case
  with `TEST_CASE_METHOD` (R-160 to R-162).
- The fixture constructor is commented `<Feature> test fixture.` and builds its objects in `// initialize <thing>`
  steps; the destructor releases them in reverse under `// close <thing>` (R-163 to R-167). Test case bodies use the
  fixture members without `this->` (R-168).
- A test name is a capitalized sentence without a full stop; the tags are `[<Feature>][test<What>]` (R-169, R-170).
  Every block of a test opens with one short lowercase `//` line (R-171).
- Assertions are `REQUIRE` and `REQUIRE_FALSE` only; "is not" is `REQUIRE_FALSE(a == b)` (R-172 to R-175). The API
  tests of msgpack-c, `tests/test_ApiMessagePack*.cpp`, are the one exception: msgpack-c throws and has no C API, so
  `REQUIRE_THROWS_AS` proves which exception a call throws, without a `try` in the test. A literal has the type of the
  value it meets (R-176, R-177). `CAPTURE` shows the asserted payload (R-178). Test locals are `const`;
  one check over several inputs walks a `static const` table, never `GENERATE` (R-179, R-180).
- A test never sleeps for a fixed time. Time passes only by advancing the `MockClock`, and a wait for an asynchronous
  condition is `TestSupport::waitFor`, a bounded poll that fails when the condition never holds (R-181, R-182).
- Test data lives in `tests/test_data/` (R-184). A regression test goes into the feature's own test file; every change
  comes with tests that fail without it; inputs are deterministic with fixed seeds, and no test may fail (R-186 to
  R-190). Tests of a class with threads also run under the thread sanitizer, all tests under ASan and UBSan.
- The pitfall tests of lecture L056 live in `tests/test_Pitfalls.cpp`; its header indexes the thirty pitfalls and names
  the test that shows each one.

## 13. The rules of check_style.py

`python3 tools/analysis/check_style.py` reports nothing (R-221). It checks these rules; every other rule of this
document is checked by reading.

| Rules | What the script finds |
|---|---|
| R-004, R-008 | a carriage return in a line end, a file that starts with a comment |
| R-012 | an include through an include directory instead of a relative path, `include_directories` in CMake |
| R-016, R-021 | a using-declaration outside the tests, a typedef, a template or a constexpr function |
| R-019 | `#ifdef`, `#if !defined` or `#ifndef` outside a guard |
| R-024 | `[[nodiscard]]` on a `void` function or on an enum converter |
| R-026, R-027, R-028 | `const_cast`, `std::move`, a top-level `const` on a pointer, an optional output pointer |
| R-030, R-071 | a bare `{}` argument or a brace value-initialization |
| R-033 | `override` outside the destructor of a class that others derive from |
| R-041, R-042, R-045 | a reference member without a reference comment, a default member initializer, a `mutable` member that is not a lock |
| R-050, R-051 | a block comment that is not one sentence per ` * ` line between `/*` and `*/` alone, two `//` lines in a row |
| R-058, R-060, R-061, R-064 | a body comment with a capital letter or closing punctuation, a comment line after code or before a blank line, a `NOTE` without a lowercase clause, `TODO` and `FIXME`, the word folder |
| R-066 | an analyzer suppression |
| R-074, R-078, R-080 | a `U` suffix, lower-case hex digits, digit separators, a cast to void, a postfix increment or `+= 1` |
| R-075, R-176 | a size compared with zero or with a bare literal |
| R-083, R-084, R-089, R-090, R-091 | a C array of literal size, a range-based `for`, a default capture or a `candidate` parameter, a hand-written minimum or maximum, `auto` outside a lambda |
| R-092, R-093, R-095, R-096, R-100, R-101, R-103, R-106, R-111, R-248 | names: abbreviations, `MAX` and `MIN`, `raw`, units in names, `is`, `has` and `can` accessors, `transmit` and `update`, `find` and `By`, time as an integer, `_MS` and integer timeout constants, letter-suffixed names |
| R-104 | `unsigned`, `long` or `short` |
| R-108 | a comment line in a settings header |
| R-110, R-114 | a `static constexpr` in a header, a constant at file scope of a source |
| R-117, R-134, R-151 | an enum name without `Type` or `Key`, a serialize or encode name, a width helper without the type name |
| R-127, R-129, R-131 | an exception, output outside the log functions, `snprintf` |
| R-150, R-181, R-190 | a literal delay, time advanced by a bare number, an unseeded or platform random source |
| R-159 | a shared test header other than `TestSupport.h` and `MockClock.h` |
| R-160 to R-162, R-168, R-169, R-170, R-172, R-173, R-180, R-183 | a Catch2 header other than `catch_all.hpp`, a using-declaration or a named namespace in a test, `TEST_CASE` without a fixture, `this->` in a test case body, test names and tags in lower case, assertions other than `REQUIRE` and `REQUIRE_FALSE` (`REQUIRE_THROWS_AS` in the msgpack-c API tests), `!` or `!=` in a `REQUIRE`, `GENERATE`, a Catch2 main |
| R-194, R-196, R-202 | CMake: no blank between `if`, `foreach` or `while` and its `(`, `option()` calls other than the build options, a library type, a glob or a source list variable |
| R-206, R-207, R-210, R-253 | CMake: per-case test discovery or test labels, `FetchContent`, a forced build type, a one-line or `PUBLIC` `target_link_libraries` |
| R-214, R-224 | `build/x` or `x.patch` not ignored by `.gitignore`, asked when `.git` is a directory; an analyzer configuration or a `cmake` directory in the root |
| R-242, R-249, R-250, R-251 | `make_unique`, `make_shared` and `reset()`, a ternary on `end()`, a class in a program source, `char **argv` |
| R-258, R-259, R-260 | `try` or `catch` outside the boundary files, a platform macro outside the platform sources, a line of `style_exceptions.txt` that is not `path rule-id reason` or names a file outside `examples/` |
| L-1.2 | an include that breaks the layering of the library |

The layering is `core` (standard library only), `message` (adds MessagePack), `transport` (adds ZeroMQ), `security`
(adds `transport`, ZeroMQ and libsodium to `core`), `patterns` (uses every library module), `apps/common` (the library)
and `apps/<study>` (the library and `apps/common`). `tests`, `examples` and `fuzz` use everything.

## 14. Rules of netcom

netcom adds these rules to the rulebook of sercom, numbered after R-254, the last rule of that rulebook.
R-255, R-256 and R-257 are checked by reading, R-258, R-259 and R-260 by `check_style.py`, R-261 and R-262 by the build.

- R-255, bounded retries. A client retries at most `MAXIMUM_RETRY_COUNT` times with exponential backoff and jitter. It
  keeps the request id, and on exhaustion it hands a retry report to its handler and logs one warning. The reconnect of
  ZeroMQ itself stays on, as the periodic reconnect of sercom (R-141) does. The retries of a request end, because
  its answer may never come.
- R-256, sequences. Sequence numbers on network streams are `uint64_t` and are compared plainly. A publisher that
  restarts starts a new epoch, so a smaller number after a restart is not a loss.
- R-257, the thread rule. One socket belongs to one thread, and `Socket` enforces it: a call from another thread that
  uses the ZeroMQ socket is refused with a warning, with `WRONG_THREAD` where it returns a status. Threads talk through
  inproc only. The one object that threads share is the `Context`. No lock is held across a socket call; a lock guards
  pure state, such as the access policy of the `ZapHandler`.
- R-258, boundaries. `try` and `catch` stand only in the boundary files of the library: `zmq::error_t` is caught in
  `transport/src/Socket.cpp`, the exceptions of MessagePack unpacking in the message readers. Every other call goes
  through the C API with an explicit check of its result. A teaching example may catch, see R-260.
- R-259, platform sources. A platform macro stands only in the platform sources of `apps/common`, one stem per pair of
  `src/posix` and `src/windows`, chosen by CMake. The library, the tests and the examples hold no platform code. The
  permissions of a key file therefore come from the umask, and the deploy scripts of lecture L108 set them.
- R-260, teaching exceptions. `tools/analysis/style_exceptions.txt` lists lines `path rule-id reason`, only for files
  under `examples/` and only for the idioms that an example teaches: the MessagePack macros, adaptor specialisations,
  the `try` and `catch` that `as<T>()` and `convert()` need, and `FetchContent` in the consumer project that fetches
  netcom (R-207). Each such example says on screen why the library does it differently.
- R-261, third-party headers. The headers of libzmq, cppzmq, MessagePack, libsodium and SQLite come through their CMake
  targets as system includes, never with `-I`; Catch2 has no such target, its headers come with `-I` and build clean.
  With `-I` the strict warnings of the build report 94 warnings in the cppzmq and msgpack-c headers with GCC 9.4, 97
  with Clang 18.1 and 377 with the MinGW 9.3 cross compiler; with `-isystem` none.
- R-262, static programs on Windows. Every executable links with `-static` on Windows, through the interface link
  option of `${PROJECT_NAME}_settings`, so that a program runs without MinGW on the `PATH`.

## 15. CMake, scripts and documents

- `CMakeLists.txt` starts with the values a user may change, then the `# DO NOT EDIT BELOW #` banner, then the build
  logic; every block opens with one lowercase `#` phrase; commands are lower case; link lists put one item per line, the
  source list of a library one header and its source per line (R-191 to R-194). Build values are UPPER_SNAKE `set()`
  lines; the limits reach the code only through the `${PROJECT_NAME}_settings` interface target, the version and the git
  hash through `${PROJECT_NAME}_version` (R-195 to R-198). Every `target_link_libraries` call uses one keyword,
  `PRIVATE`, or `INTERFACE` on an interface target; the wrapper targets of the dependencies and the thread library hang
  on `${PROJECT_NAME}_settings`, the five module libraries on `${PROJECT_NAME}_modules`, so a target lists only its own
  libraries (R-253). A block that repeats for several targets is one helper function called one line per target
  (`add_wrapper_target`, `add_example`, `add_program`, `add_fuzzer`), and the aliases, export names and installs of the
  libraries are one `foreach` (R-213); the source lists of the libraries stay inline and the test list one file per line
  (R-202, R-205). Dependencies are git submodules in `dep/` and are never changed (R-207, R-208).
- A shell script starts with `#!/bin/bash`, a framed `#` block and a `# usage:` line; every helper has `--help`,
  overridable defaults and a PowerShell twin where Windows needs one (R-216 to R-220).
- Documents describe the intended behaviour and state results as measured numbers with units and sample sizes (R-230 to
  R-232). A commit subject is `FileName: Comment`, imperative, without a full stop, one commit per file or header and
  source pair (R-233 to R-238). Commits and documents carry no tool attribution (R-239).
- The sanitizer builds need no suppression of netcom frames; `tools/analysis/tsan-suppressions.txt` names third-party
  frames only, with its reason (R-225).
