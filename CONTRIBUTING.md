# Contributing to aelang

Thank you for your interest in contributing to **aelang**!

aelang is currently in early pre-1.0 development. Before opening a large pull request or proposing a language change, please start a thread in [GitHub Discussions](https://github.com/solid-matrix/aelang/discussions) so we can align on design goals and avoid wasted effort.

## Repository Scope

- **`solid-matrix/aelang`** (this repository): compiler (`compiler/`), built-in core library (`core/`), bundled open-source target sysroots (`sysroot/`), and public English documentation (`README.md`, `doc/`).
- **`solid-matrix/ae`**: official standard libraries (`ds`, `math`, `os`, `crypto`, `testing`). Please open standard-library issues and PRs in [`solid-matrix/ae`](https://github.com/solid-matrix/ae).

## Development Workflow

1. Fork or branch from up-to-date `main` using a descriptive typed branch name (`feat/*`, `fix/*`, `perf/*`, `refactor/*`, `docs/*`, `ci/*`, or `chore/*`).
2. Follow [Building from Source](doc/building-from-source.md) to configure and build the compiler locally.
3. Keep all public documentation, comments, commit messages, and PR descriptions in this repository in **English**.
4. Format compiler C17 code with `.clang-format` and aelang code with `ae fmt`.
5. Use [Conventional Commits](https://www.conventionalcommits.org/) for commit messages and PR titles (for example, `fix(semantic): ...`, `feat(core): ...`, `docs(readme): ...`).

## Verification Before Opening a PR

Run the relevant checks locally before submitting:

```sh
# 1. Compiler unit tests
cd compiler
ctest --preset <your-preset> --output-on-failure

# 2. Version single-source-of-truth check
python3 compiler/scripts/bump-version.py --check

# 3. Core library formatting, doc comments, and tests
ae fmt --check -p core
ae doc --check -p core
ae test -p core --mode debug
ae test -p core --mode release
```

For compiler C17 changes, please also verify with the `*-asan` preset (`-DAE_WARNINGS_AS_ERRORS=ON`) when available on your host.

## License

By contributing to aelang, you agree that your contributions will be licensed under the [Apache License 2.0](LICENSE).
