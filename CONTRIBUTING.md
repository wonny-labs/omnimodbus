# Contributing to OmniModbus

For anyone who wants to report a fault, ask for a feature or change the library.

- **A question, a fault or a missing feature:** open an issue on GitHub. For a fault, add the version, the system, and the frames from a [trace](doc/errors.md#look-at-the-frames).
- **A vulnerability:** never in an issue; [Security](SECURITY.md) says how.
- **A change:** open a pull request. For a new feature or a change of the calls, open an issue first. The [requirements](doc/requirements.md) say what belongs to 1.0 and what is out of scope.

## Rules for a change

1. **Clean room.** Do not read or copy the source code of libmodbus, also not its tests and examples. Its public documentation and its running behaviour are fine. Do not copy code from any other project either.
2. **Test first.** Write a test that fails, then the change. Do not weaken a test to make a change pass.
3. **Keep the promises of the design:** no heap, no thread, no global data that change, and no call that waits without being asked to. The [requirements](doc/requirements.md#6-platforms-and-quality) have the full list.
4. **C99 without warnings,** with GCC and Clang, also when built as C17, and headers that also work in C++. Follow the style of the code around yours; `git clang-format` formats the lines that you changed.
5. **Public names** in C start with `omb_` or `OMB_`. Files, include paths, programs, and the names in CMake and Kconfig have `omnimodbus` in full. The comment in the header is the contract of a call: arguments, limits, results, and what must stay in place.
6. **Each file** begins with the copyright and licence lines of the others: Apache-2.0.
7. **No names of companies, customers or products** in code, tests or documents, except those of the hardware and software that the library works with.

## Before you open the pull request

The [development container](doc/build.md#development-container) has what the tests below need, for Linux and for Zephyr.

Run all tests on Linux:

```sh
sh scripts/test-linux.sh
sh scripts/test-linux.sh -s
```

If you changed something for Zephyr, also run `sh scripts/test-zephyr.sh`. [Test OmniModbus](doc/testing.md) has the details.

## Documents

A change of the behaviour also changes the documents, in the same pull request.

- Each fact has one home, and other pages link to it. The [documentation map](doc/README.md) shows what each page is for.
- Describe what is true now, not what changed. Say it when something is not tested.
- Run every command that you write, and compile every program.
- Use short sentences and plain words, because many readers do not have English as their first language.
