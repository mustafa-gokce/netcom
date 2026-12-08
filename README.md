# netcom

Packet Based Networking Library in Plain C++17 with ZeroMQ and MessagePack for Linux and Windows

## Contribution guidelines
Contributions follow the rules below, the layout of the repository and the tools are described in [docs/OVERVIEW.md](docs/OVERVIEW.md).
1. Fork the project.
2. Clone the fork.
3. Create a branch named `username-YYYY.MM.DD-NN`, never commit on the main branch.
4. Group the commits by file and name them as: `FileName: A small comment for the commit` (a header and its source share the name).
5. Codes must not contain any warnings or errors.
6. Every contribution comes with its tests.
7. A contribution must not break the auto tests.
8. Codes must be formatted with: `clang-format --style=file:tools/analysis/clang-format.yaml -i <file>`
9. Codes are plain C++17 without platform branches.
10. Every library includes only the layers below it: `core` the standard library, `message` MessagePack, `transport` ZeroMQ, `security` libsodium, `patterns` all of them.
11. Codes must be checked with `cppcheck` and `clang-tidy` through `tools/run_static_analysis.sh` and must not contain any warnings.
12. Codes must follow the coding and commenting style of [docs/STYLE.md](docs/STYLE.md), `python3 tools/analysis/check_style.py` checks its countable rules.
13. Push the branch to the fork.
14. Open a pull request.
15. Wait for the tests to pass on Linux and Windows (changes of timing or threads need at least 10 consecutive passing runs).
16. Wait for the approval.

## Contributors
### [mustafa-gokce](https://github.com/mustafa-gokce) - Maintainer, Developer

## License
netcom is free to use for any purpose under the BSD Zero Clause License, without any warranty: see [LICENSE](LICENSE). The libraries under `dep/` keep their own licences, listed in [THIRD-PARTY.md](THIRD-PARTY.md).
