# Changes to Pharo PR descriptions on 1 January 2027

## [VM #1247](https://github.com/pharo-project/pharo-vm/pull/1247)

### Problem

- The VM treats numeric strings longer than four characters as raw bytes. This affects `65536` and `'0x800'`.
- The OS expects `struct linger`. On macOS, the native `SO_LINGER` option uses ticks.

### How to reproduce

- Load the three socket tests from pharo-project/pharo#20714 into a copy of Pharo 15.
- Run `testReceiveBufferSizeWithMoreThanFourDigits`, `testReceiveBufferSizeWithHexadecimalValue` and `testLingerOption`.
- On macOS, check the same socket with native `getsockopt` and `SO_LINGER_SEC`. A Pharo round trip alone can miss a unit error.
- The [test archive](https://www.awohl.com/pharo_bugs1/archives/2027-01-01/pharo-project--pharo-vm.tar.gz) includes the native check in `checks/linger.c` and `checks/linger.st`.

### Fix

- Parse the complete numeric string. Pass the timeout in `struct linger`. Zero disables linger.
- Use `SO_LINGER_SEC` for set and get where available. Keep the public name `SO_LINGER`.

### Tested

- On macOS arm64 with Pharo 15 build 418, native reads gave 500 ticks and 5 seconds in three trials. The previous revision gave 5 ticks and 0 whole seconds.
- With the temporary test expectations removed, 79 network tests passed. One resolver test skipped.

## [Pharo #20714](https://github.com/pharo-project/pharo/pull/20714)

### Problem

- On the base VM, the setter returns `#(0 0)` for a request of 65536 bytes.
- On macOS, the setter returns `nil` for a linger timeout of five seconds.

### How to reproduce

- Run `TCPSocketTest` on the base VM and with the plugin from pharo-project/pharo-vm#1247.
- For the fixed plugin, remove the two `<expectedFailure>` pragmas and the `expectedFailures` override in a temporary image.

### Fix

- Check the parsed values for `65536` and `'0x800'`. The OS can adjust the actual buffer size.
- Check the setter and getter for five seconds and zero.
- Keep the Windows pass requirement. An integer round trip alone cannot establish the native timeout.
- Remove the temporary expectations when CI uses the fixed VM.

### Tested

- Pharo 15 build 418 on macOS arm64. On the base, 76 network tests passed and three failed as expected.
- With the revised plugin, all 79 tests that ran passed. Both runs skipped `NetNameResolverTest>>testLocalHostAddress`.
- The [previous Windows run](https://github.com/pharo-project/pharo/pull/20714#issuecomment-8247244564) covered `279e4ea6da`. The new assertions still need a Windows run.

## [Pharo #20797](https://github.com/pharo-project/pharo/pull/20797)

### Problem

- After a task error, the pool can lose a worker. A pool of one then stops.
- A worker can also return to the pool when its process terminates. Its next task can time out.

### How to reproduce

- Load the two new tests into a copy of Pharo 15.
- Run `TKTWorkerPoolTest>>testReturnWorkerAfterAHandledError` on the base.
- Run `testReturnWorkerAfterProcessTermination` on `3b0460c39c`. The next future times out.

### Fix

- Use `ensure:` to return the worker on exit. Call `ensureIsWorking` before the pool gives it another task.

### Tested

- Both tests passed with this change. All 112 TaskIt tests passed on Pharo 15 build 418, macOS arm64.
- Ten trials covered pool growth, shutdown with a blocked task and restart.

[Full TaskIt repair plan](https://www.awohl.com/smalltalk/taskit/) · Related PR #20798 limits each timeout to its own task.

## [Pharo #20798](https://github.com/pharo-project/pharo/pull/20798)

**On hold for the Monitor fix.** A timeout before entry can let a third process enter while the owner still holds the Monitor.

The local test `TKTTaskTimeoutTest>>testTimeoutDoesNotReleaseAMonitorHeldByAnotherProcess` fails on `dcaa1cf693`. With `Monitor>>critical:` and `Monitor>>enter` from #18105, all 114 TaskIt tests passed on macOS arm64. The test also checks that the worker can run its next task.

## [VM #1246](https://github.com/pharo-project/pharo-vm/pull/1246)

**On hold.** A same-thread call can hang if C joins a child that calls Pharo. The separate worker fix is in #1300.

## [VM #1261](https://github.com/pharo-project/pharo-vm/pull/1261)

On macOS, the second UDP bind fails when another socket owns the port. On the base VM, `Socket>>setPort:` can return normally even though the second socket did not get the port. On Linux, `SO_REUSEADDR` can let both UDP sockets bind to the same port. This PR reports a failed system call and leaves the reuse policy unchanged.
