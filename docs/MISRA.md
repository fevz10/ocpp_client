# MISRA C:2012

The code in `main.c` and `src/` is checked with the MISRA addon of cppcheck:

```bash
./tools/check_misra.sh
```

This is a guideline for the code, not a claim of MISRA compliance. The addon covers only a part of the rules, and
compliance also needs a documented process. `src/cJSON.c` is third-party code and is not checked.

## Accepted deviations

| Rule | Reason |
| ---- | ------ |
| 8.9 | Tables and the session state stay at file scope, next to the types they use (advisory rule) |
| 9.3 | Only the request table in `src/Calls.c`: unused fields at the end stay zero |
| 11.5 | `void *` arguments of callbacks and the result of `malloc()` have to be converted |
| 11.8 | Only `posix_spawnp()` in `src/Process.c`: POSIX declares the arguments without `const` |
| 21.3 | cJSON and libwebsockets use dynamic memory, so their buffers have to be released with `free()` |
| 21.5 | `signal()` is needed to stop the client cleanly |
| 21.6 | The log, the configuration and the transaction file use `stdio.h` |
| 21.10 | OCPP timestamps need `time.h` |
| 22.10 | `errno` is checked after `read()`, which sets it according to POSIX |

`tools/misra_suppressions.txt` also lists 17.3 (implicit declaration), which cppcheck reports by mistake because
it does not read the system headers. The compiler checks this rule with `-Wall`.
