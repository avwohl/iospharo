"TaskIt: the two tests of TKTNewProcessTaskRunnerTest read a queue before the
callbacks that fill the queue have run (2026-11-17).

Symptom: TKTNewProcessTaskRunnerTest>>testNewProcessTaskRunnerRunsInNewProcessEveryTime
failed once in one full sweep of our VM ('Got 9 instead of 10.'), and passed
in about 14 sweeps before, on both VMs.  The test begins with
skipOnPharoCITestingEnvironment and the comment 'this fails randomly on the
CI': the authors saw the failure and did not find the cause.

Cause: the test makes 10 futures with 'runner future: [ Processor
activeProcess identityHash ]' and gives each future the callback 'onSuccessDo:
[ :v | hashes nextPut: v ]'.  A callback is a task of the runner of the future
(TKTFuture>>scheduleCallbackTask:), and the runner is a TKTNewProcessTaskRunner:
a callback runs in a new process of its own, later than the process that
deployed the result.  The test waits with 'each waitForCompletion: 2 seconds',
and a future is complete when its result is installed, so the wait ends before
the callback of the last future has put its value in the queue.  The test then
reads the queue with 'hashes isEmpty whileFalse' and finds 9 items.  The
sibling test testNewProcessTaskRunnerRunsNeverInLocalProcess has the same
read: with a queue that is empty it passes with no assertion at all.  The
identity hash is not the cause: see the probe numbers below.

Repair: the test takes the value of each future ('synchronizeTimeout:', which
waits for the result and not for a callback), and the task answers the
process itself, not the hash of the process: a hash of 22 bits is not a name
of a process.  The first test checks that the 10 processes are 10 different
objects, and the second that none of them is the process of the test.  No
queue, no callback and no skipOnPharoCITestingEnvironment stay.

Pharo 15 build 257, five isolated runs of the first test on each VM.
Before the change, three ARM64 and two x86-64 runs found fewer than ten
processes. With the change, both tests passed all five runs on each
architecture and on stock Cog."

fix value: #TKTNewProcessTaskRunnerTest value: #testNewProcessTaskRunnerRunsInNewProcessEveryTime
	value: [ :source | (source includesSubstring: 'onSuccessDo:') and: [ source includesSubstring: 'hashes nextPut:' ] ]
	value:
'testNewProcessTaskRunnerRunsInNewProcessEveryTime
	"Each task runs in a new process: 10 tasks give 10 different processes.  The value of a future is the process of its task; the test does not use the callbacks of the futures (they run later, in processes of their own) and not the identity hash (22 bits)."

	| runner futures processes |
	runner := TKTNewProcessTaskRunner new.
	futures := (1 to: 10) collect: [ :i | runner future: [ Processor activeProcess ] ].
	processes := IdentitySet new.
	futures do: [ :each | processes add: (each synchronizeTimeout: 2 seconds) ].
	self assert: processes size equals: 10'.

fix value: #TKTNewProcessTaskRunnerTest value: #testNewProcessTaskRunnerRunsNeverInLocalProcess
	value: [ :source | (source includesSubstring: 'onSuccessDo:') and: [ source includesSubstring: 'hashes nextPut:' ] ]
	value:
'testNewProcessTaskRunnerRunsNeverInLocalProcess
	"No task runs in the process of the test.  The test reads the 10 values; the old form read a queue that the callbacks fill later, and passed with an empty queue."

	| runner futures |
	runner := TKTNewProcessTaskRunner new.
	futures := (1 to: 10) collect: [ :i | runner future: [ Processor activeProcess ] ].
	self assert: futures size equals: 10.
	futures do: [ :each |
		self deny: (each synchronizeTimeout: 2 seconds) == Processor activeProcess ]'.
