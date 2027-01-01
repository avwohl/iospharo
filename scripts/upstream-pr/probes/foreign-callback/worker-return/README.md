# Return a foreign callback directly to its caller

[Five-line VM patch](worker-return.patch) · [Review discussion](https://github.com/pharo-project/pharo-vm/pull/1246#discussion_r5109496261) · [Earlier binding experiment](../README.md)

Use one `TFWorker` for both the callout and the library's ordinary callback.
No method declares a join. No callback needs a second runner.

When C starts a thread that calls Pharo, [the worker](https://github.com/pharo-project/pharo-vm/blob/d4d0ada119ed6d251b8af8087993aa74fda4d3f3/src/ffi/worker/worker.c#L39-L79)
already gives that invocation a semaphore. Queuing the return on the worker
can leave it behind a join. The patch signals the semaphore directly.
When the worker itself calls Pharo, the payload is null and the worker still
receives a queued return to leave its nested loop.

**Scope.** The library must be able to run off the VM thread. The callback
cannot synchronously call a worker that is waiting for it. The original
`TFSameThreadRunner` join in #1246 remains unresolved. Keep the PR on hold.

## Mac verification

Use macOS arm64 and a clean Pharo 15 image with `TFUFFICallbackTest` and
`FFILibrary>>newCallback:signature:block:`. Keep the matching changes and
sources files beside the image. Follow the [review checklist](../../../../../docs/upstream/review-checklist.md).
Keep the results local.

1. Build two full Cog VMs from the same `pharo-12` revision in separate
   checkouts. Record the SHA. Windows used [bba6d0ed7](https://github.com/pharo-project/pharo-vm/commit/bba6d0ed7873651cb4e911626de82dc11e96e71a).
   Leave the base clean. Apply only the worker patch to the second checkout.
   Use separate configured CMake build directories. Run these commands
   from the iospharo root with absolute paths.

   ```bash
   probe="$PWD/scripts/upstream-pr/probes/foreign-callback/worker-return"
   git -C "$PATCHED_SRC" apply --check "$probe/worker-return.patch"
   git -C "$PATCHED_SRC" apply "$probe/worker-return.patch"
   git -C "$PATCHED_SRC" diff --stat
   scripts/vmrun.sh cogbuild "$BASE_BUILD"
   scripts/vmrun.sh cogbuild "$PATCHED_BUILD"
   ```

2. Set `BASE_VM` and `PATCHED_VM` to the two executables ending in
   `/Pharo`. Verify that each loads its own rebuilt core. Set `IMAGE` to
   the image path. Run each command separately. The base is expected to
   exit nonzero. [run.sh](run.sh) continues after a timeout, reports each
   exit status and returns failure if any process failed. Each case uses
   [vmrun.sh](../../../../vmrun.sh) with a fresh image copy and a 30-second limit.

   ```bash
   "$probe/run.sh" "$BASE_VM" "$IMAGE"
   "$probe/run.sh" "$PATCHED_VM" "$IMAGE"
   ```

3. Check the original same-thread join separately on both builds. Also
   compare [#1246 at d4d0ada119](https://github.com/pharo-project/pharo-vm/commit/d4d0ada119ed6d251b8af8087993aa74fda4d3f3)
   with and without the worker patch. On that pair repeat the worker tests
   and the existing detached and raw join checks. The raw join previously
   timed out on #1246. Run it last for each VM.

   ```bash
   # For each VM, set VM to its executable. Run binding only on the #1246 pair.
   "$probe/../run.sh" "$VM" "$IMAGE" binding
   "$probe/../run.sh" "$VM" "$IMAGE" raw-join
   ```

4. Record OS, architecture, image build, VM versions, exact changes, exit
   statuses, counts, skips and failures. Check that the worker cases print
   PASS with the counts below. A timeout before the first callback needs
   investigation. Report the same-thread result separately. Do not change
   or comment on the upstream PR.

## Windows comparison

Windows 11 x64, Pharo 15 build 399 (`84c4fee304`), VM
`v12.0.8-beta+58.bba6d0ed7`. We compiled the original and patched
`worker.c` as test plugins that supply the worker created by `TFWorker`.
The shipped VM handled dispatch, libffi, callback primitives and semaphores.
Both VM revisions above have the same worker source. These runs exercised
the worker change alone, with a 12-second external limit for each probe
and 20 seconds for SUnit. Mac results are pending.

| Case | Original worker | Direct signal |
|---|---|---|
| `join` using [the original C function](../join.c) | First join timed out after callback 1 | 20/20 |
| `nested` calls the worker again from an inline callback | 20/20 | 20/20 |
| `registration` waits for a signal from the Pharo caller | 5/5 in each order | 5/5 in each order |
| `stored` reuses one callback through an argument-free callout | First join timed out after callback 2 | 20 inline and 20 joined |
| [TFUFFICallbackTest](suite.st) | 17 passed, 1 skipped | 17 passed, 1 skipped |

The skipped test was `testCallbacksInOtherThread` on `TFSameThreadRunner`.
Neither suite run had failures, errors, expected failures or unexpected passes.

[The C fixture](worker.c) uses condition variables to force callback entry
before or after registration returns. [The image probe](worker.st) checks
thread identity, runs full GC and a delay per callback, and checks the next
worker and VM operations. Concurrent unrelated callbacks and worker shutdown
remain untested.
