# Return foreign callbacks directly when a worker waits for its child

## Problem

- A C call on a `TFWorker` starts a thread, then joins it.
- The thread calls Pharo through the same worker. The callback return waits in the worker queue behind the join.
- Concurrent callbacks can also change the stack between the return check and the pop.

## How to reproduce

- Run the [worker tests](https://github.com/avwohl/iospharo/tree/30342d77/scripts/upstream-pr/probes/foreign-callback/worker-return) with Pharo 15 on `pharo-12`.
- `join` stops at callback 1. `stored` calls the same callback inline, then stops at callback 2.
- Run the [eight-thread check](https://www.awohl.com/pharo_bugs1/proposals/vm-11-cog-worker-callback-return.txt) from the [test archive](https://www.awohl.com/pharo_bugs1/archives/2027-01-01/pharo-project--pharo-vm.tar.gz). It joins all eight threads and checks each answer.

## Fix

- Signal the semaphore of a foreign caller directly. Inline callbacks still use the nested worker loop.
- Hold one lock while the VM adds an invocation to the stack and queue. Use the same lock to check and pop the top entry.
- Release the lock before the callback waits or returns.

## Tested

- macOS arm64, Pharo 15 build 418, full Cog builds from `bba6d0ed7`.
- `join` passed 20/20. `stored` passed 40/40. Each subsequent worker call also passed.
- With direct returns alone, all 13 concurrent runs timed out. With the lock, all 13 passed. Each run covered 50 batches of eight callbacks.
- Six FFI test classes gave the same results on both VMs. 123 tests passed and five skipped.

## Scope

The same-thread join in [#1246](https://github.com/pharo-project/pharo-vm/pull/1246) still needs a separate fix. A joined child still cannot call its blocked worker synchronously. The worker must stay alive until all callbacks return.
