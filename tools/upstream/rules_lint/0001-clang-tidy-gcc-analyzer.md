## Summary

When `-fanalyzer` is among the compile flags, the clang-tidy aspect reports this error in every C and C++ file it lints:

```
error: unknown argument '-fanalyzer'; did you mean '-Xanalyzer'? [clang-diagnostic-error]
```

`-fanalyzer` turns on GCC's static analyzer, which a GCC toolchain can enable for every compile. Clang has no such option, and none of the analyzer's other options either: clang-tidy 22.1.8 rejects `-fno-analyzer`, `-fanalyzer-verbosity=2`, `-fanalyzer-checker=taint`, `-fno-analyzer-feasibility`, `-fdump-analyzer-stderr` and the rest as unknown arguments. As things stand, a target built with GCC's analyzer cannot be linted unless the flag is first taken out of the toolchain.

## Change

`update_flag` now drops GCC's analyzer options, as it already drops `-fstack-usage` and `-fno-canonical-system-headers`. It matches them by prefix (`-fanalyzer`, `-fno-analyzer`, `-fdump-analyzer`), because the analyzer has dozens of options and a project that enables it often tunes it with some of them. No option in clang-tidy 22.1.8's option table starts with any of the three.

## Tests

- `//lint/test:clang_tidy_flags_test` has a third test, `gcc_analyzer_options_test`. It fails without this change and passes with it, on the repository's Bazel 7.6.0.
- End to end: a minimal module uses `lint_clang_tidy_aspect` with the host's GCC toolchain, clang-tidy 22.1.8 and `--copt=-fanalyzer`, on Bazel 9.2.0. It lints a one-line C library:
  - before: the clang-tidy action's command line contains `-fanalyzer` (`bazel aquery`), and the lint fails with the error above;
  - after: `-fanalyzer` is no longer on the command line, and the lint passes.
- buildifier 10.1.0 (`-mode=check -lint=warn`) reports nothing on either changed file.

I found this linting an embedded firmware project whose ARM GCC toolchain enables `-fanalyzer`. The project carries this change as a patch to 2.9.1.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
