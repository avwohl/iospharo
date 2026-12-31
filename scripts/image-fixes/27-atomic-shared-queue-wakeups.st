"AtomicSharedQueue can miss a wake-up or keep the queue locked.
A reader can use the signal for an item while another process holds the lock.
The reader then waits again. A writer can also add an item just before
another process resets the signals.

After each read, search or flush, wake a reader if an item remains.
Restore the queue link before the signal, even if a process stops during
the scan. A peek must never reset signals. The tests control the order
of the operations with process steps and semaphores.

These changes also update images that contain the November repair."

"Keep the queue protocol from Pharo PR #20906. Run the same tests on both versions."
(AtomicSharedQueue includesSelector: #signalMayHaveItems) ifFalse: [
fix value: #WaitfreeQueue value: #nextIfNone:
	value: [ :source | source includesSubstring: '[ (result := item object) == dummy' ]
	value:
'nextIfNone: aBlock
	"Return the next item. If the queue is empty or busy, return the value of aBlock."

	| item result |

	(item := dummy makeCircular) == dummy ifTrue: [ ^ aBlock value ].

	"Restore the link if the scan stops early. Remove the item and release the lock
	after the scan so cleanup cannot overwrite a later change to the queue."
	result := [
		| object |
		[ (object := item object) == dummy and: [ item isCircular not ] ] whileTrue: [
			item := item next ].
		object == dummy ifTrue: [ self signalNoMoreItems ].
		object ] ifCurtailed: [ dummy next: item ].

	result == dummy ifTrue: [
		dummy next: item.
		^ aBlock value ].

	item object: dummy.
	dummy next: item next.
	^ result'.

add value: #WaitfreeQueue value: #nextOrNilSuchThat:after: value: 'private - accessing'
	value:
'nextOrNilSuchThat: aBlock after: first
	"The caller holds the lock. The first item did not match."

	| previous item object |

	previous := first.
	[ previous isCircular ] whileFalse: [
		item := previous next.
		object := item object.
		object == dummy
			ifTrue: [
				item isCircular ifTrue: [ ^ nil ].
				previous next: item next ]
			ifFalse: [
				(aBlock value: object) ifTrue: [
					item object: dummy.
					previous next: item next.
					^ object ].
				previous := item ] ].
	^ nil'.

fix value: #WaitfreeQueue value: #nextOrNilSuchThat:
	value: [ :source | source includesSubstring: 'ifCurtailed:' ]
	value:
'nextOrNilSuchThat: aBlock
	"Remove the first match. Return nil if the queue is busy or no item matches.
	The block can make a non-local return."

	| first object |

	(first := dummy makeCircular) == dummy ifTrue: [ ^ nil ].
	^ [
		"Keep the last removed item until a writer links its successor."
		[ (object := first object) == dummy ] whileTrue: [
			first isCircular ifTrue: [
				self signalNoMoreItems.
				^ nil ].
			first := first next ].

		(aBlock value: object) ifTrue: [
			first object: dummy.
			first := first next.
			^ object ].
		self nextOrNilSuchThat: aBlock after: first ]
		ensure: [ dummy next: first ]'.

fix value: #WaitfreeQueue value: #flush:
	value: [ :source | source includesSubstring: 'ifCurtailed:' ]
	value:
'flush: aFlushBlock
	"Remove each item that the block receives, even if the block exits early."

	| item |

	(item := dummy makeCircular) == dummy ifTrue: [ ^ self ].
	[
		[ | object |
			object := item object.
			object == dummy ifFalse: [
				[ aFlushBlock value: object ] ensure: [ item object: dummy ] ].
			item isCircular ifTrue: [
				self signalNoMoreItems.
				^ self ].
			item := item next ] repeat ]
		ensure: [ dummy next: item ]'.

fix value: #WaitfreeQueue value: #flushAllSuchThat:
	value: [ :source | source includesSubstring: 'ifCurtailed:' ]
	value:
'flushAllSuchThat: aBlock
	"Remove all items that satisfy aBlock. Keep the other items in their original order."

	| item first |

	(first := dummy makeCircular) == dummy ifTrue: [ ^ self ].
	item := first.
	[
		[ | object |
			object := item object.
			(object ~~ dummy and: [ aBlock value: object ]) ifTrue: [
				item object: dummy ].
			item isCircular ifTrue: [ ^ self ].
			item := item next ] repeat ]
		ensure: [ dummy next: first ]'.

fix value: #WaitfreeQueue value: #peek
	value: [ :source | source includesSubstring: 'self signalNoMoreItems' ]
	value:
'peek
	"Return the first item without removal, or nil if the queue is empty or busy.
	Another reader can take the item before the next read. Only a reader with the lock can reset signals."

	| item result |

	item := dummy next.

	[ (result := item object) == dummy ] whileTrue: [
		item isCircular ifTrue: [ ^ nil ].
		item := item next.
	].

	^ result'.

add value: #AtomicSharedQueue value: #signalRemainingItems value: 'signaling'
	value:
'signalRemainingItems
	"A reader can use a signal while another process holds the queue lock.
	Wake a reader if an item remains after the operation."

	self isEmpty ifFalse: [ self signalAddedNewItem ]'.

[ :source |
	(AtomicSharedQueue includesSelector: #nextIfNone:)
		ifTrue: [
			fix value: #AtomicSharedQueue value: #nextIfNone:
				value: [ :old | old includesSubstring: 'self isEmpty ifFalse: [ self signalAddedNewItem ]' ]
				value: source ]
		ifFalse: [ add value: #AtomicSharedQueue value: #nextIfNone: value: 'accessing' value: source ]
] value:
'nextIfNone: aBlock
	"Wake another reader before the caller runs the fallback block. That block can wait."

	| failed result |

	failed := false.
	result := [ super nextIfNone: [ failed := true ] ]
		ensure: [ self signalRemainingItems ].
	failed ifTrue: [ ^ aBlock value ].
	^ result'.

add value: #AtomicSharedQueue value: #nextOrNilSuchThat: value: 'accessing'
	value:
'nextOrNilSuchThat: aBlock

	^ [ super nextOrNilSuchThat: aBlock ] ensure: [ self signalRemainingItems ]'.

add value: #AtomicSharedQueue value: #flush: value: 'accessing'
	value:
'flush: aFlushBlock

	^ [ super flush: aFlushBlock ] ensure: [ self signalRemainingItems ]'.

add value: #AtomicSharedQueue value: #flushAllSuchThat: value: 'accessing'
	value:
'flushAllSuchThat: aBlock

	^ [ super flushAllSuchThat: aBlock ] ensure: [ self signalRemainingItems ]'.

fix value: #AtomicSharedQueue value: #next
	value: [ :source | source includesSubstring: 'whileTrue: [ self waitForNewItems ]' ]
	value:
'next
	"Wait for an item if another reader holds the queue or the queue is empty."

	| result |

	[ | keepWaiting |
		keepWaiting := false.
		result := self nextIfNone: [ keepWaiting := true ].
		"A writer can add an item just before the reader resets the signals. Check the queue again before the wait."
		keepWaiting ] whileTrue: [ self isEmpty ifTrue: [ self waitForNewItems ] ].

	^ result'.
].

(Smalltalk globals includesKey: #AtomicSharedQueueTest) ifFalse: [
	(TestCase << #AtomicSharedQueueTest) package: 'Collections-Atomic-Tests'; install.
	Stdio stdout nextPutAll: 'ADDED AtomicSharedQueueTest'; lf; flush ].

add value: #AtomicSharedQueueTest value: #assertReaderGets:from:after: value: 'helper methods'
	value:
'assertReaderGets: expected from: queue after: aBlock
	"Run the reader until it waits. Only then let the other process release the queue."

	| done waiting result |

	result := nil.
	done := Semaphore new.
	waiting := [ result := queue next. done signal ] forkAt: Processor activePriority + 1.
	[
		self assert: waiting isWaiting.
		aBlock value.
		self deny: (done waitTimeoutMilliseconds: 2000).
		self assert: result equals: expected ]
		ensure: [ waiting terminate ]'.

add value: #AtomicSharedQueueTest value: #queueWithRemovedItem value: 'helper methods'
	value:
'queueWithRemovedItem

	| queue |

	queue := AtomicSharedQueue new.
	queue nextPut: 1.
	self assert: queue next equals: 1.
	^ queue'.

add value: #AtomicSharedQueueTest value: #step:until: value: 'helper methods'
	value:
'step: aProcess until: aBlock

	5000 timesRepeat: [
		aBlock value ifTrue: [ ^ self ].
		"At this point, terminateRealActive would stop the test runner."
		aProcess suspendedContext selector == #terminateRealActive ifTrue: [
			self fail: ''The process finished before it reached the expected state'' ].
		aProcess step ].
	self fail: ''The process did not reach the expected state'''.

add value: #AtomicSharedQueueTest value: #step:untilEntering: value: 'helper methods'
	value:
'step: aProcess untilEntering: aSelector

	self step: aProcess until: [ aProcess suspendedContext selector == aSelector ]'.

add value: #AtomicSharedQueueTest value: #testFlushDoesNotClearSignalForNewItem value: 'tests'
	value:
'testFlushDoesNotClearSignalForNewItem

	| queue reader flush result done |

	queue := AtomicSharedQueue new.
	result := nil.
	done := Semaphore new.
	reader := [ result := queue next. done signal ] newProcess.
	flush := [ queue flush ] newProcess priority: Processor activePriority + 1.
	[
		self step: reader untilEntering: #waitForNewItems.
		queue nextPut: 1.
		self step: flush untilEntering: #signalNoMoreItems.
		queue nextPut: 2.
		flush resume.
		reader resume.
		self deny: (done waitTimeoutMilliseconds: 2000).
		self assert: result equals: 2 ]
		ensure: [ flush terminate. reader terminate ]'.

add value: #AtomicSharedQueueTest value: #testNextOrNilAnswersTheItemAndNilWhenEmpty value: 'tests'
	value:
'testNextOrNilAnswersTheItemAndNilWhenEmpty
	"The nextIfNone: override must preserve the result of nextOrNil."

	| queue |

	queue := AtomicSharedQueue new.
	self assert: queue nextOrNil isNil.
	queue nextPut: 1; nextPut: 2.
	self assert: queue nextOrNil equals: 1.
	self assert: queue nextOrNil equals: 2.
	self assert: queue nextOrNil isNil'.

add value: #AtomicSharedQueueTest value: #testPeekDoesNotClearSignalForNewItem value: 'tests'
	value:
'testPeekDoesNotClearSignalForNewItem
	"Pause the reader before its wait. Let peek see an empty queue before the writer adds the item."

	| queue reader peeker result done |

	queue := AtomicSharedQueue new.
	result := nil.
	done := Semaphore new.
	reader := [ result := queue next. done signal ] newProcess.
	peeker := [ queue peek ] newProcess priority: Processor activePriority + 1.
	[
		self step: reader untilEntering: #waitForNewItems.
		self step: peeker untilEntering: #isCircular.
		self step: peeker untilEntering: #peek.
		queue nextPut: 1.
		peeker resume.
		reader resume.
		self deny: (done waitTimeoutMilliseconds: 2000).
		self assert: result equals: 1 ]
		ensure: [ peeker terminate. reader terminate ]'.

[ :source |
	((Smalltalk globals at: #AtomicSharedQueueTest) includesSelector: #testQueueIsFreeAfterReaderIsTerminatedInARead)
		ifTrue: [
			fix value: #AtomicSharedQueueTest value: #testQueueIsFreeAfterReaderIsTerminatedInARead
				value: [ :old | (old includesSubstring: 'steps := 0') or: [ old includesSubstring: 'self assert: queue dummy isCircular' ] ]
				value: source ]
		ifFalse: [ add value: #AtomicSharedQueueTest value: #testQueueIsFreeAfterReaderIsTerminatedInARead value: 'tests' value: source ]
] value:
'testQueueIsFreeAfterReaderIsTerminatedInARead
	"If a reader stops during the scan, the next reader must be able to read a new item."

	| queue reader |

	queue := self queueWithRemovedItem.
	reader := [ queue next ] newProcess.
	[
		self step: reader untilEntering: #signalNoMoreItems ]
		ensure: [ reader terminate ].
	self deny: queue dummy isCircular.
	queue nextPut: 2.
	self assert: queue nextOrNil equals: 2'.

[ :source |
	((Smalltalk globals at: #AtomicSharedQueueTest) includesSelector: #testReaderGetsItemThatCameWhileItResetTheSignals)
		ifTrue: [
			fix value: #AtomicSharedQueueTest value: #testReaderGetsItemThatCameWhileItResetTheSignals
				value: [ :old | old includesSubstring: 'steps := 0' ]
				value: source ]
		ifFalse: [ add value: #AtomicSharedQueueTest value: #testReaderGetsItemThatCameWhileItResetTheSignals value: 'tests' value: source ]
] value:
'testReaderGetsItemThatCameWhileItResetTheSignals
	"A writer adds an item just before the reader resets the signals."

	| queue reader result done |

	queue := self queueWithRemovedItem.
	result := nil.
	done := Semaphore new.
	reader := [ result := queue next. done signal ] newProcess.
	[
		self step: reader untilEntering: #signalNoMoreItems.
		queue nextPut: 2.
		reader resume.
		self deny: (done waitTimeoutMilliseconds: 2000).
		self assert: result equals: 2 ]
		ensure: [ reader terminate ]'.

[ :source |
	((Smalltalk globals at: #AtomicSharedQueueTest) includesSelector: #testSecondReaderGetsItemWhenFirstReaderHadTheLock)
		ifTrue: [
			fix value: #AtomicSharedQueueTest value: #testSecondReaderGetsItemWhenFirstReaderHadTheLock
				value: [ :old | old includesSubstring: 'steps := 0' ]
				value: source ]
		ifFalse: [ add value: #AtomicSharedQueueTest value: #testSecondReaderGetsItemWhenFirstReaderHadTheLock value: 'tests' value: source ]
] value:
'testSecondReaderGetsItemWhenFirstReaderHadTheLock

	| queue first result done |

	queue := AtomicSharedQueue new.
	queue nextPut: 1; nextPut: 2.
	result := nil.
	done := Semaphore new.
	first := [ result := queue next. done signal ] newProcess.
	[
		self step: first until: [ queue dummy isCircular ].
		self assertReaderGets: 2 from: queue after: [ first resume ].
		self deny: (done waitTimeoutMilliseconds: 2000).
		self assert: result equals: 1 ]
		ensure: [ first terminate ]'.

add value: #AtomicSharedQueueTest value: #testWaitingReaderGetsItemWhenFlushLeavesIt value: 'tests'
	value:
'testWaitingReaderGetsItemWhenFlushLeavesIt

	| queue gate flush |

	queue := AtomicSharedQueue new.
	queue nextPut: 1.
	gate := Semaphore new.
	flush := [ queue flushAllSuchThat: [ :each | gate wait. false ] ] forkAt: Processor activePriority + 1.
	[
		self assert: queue dummy isCircular.
		self assertReaderGets: 1 from: queue after: [ gate signal ] ]
		ensure: [ flush terminate ]'.

add value: #AtomicSharedQueueTest value: #testWaitingReaderGetsItemWhenOtherReaderFindsNothing value: 'tests'
	value:
'testWaitingReaderGetsItemWhenOtherReaderFindsNothing

	| queue other |

	queue := self queueWithRemovedItem.
	other := [ queue nextOrNil ] newProcess.
	[
		self assertReaderGets: 2 from: queue after: [
			self step: other untilEntering: #signalNoMoreItems.
			queue nextPut: 2.
			other resume ] ]
		ensure: [ other terminate ]'.

add value: #AtomicSharedQueueTest value: #testWaitingReaderGetsItemWhenOtherReaderIsTerminated value: 'tests'
	value:
'testWaitingReaderGetsItemWhenOtherReaderIsTerminated

	| queue other |

	queue := self queueWithRemovedItem.
	other := [ queue next ] newProcess.
	[
		self assertReaderGets: 2 from: queue after: [
			self step: other untilEntering: #signalNoMoreItems.
			queue nextPut: 2.
			other terminate ] ]
		ensure: [ other terminate ]'.

add value: #AtomicSharedQueueTest value: #testWaitingReaderGetsItemWhenSearchIsTerminatedDuringReset value: 'tests'
	value:
'testWaitingReaderGetsItemWhenSearchIsTerminatedDuringReset

	| queue search |

	queue := self queueWithRemovedItem.
	search := [ queue nextOrNilSuchThat: [ :each | false ] ] newProcess.
	[
		self assertReaderGets: 2 from: queue after: [
			self step: search untilEntering: #signalNoMoreItems.
			queue nextPut: 2.
			search terminate ] ]
		ensure: [ search terminate ]'.

add value: #AtomicSharedQueueTest value: #testWaitingReaderGetsItemWhenSearchMatchesNothing value: 'tests'
	value:
'testWaitingReaderGetsItemWhenSearchMatchesNothing

	| queue gate search |

	queue := AtomicSharedQueue new.
	queue nextPut: 1.
	gate := Semaphore new.
	search := [ queue nextOrNilSuchThat: [ :each | gate wait. false ] ] forkAt: Processor activePriority + 1.
	[
		self assert: queue dummy isCircular.
		self assertReaderGets: 1 from: queue after: [ gate signal ] ]
		ensure: [ search terminate ]'.

add value: #AtomicSharedQueueTest value: #testWaitingReaderGetsItemWhenSelectiveFlushStopsAfterPredicate value: 'tests'
	value:
'testWaitingReaderGetsItemWhenSelectiveFlushStopsAfterPredicate

	| queue flush |

	queue := AtomicSharedQueue new.
	queue nextPut: 1.
	flush := [ queue flushAllSuchThat: [ :each | false ] ] newProcess.
	[
		self step: flush untilEntering: #isCircular.
		self assert: queue dummy isCircular.
		self assertReaderGets: 1 from: queue after: [ flush terminate ] ]
		ensure: [ flush terminate ]'.

add value: #AtomicSharedQueueTest value: #testWaitingReaderGetsNextItemWhenFlushIsTerminated value: 'tests'
	value:
'testWaitingReaderGetsNextItemWhenFlushIsTerminated
	"The flush block received the first item. Only the second item must remain."

	| queue gate flush |

	queue := AtomicSharedQueue new.
	queue nextPut: 1; nextPut: 2.
	gate := Semaphore new.
	flush := [ queue flush: [ :each | gate wait ] ] forkAt: Processor activePriority + 1.
	[
		self assert: queue dummy isCircular.
		self assertReaderGets: 2 from: queue after: [ flush terminate ] ]
		ensure: [ flush terminate ]'.
