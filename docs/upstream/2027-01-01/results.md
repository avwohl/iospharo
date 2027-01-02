# Local checks on 1 January 2027

[Review index](README.md) · [Review procedure](../review-checklist.md)

I used macOS 27.3.1 arm64 and fresh copies of [Pharo 15 build 418](https://github.com/pharo-project/pharo/commit/ec166ad12f07984d61dfb31b90ac1dbbc8ede583). I ran each VM under `scripts/vmrun.sh` with an external time limit. The base was Cog `v12.0.8-beta+58.bba6d0ed7` with threaded FFI. I did not run Linux, Windows or upstream CI for these drafts.

## Worker callbacks

The comparison used full builds from `pharo-12` at `bba6d0ed7`. The proposal includes the stack lock and the direct return. It leaves `sameThread.c` unchanged. I used the [five-line patch](../../../scripts/upstream-pr/probes/foreign-callback/worker-return/worker-return.patch) as a separate control.

| Check | Base | Proposed VM |
|---|---|---|
| Worker joins one child | Timeout at callback 1 | 20/20 |
| Stored callback, alternating inline and joined calls | Timeout at callback 2 | 40/40 |
| Eight children at once, 50 batches per run | First run timed out | 13/13 runs passed, 5,200 answers and 650 subsequent calls |
| Child received its answer before the worker returned | 0/5 | 5/5 |
| Nested inline call | 20/20 | 20/20 |
| Callback before and after registration returns | 5/5 per order | 5/5 per order |
| Detached callback calls the worker | 20/20 | 20/20 |
| Two overlapping callbacks | 20/20 pairs | 20/20 pairs |
| Joined child calls the blocked worker synchronously | Timeout | Timeout |
| Same-thread runner joins one child | 20/20 answers, all callbacks off the VM thread | Same result |

I set a six-second limit for the concurrent test. With direct returns alone, all 13 runs timed out. The base and the proposed VM each had eight seconds for the blocked worker check. The separate VM from [#1246](https://github.com/pharo-project/pharo-vm/pull/1246) at `d4d0ada11` also timed out on the same-thread join. A correct result on a foreign thread does not establish interpreter safety.

On each VM, 123 tests passed and five skipped. No test failed or gave an error, expected failure or unexpected pass.

| SUnit class | Pass | Skip |
|---|---:|---:|
| `TFUFFICallbackTest` | 17 | 1 |
| `TFBasicTypeMarshallingInCallbacksTest` | 36 | 0 |
| `TFUFFIBasicTypeMarshallingInCallbacksTest` | 36 | 0 |
| `TFUFFIDerivedTypeMarshallingInCallbackTest` | 12 | 0 |
| `TFFunctionCallTest` | 14 | 2 |
| `TFCallbacksTest` | 8 | 2 |

SUnit skipped the same-thread case of `testCallbacksInOtherThread`. It also skipped both variants of `testCallingFunctionWithW64CallingConvention` and `testCallbackNotRespectingLIFOOrderFailsReturn`. I did not test release of a worker during a callback. [Gabriel reported the shutdown cases on Linux](https://github.com/pharo-project/pharo-vm/pull/1246#pullrequestreview-6582635725).

## Socket options

I built the two plugin versions on `bba6d0ed7` and replaced only SocketPlugin in separate copies of the base VM. The plugin sources on the original PR base and the current target matched. Each row gave the same results three times.

| Request | Base | #1247 at `51d72fbfc` | Revised #1247 |
|---|---|---|---|
| `SO_RCVBUF` with 2048 or 9999 | Requested size | Same | Same |
| `SO_RCVBUF` with 10000 or 65536 | Setter returned zero, socket reported 8388608 | Requested size | Requested size |
| `SO_RCVBUF` with `'0x800'` | Setter returned zero, socket reported 8388608 | 2048 | 2048 |
| `SO_LINGER` with 5, Pharo setter and getter | `nil`, `#(0 0)` | Both `#(0 5)` | Both `#(0 5)` |
| Native `getsockopt` on that socket | Disabled | 5 ticks, 0 whole seconds | 500 ticks, 5 seconds |
| `SO_LINGER` with 0 | Setter returned `nil`, option off | Disabled | Disabled |

I loaded the revised tests from #20714. On the base VM, 76 network tests passed and all three new cases failed as expected. With the two pragmas and the override absent, all 79 tests that ran passed on both versions of #1247. All runs skipped `NetNameResolverTest>>testLocalHostAddress`. The separate native check failed on the submitted plugin and passed on the revision.

For [#1261](https://github.com/pharo-project/pharo-vm/pull/1261), I compared the base and the plugin at `11c314cd1`. The base failed two tests. One bound a UDP socket twice. The other called `listen()` on a connected TCP socket. Both tests passed with the plugin.

With two UDP sockets, the second socket never got the occupied port on macOS. I ran three trials each with `SO_REUSEADDR` on and off. The base returned normally and the plugin raised `SocketError` each time. [Gabriel tested the Linux behavior](https://github.com/pharo-project/pharo-vm/pull/1261#pullrequestreview-6553421547).

## TaskIt

I loaded the changed methods and tests into separate copies of build 418. For #20798, the candidate includes the two production methods from [#18105 at `e0e7e221f4`](https://github.com/pharo-project/pharo/pull/18105/files). The local patch for #20798 contains only the new test.

| Check | Base | Current PR | Proposal |
|---|---|---|---|
| #20797, handled error in a pool of one | Next task timed out | Passed | Passed |
| #20797, worker terminates itself | 42 in 3/3 | Timeout in 3/3 | 42 in 3/3 |
| #20797, another process terminates the worker | Passed | Next task timed out | Passed |
| #20797, grow pool, stop with a blocked task, restart | 10/10 | 10/10 | 10/10 |
| #20798, error before worker reuse | Failed | Passed | Passed |
| #20798, timeout on a semaphore or mutex | Next task timed out | Both passed | Both passed |
| #20798, timeout before Monitor entry | Owner intact, worker blocked in 5/5 | Third process entered early in 5/5 | Owner intact and worker available in 5/5 |

The Monitor test checks the exception, the next worker task, the owner and a third process before and after release. I also tested cancellation inside the critical section and after release. Both versions of #20798 passed five trials per case. Inside `monitor wait`, the observer entered early in all five trials on #20798 and none with #18105. I did not test delivery of a later signal to another waiter.

| TaskIt-Tests selection | Passed | Failures | Errors |
|---|---:|---:|---:|
| Base with all six additional tests | 111/116 | 1 | 4 |
| #20797 revision alone | 112/112 | 0 | 0 |
| #20798 with #18105 | 114/114 | 0 | 0 |
| Both revisions with #18105 | 116/116 | 0 | 0 |

All three `MonitorTest` cases and all seven `MutexTest` cases passed in each configuration. No tests skipped or had expected failures or unexpected passes. `TKTMemoryLeakTest` and `TKTTestCase` contributed no tests. On the combined revision, the handled error, process termination, mutex and Monitor tests passed 20 times each.

## Repeat the native checks on macOS

Run these commands from the iospharo root. Use absolute paths to the VM executables and the clean image. Set `WORKER_VM` to the VM with the worker patch. Set `SOCKET_VM` to the VM with the revised plugin. Each command starts a fresh copy of the image.

```sh
checks=docs/upstream/2027-01-01/checks
scripts/upstream-pr/probes/foreign-callback/worker-return/run.sh "$WORKER_VM" "$IMAGE"
VMRUN_TIMEOUT=6 "$checks/run.sh" concurrent "$WORKER_VM" "$IMAGE"
"$checks/run.sh" linger "$SOCKET_VM" "$IMAGE"
```

The concurrent check starts eight threads together and verifies each result. The linger check uses the local port to find the socket. It reads both native options after Pharo sets the timeout.
