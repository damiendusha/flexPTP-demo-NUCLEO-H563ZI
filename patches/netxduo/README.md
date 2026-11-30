# NetX Duo patches

One patch against `c690f59` (`v6.5.2.202603b_rel`), applied by the Bazel fetch:
`//bazel:repositories.bzl` lists it in the `patches` of the `new_git_repository` for `@netxduo`.
Found by the board's UBSan image, phase 7 of
[`docs/static_analysis_plan.md`](../../docs/static_analysis_plan.md). **Not filed upstream yet**: a
draft goes to the maintainer for review first, as the flexPTP ones did.

| Patch | File | What it fixes |
|---|---|---|
| `0001-nx-link-header-parse-unsigned-shifts` | `common/src/nx_link.c` | `nx_link_ethernet_header_parse()` assembles the destination and source address LSWs from `UCHAR`s, which promote to `int`, so `data_ptr[2] << 24` shifts into the sign bit for any byte of `0x80` or more: undefined behaviour. Every broadcast frame has such a byte. GCC produces the right value, so nothing looked wrong; under `--features=ubsan_trap` the first ARP after link-up trapped, at `nx_link.c:737`. Now each byte is widened to `ULONG` first |

Only the `<< 24` shifts are undefined -- a byte shifted by 16 or 8 cannot reach the sign bit --
and these two are the only ones in the files this build compiles; the eight others in NetX Duo
are in its IPv6 code, which `NX_DISABLE_IPV6` leaves out.

## Regenerating

From the working clone, `~/git/netxduo-fixes`, branch `fix/nx-link-header-parse-shifts` off the
pin:

```bash
git -C ~/git/netxduo-fixes format-patch --stdout --no-signature -1 fix/nx-link-header-parse-shifts \
    > patches/netxduo/0001-nx-link-header-parse-unsigned-shifts.patch
```

Delete it, and its entry in `//bazel:repositories.bzl`, when the fix is in a NetX Duo the pin
moves to.
