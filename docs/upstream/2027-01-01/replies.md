# Replies to Pharo reviewers on 1 January 2027

## [VM #1246 · Gabriel](https://github.com/pharo-project/pharo-vm/pull/1246#pullrequestreview-6582635725) · [Posted reply](https://github.com/pharo-project/pharo-vm/pull/1246#issuecomment-8297264334)

Thanks, @Gabriel-Darbord. I reproduced the eight-thread hang on macOS arm64. With only the direct signal, all 13 runs timed out. With the stack lock, all 13 passed. Each run checked 50 batches of eight answers and a subsequent worker call after each batch.

I opened #1300 against `pharo-12` with both changes. The lock covers the push and queue insertion together. It also covers the check and pop on return. The single join passed 20/20 and the stored callback passed 40/40.

I will keep #1246 on hold for the same-thread join. Your shutdown tests also show why the worker lifetime matters. The proposed fix still requires the worker to stay alive until its callbacks return. I would track release during a callback and the detached callback crash separately.

## [VM #1247 · Stéphane](https://github.com/pharo-project/pharo-vm/pull/1247#issuecomment-8289832819) · [Posted reply](https://github.com/pharo-project/pharo-vm/pull/1247#issuecomment-8297264887)

Thanks, @Ducasse. I confirmed the unit error on the socket that Pharo set. Pharo read back 5, but native `getsockopt` reported 5 ticks and 0 whole seconds.

The revision in 285d6c455 uses `SO_LINGER_SEC` for both set and get where available. It keeps the Pharo name `SO_LINGER`. Three runs on macOS arm64 gave 500 ticks and 5 seconds. A value of zero disabled linger each time.

I also checked 10000 and 65536. The base setter returned `#(0 0)` for both. With the revised plugin, both the setter and the socket returned the requested sizes. I added a decimal test to pharo-project/pharo#20714.

## [Pharo #20714 · Stéphane](https://github.com/pharo-project/pharo/pull/20714#issuecomment-8289832366) and [Gabriel](https://github.com/pharo-project/pharo/pull/20714#pullrequestreview-6586711347) · [Posted reply](https://github.com/pharo-project/pharo/pull/20714#issuecomment-8297265451)

Thanks, @Ducasse and @Gabriel-Darbord. I got the same results on macOS arm64 with Pharo 15 build 418. For 65536, `setOption:value:` returned `#(0 0)` on the base and `#(0 65536)` with the plugin from pharo-project/pharo-vm#1247 in all three runs.

Commit 58701c8d05 adds the 65536 test and keeps a separate check for `'0x800'`. Both check the setter directly. The linger test now checks both setter results as well as both reads. The base setter returned `nil` for 5.

On Windows, the stock VM can read the same integer back from the two fields of `struct linger` even when the timeout field is zero. I clarified that limit in `expectedFailures` and kept the Windows pass requirement. I have not rerun the revised tests on Windows.

With the revised plugin and the temporary expectations removed, all 79 network tests that ran passed. One resolver test skipped. I checked the macOS units separately with native `getsockopt`.

## [Pharo #20797 · Gabriel](https://github.com/pharo-project/pharo/pull/20797#discussion_r5093011428) · [Posted reply](https://github.com/pharo-project/pharo/pull/20797#discussion_r5120301500)

Thanks, Gabriel. I reproduced the timeout in all three runs. In ebc4e76e28, I added `ensureIsWorking` to `getAvailableWorker` as you suggested. The next future returned 42 in all three runs.

The new test waits for the task to start, terminates its process, then checks the next future. It passed on the base, failed on `3b0460c39c` and passed with the revision. All 112 TaskIt tests passed with the revision. I also checked pool growth, shutdown with a blocked task and restart in ten trials.

## [Pharo #20798 · Timeout before Monitor entry](https://github.com/pharo-project/pharo/pull/20798#discussion_r5105779690) · [Posted reply](https://github.com/pharo-project/pharo/pull/20798#discussion_r5120301763)

Thanks, Gabriel. I reproduced the early entry in five of five trials. On the base, the owner kept the Monitor, but the worker stayed blocked. On this PR the worker recovered and a third process entered too soon.

I wrote a local test that checks both the next task and the third process. With `Monitor>>critical:` and `Monitor>>enter` from #18105, the worker recovered and the third process waited for the owner in all five trials. All 114 TaskIt tests passed with that combination.

I will keep this PR on hold until the kernel fix lands. Then I can rerun the test on the merged code. The draft adds only the TaskIt test.

## [Pharo #20798 · Timeout inside `monitor wait`](https://github.com/pharo-project/pharo/pull/20798#discussion_r5105779695) · [Posted reply](https://github.com/pharo-project/pharo/pull/20798#discussion_r5120302027)

I agree that the wait case belongs in the kernel. I checked it separately with another process inside the Monitor at timeout. The observer entered early in all five trials on this PR and in none with the two Monitor methods from #18105. That check does not cover delivery of a later signal to the next waiter.

## [VM #1261 · Gabriel](https://github.com/pharo-project/pharo-vm/pull/1261#pullrequestreview-6553421547) · [Posted reply](https://github.com/pharo-project/pharo-vm/pull/1261#issuecomment-8297268614)

Thanks, @Gabriel-Darbord. I would keep `SO_REUSEADDR` unchanged in this PR. When Linux accepts the second UDP bind, there is no error to report. I would discuss any change to the default separately.

On macOS arm64, the second socket did not get the port with reuse on or off. The base returned normally in both cases. With this PR, both raised `SocketError`. I clarified the platform difference in the description and kept the two tests that force an error.
