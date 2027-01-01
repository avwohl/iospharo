# A callback from a thread that C must join

[Smalltalk prototype](binding.st) · [Original join](join.c) · [Run the tests](REPRODUCE.md) · [Review of Pharo VM #1246](https://github.com/pharo-project/pharo-vm/pull/1246#discussion_r5107777043)

See the [worker return experiment and Mac verification](worker-return/README.md) for an alternative that uses one worker and no binding declaration.

**Earlier binding proposal.** If a native function can wait for a child thread that calls Pharo, declare that dependency in the Smalltalk method. Run the native call on a `TFWorker`. Register the callback with `TFSameThreadRunner`. Check both runners before the native call.

The [example method](binding.st#L8-L15) implements this check for one function, `callAndJoin`. The choice of method expresses the dependency. The prototype uses the existing TFFI test classes and the VM from [PR #1246](https://github.com/pharo-project/pharo-vm/commit/d4d0ada119ed6d251b8af8087993aa74fda4d3f3). It adds no general TFFI declaration or VM change.

## Why the two runners matter

| Native call | Callback runner | What happens when C joins its child |
|---|---|---|
| VM thread | VM thread | The VM waits for the child. The child waits for the VM to process the callback. |
| One worker | Same worker | The VM can process the callback, but it [queues the return](https://github.com/pharo-project/pharo-vm/blob/d4d0ada119ed6d251b8af8087993aa74fda4d3f3/src/ffi/worker/worker.c#L62-L79) behind the join. |
| Worker | VM thread | The VM can signal the child directly. The child exits and the worker completes the join. |

Without the check, either of the first two pairs can hang. The example raises an error for each pair before C starts.

**Limit.** The original call still hangs if it bypasses the check. A callback pointer cannot tell Pharo whether C will wait for the child. Existing clients would have to declare this dependency. A native function that must run on the VM thread cannot use this solution. The callback must also avoid any synchronous call to the worker that waits for it.

## Code and results

We tested the submitted VM at `d4d0ada119` on macOS arm64. Each callback in the join tests ran a full GC and waited for two milliseconds.

| Test | Pharo 14 build 830 | Pharo 15 build 393 |
|---|---|---|
| [Join on a worker](join.st) with the [original C function](join.c) | 20/20 | 20/20 |
| [Check the runners](binding.st) and [record thread identities in C](threadCheck.c) | 20/20 | 20/20 |
| Reject two incompatible pairs | 0 calls to C | 0 calls to C |
| [Register a callback](registration.st) with a [detached child](registration.c) | 5/5 in each order | 5/5 in each order |

For the last test, the callback waits for its Pharo caller to confirm registration. C returns without a join. Both operations use the VM runner. A 150 ms delay favors each order in turn. Check the log for the actual order.

On Pharo 15 build 393 we also ran [the same join](join.st) on the VM thread without the check. The [parent VM](https://github.com/pharo-project/pharo-vm/commit/0b4d5a5d8e817d5998b6944ed59fead8061ca383) completed all 20 calls. On the PR, the external time limit stopped the first call after 30 seconds.

## Run the tests

Use the [standalone instructions](REPRODUCE.md) for Linux or macOS. Use the three C files and the three Smalltalk files in this directory. You need a C compiler, GNU timeout and a VM with a disposable Pharo image. We tested the prototype on macOS only.

For a full iospharo checkout on macOS, [run.sh](run.sh) uses the [VM runner](../../../vmrun.sh). Set `VM` and `IMAGE` to absolute paths. Run the commands from the repository root. The last command reproduces the original hang.

```sh
probe=scripts/upstream-pr/probes/foreign-callback/run.sh
"$probe" "$VM" "$IMAGE"
"$probe" "$VM" "$IMAGE" raw-join
```
