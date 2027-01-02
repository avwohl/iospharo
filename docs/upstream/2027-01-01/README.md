# Pharo review for 1 January 2027

[Worker PR #1300](https://github.com/pharo-project/pharo-vm/pull/1300) · [Description](worker-pr.md) · [Seven posted replies](replies.md) · [PR descriptions](descriptions.md) · [Test results](results.md)

I submitted the worker PR and updated three existing branches. The [public tracker](https://www.awohl.com/pharo_bugs1/) links to all seven PRs below. The Monitor test for #20798 remains local.

The base commit identifies the source for each patch. The worker patch contains the full PR. The other patches contain only the changes from this review.

| PR | Base commit | Result |
|---|---|---|
| [VM #1300](https://github.com/pharo-project/pharo-vm/pull/1300) | `bba6d0ed7` | [Return foreign callbacks directly and lock the callback stack](vm-worker-callbacks.patch). Both changes passed together at `4e431f355`. Direct returns alone timed out in all 13 concurrent trials. |
| [VM #1246](https://github.com/pharo-project/pharo-vm/pull/1246) | `d4d0ada11` | Hold for a decision on the same-thread join. If the worker PR lands first, remove the duplicate stack changes from #1246 when you rebase. |
| [VM #1247](https://github.com/pharo-project/pharo-vm/pull/1247) | `51d72fbfc` | [Use seconds for the public linger option](vm-1247.patch). Revision `285d6c455` preserves the connection defaults. |
| [Pharo #20714](https://github.com/pharo-project/pharo/pull/20714) | `279e4ea6da` | [Check the setter for 65536, hexadecimal input and linger](pharo-20714.patch). Revision `58701c8d05` keeps the Windows pass requirement. |
| [Pharo #20797](https://github.com/pharo-project/pharo/pull/20797) | `3b0460c39c` | [Restart a stopped worker before reuse and test process termination](pharo-20797.patch) in `ebc4e76e28`. |
| [Pharo #20798](https://github.com/pharo-project/pharo/pull/20798) | `dcaa1cf693` | Hold the [new Monitor test](pharo-20798.patch) until the kernel fix lands. The test fails on this PR alone. It passes with the Monitor changes from [#18105](https://github.com/pharo-project/pharo/pull/18105). |
| [VM #1261](https://github.com/pharo-project/pharo-vm/pull/1261) | `11c314cd1` | The description now explains UDP port reuse on Linux. The code did not change. |

I checked conversation comments, reviews and inline threads on all seven open PRs by `avwohl` in `pharo-project`. The comments date from 30 December through 1 January. [Pharo #20569](https://github.com/pharo-project/pharo/pull/20569#issuecomment-8086018425) already has a reply. The [reply to Pablo on #1247](https://github.com/pharo-project/pharo-vm/pull/1247#issuecomment-7994841344) already links to the Pharo tests.
