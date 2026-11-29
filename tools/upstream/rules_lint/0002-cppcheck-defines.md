## Summary

The cppcheck aspect gives cppcheck a target's include paths but none of its defines. So cppcheck checks a configuration other than the one the target is compiled in, and it misses defects that exist only in that configuration. Take this source:

```c
#ifndef BUF_LEN
#define BUF_LEN 8
#endif
char buf[BUF_LEN];
void clear_fifth(void) { buf[4] = 0; }
```

In a `cc_library` with `defines = ["BUF_LEN=4"]` or `local_defines = ["BUF_LEN=4"]`, the write is out of bounds as built. cppcheck sees `BUF_LEN` as 8 and reports nothing. The aspect's `args` make it worse: if they contain any `-D`, for example to model the compiler, cppcheck checks only the configuration those name, which has none of the target's defines. The clang-tidy aspect already passes defines (#477).

## Change

- `cppcheck_action` passes the target's `defines` and `local_defines` as `-D`, using #1120's deferred `add_all(..., format_each = "-D%s")`.
- The aspect merges the target's compilation context with those of its `implementation_deps`. It always does so for a `cc_library`, which has that attribute even when it is empty. The merged context has no `local_defines`, because they do not propagate; I checked this on Bazel 7, 8 and 9. So the aspect now takes them before the merge and passes them to `cppcheck_action` in a new optional `local_defines` argument. For other callers that argument defaults to `compilation_context.local_defines`.
- This changes behaviour. Given any `-D`, cppcheck checks only that configuration, rather than every `#ifdef` combination it finds (up to `--max-configs`). For a target with defines, that configuration is now the target's own. Users who also want the other configurations can add `--force` or `--max-configs=N` to the aspect's `args`.

This builds on #1120, which rewrites the same lines and adds the analysis test that this change extends. It rebases cleanly onto `main` with #1120 applied.

## Tests

- `//lint/test:cppcheck_args_test`, from #1120: its fixture now has defines, a transitive define and a local define containing a space. The test expects them as `-D`, between `--error-exitcode` and the include paths. A second test, `cppcheck_args_test_local_defines`, passes `local_defines` in place of the context's, as the aspect now does. All 15 `//lint/test/...` tests pass on Bazel 7.6.0, both on #1120's base and rebased onto `main`.
- skylib's `analysistest` collects a target's actions before any extra aspect runs, so it cannot see the aspect's own actions. I therefore tested that path end to end: a minimal module with the cppcheck aspect, cppcheck 2.20.0 and Bazel 9.2.0, linting the source above in two targets.

  | | `defines = ["BUF_LEN=4"]` | `local_defines = ["BUF_LEN=4"]` |
  |---|---|---|
  | before | not reported | not reported |
  | defines from the merged context only | `arrayIndexOutOfBounds` | not reported |
  | this PR | `arrayIndexOutOfBounds`, in the text and XML reports | `arrayIndexOutOfBounds`, in the text and XML reports |

  The middle row is how I found that the merge drops `local_defines`.
- buildifier 10.1.0 (`-mode=check -lint=warn`) reports nothing on either changed file.

I found this linting an embedded firmware project that builds one source tree twice, once per network stack, choosing between them with a define. The project carries an earlier form of this change as a patch to 2.9.1, without the `local_defines` fix.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
