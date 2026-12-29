"ProcessMonitorTestService can report a worker left running while the
 worker is terminating. A timer can preempt the worker and put it behind
 the monitor again. A single yield with no change in the count does not
 establish that a ready process is stuck. Give ready peers one more turn
 before checking for leaks. Never wait on a blocked or lower-priority
 worker, and keep the no-progress bound for a worker that loops."

fix value: #ProcessMonitorTestService value: #allowRunningProcessesToFinish
	value: [ :source | source includesSubstring: 'restProcesses size = runningProcesses size or:' ]
	value:
'allowRunningProcessesToFinish
	| running remaining |
	running := self runningProcesses.
	(running allSatisfy: [ :each | each priority = Processor activePriority ])
		ifFalse: [ ^ self ].
	[ running isNotEmpty ] whileTrue: [
		Processor yield.
		remaining := running reject: [ :each | each isTerminated ].
		remaining size = running size ifTrue: [
			(remaining anySatisfy: [ :each | (each respondsTo: #state) and: [ each state = #ready ] ])
				ifFalse: [ ^ self ].
			Processor yield.
			remaining := remaining reject: [ :each | each isTerminated ].
			remaining size = running size ifTrue: [ ^ self ] ].
		running := remaining ]'.
