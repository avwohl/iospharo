# Changes for upstream projects, for review by the owner

Start with the [open PRs and next checks](review-2026-12-31.md).
Use the [review procedure](review-checklist.md) before a submission or revision.

The [28 December review](review-2026-12-28.md) compares the archived
proposals with current upstream source and links to the updated patches.

The [proposal status list](STATUS.md) shows which proposals have a PR,
which have only an issue and which we have yet to submit. It uses the
December proposal numbers. The numbers changed after November.

The [Soogle section](STATUS.md#soogle-repositories) lists the proposals
for add-on packages and their dependencies. The [repository index](../../scripts/pharo-bugs-site/site/soogle.html)
links each package to its proposal, if available.
The [26 December review](../soogle-repairs-2026-12-26.md) describes
the test results. It also covers Image 48 for [Heap](pharo-heap-storage.patch)
and VM 10 for the [experimental macOS SSL option](cog-macos-openssl.patch).

For the [13 December Pharo 15 review](https://www.awohl.com/pharo_bugs1/)
use the [project archives](https://www.awohl.com/pharo_bugs1/projects.html).
The earlier drafts below use older source revisions. The new review records
the tested revisions, comparison results and limitations for each proposal.

This directory has the changes that this project prepared for the stock Cog
VM (`pharo-project/pharo-vm`) and for the Pharo image.  The owner reviews
each change before anyone sends it.

Each Cog change is also a local branch in `~/src/pharo-vm`, made from
`origin/pharo-12`.  A patch file here is the copy that stays if that clone
is lost.

## Pull requests for Pharo 15 (2026-11-23)

[prs/README.md](prs/README.md) has 11 pull requests for 10 defects of the
Pharo 15 image and of Cog, each with a local branch, a patch file and the
measured before and after results.  The Cog pull requests in `prs/` are
made from the current `origin/pharo-12` head.  They replace the Cog
branches of the table below for 5 of the defects.

## How to build stock Cog on this Mac

The pinned code-generation VM of the Cog build does not start on macOS 27
(see "Code-generation VM for macOS arm64" in
[cog-changes.md](cog-changes.md)).  Give the build a stock VM that starts:

```
cmake -S ~/src/pharo-vm -B <build-dir> \
  -DGENERATE_PHARO_VM=/tmp/harness/pharo-vm/Pharo.app/Contents/MacOS/Pharo
cmake --build <build-dir> -j4
```

The VM is then `<build-dir>/build/vm/Debug/Pharo.app/Contents/MacOS/Pharo`.
The stock VM in `/tmp/harness` comes from
`curl -sL https://get.pharo.org/64/130+vm | bash`.

## Cog changes

| Change | Branch in `~/src/pharo-vm` | Patch file | State |
|---|---|---|---|
| SocketPlugin: local address from any interface that is up | `fix/resolver-local-address-any-interface` | `cog-socketplugin-local-address.patch` | [Issue #1257](https://github.com/pharo-project/pharo-vm/issues/1257) only. The patch is experimental. |
| Typed store primitives respect the write barrier | `fix/write-barrier-typed-stores` | `cog-write-barrier-typed-stores.patch` | committed on the branch, tested |
| `primitiveDoNamedPrimitiveWithArgs`: `PrimErrNotFound` | `fix/named-primitive-not-found-in-simulation` | `cog-named-primitive-not-found.patch` | committed on the branch, tested |
| Code-generation VM for macOS arm64 that starts on macOS 27 | `fix/vmmaker-bootstrap-vm-darwin-arm64` | `cog-vmmaker-bootstrap-vm-darwin-arm64.patch` | tested, not committed: the change is a version pin, and the owner must approve a pin |
| FFI: a callback from another thread with the same-thread runner | `fix/same-thread-runner-callback-from-other-thread` | `cog-same-thread-runner-callback-from-other-thread.patch` | [VM PR #1246](https://github.com/pharo-project/pharo-vm/pull/1246) |
| SocketPlugin: a failed `bind` or `listen` of the listen primitives gives an error | `fix/socket-listen-bind-result` | `cog-socket-listen-bind-result.patch` | committed on the branch, tested |
| SocketPlugin: an integer option value of each length, and `SO_LINGER` | `fix/socket-option-values` | `cog-socket-option-values.patch` | [VM PR #1247](https://github.com/pharo-project/pharo-vm/pull/1247) and [image tests #20714](https://github.com/pharo-project/pharo/pull/20714) |
| Spur: low space before the old-space limit | `fix/low-space-signal-before-old-space-limit` | `cog-low-space-before-old-space-limit.patch` | committed on the branch, tested |
| NewFilePlugin: checks of the buffer and of the handles | `fix/newfile-plugin-buffer-and-handle-checks` | `cog-newfile-plugin-buffer-and-handle-checks.patch` | committed on the branch (2 commits), tested |
| Cogit: a followed literal goes back into the method with no store check (a segmentation fault in a full GC) | `fix/indexforselector-store-check` | `cog-indexforselector-store-check.patch` | committed on the branch, tested with the package row that showed the crash |

The defect, the change and the test of each row are in
[cog-changes.md](cog-changes.md).

## Cog defects with no change yet

- A segmentation fault in the garbage collector in the PharoMisc row of the
  package run (`TkThreadTest>>testFinalization`, with three sockets on one
  port).  The cause is not known.
- A segmentation fault of `MorphicWindowManagerTest` in an interactive
  session (1 of 3 runs).
- A heap-corruption abort (`nanov2_guard_corruption_detected`) in the TLS
  handshake of a libgit2 clone or fetch, in the stock VM v12.0.6-beta: 6
  of 11 loads of the VMMaker dependencies in a Cog build (2026-11-23).
  The cause is not known.
