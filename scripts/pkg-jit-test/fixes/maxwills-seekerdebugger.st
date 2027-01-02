"The optional breakpoint package can be absent from the image."
fix value: #'SeekerCurrentStateInterface class' value: #getHaltingMethods
    value: [ :source | source includesSubstring: 'Breakpoint >> #breakInContext:node:' ]
    value: 'getHaltingMethods
    | methods |
    methods := { Halt class >> #once. Halt class >> #now.
        Object >> #halt. Object >> #haltOnce }.
    Smalltalk globals at: #Breakpoint ifPresent: [ :breakpoint |
        (breakpoint includesSelector: #breakInContext:node:) ifTrue: [
            ^ methods copyWith: (breakpoint >> #breakInContext:node:) ] ].
    ^ methods'.

"Read only the primitive entries in the pragma cache."
(Pragma respondsTo: #pragmaCache) ifTrue: [
    fix value: #SeekerCurrentStateInterface value: #initializePrimitivePragmas
        value: [ :source | source includesSubstring: 'Pragma all select:' ]
        value: 'initializePrimitivePragmas
    primitivePragmas := Set new.
    Pragma pragmaCache keys do: [ :selector |
        (selector beginsWith: #primitive:) ifTrue: [
            primitivePragmas addAll: (Pragma allNamed: selector) ] ]' ].

fix value: #'SeekerQueriesPresenter' value: #initializeTable
    value: [ :source | source includesSubstring: 'itemFilter: [ :row :str |' ]
    value: (((resolve value: #'SeekerQueriesPresenter') >> #initializeTable) sourceCode
        copyReplaceAll: 'itemFilter: [ :row :str |' with: 'searchMatching: [ :row :str |').

fix value: #'SkSelectiveExecutionRestorer class' value: #undoBlockForInstanceVariableAssignment:
    value: [ :source | source includesSubstring: 'anObject := csi context outerMostContext receiver.' ]
    value: (((resolve value: #'SkSelectiveExecutionRestorer class') >> #undoBlockForInstanceVariableAssignment:) sourceCode
        copyReplaceAll: 'anObject := csi context outerMostContext receiver.' with: 'anObject := csi context.
    [ anObject outerContext isNotNil ] whileTrue: [ anObject := anObject outerContext ].
    anObject := anObject receiver.').

"Refresh the stack without rebuilding debugger extensions. On Pharo 15
updateStep tries to create the same extension during initialization."
((StDebugger includesSelector: #updateStackFromSession:) and: [
    (StDebugger >> #updateStep) sendsSelector: #updateExtensionsFromSession: ]) ifTrue: [
    fix value: #SeekerDebuggerPresenter value: #setModelBeforeInitialization:
        value: [ :source | source includesSubstring: 'stDebugger updateStep.' ]
        value: ((SeekerDebuggerPresenter >> #setModelBeforeInitialization:) sourceCode
            copyReplaceAll: 'stDebugger updateStep.'
            with: 'stDebugger updateStackFromSession: stDebugger session.') ].

"Let SUnit report initialization errors in a headless image. Opening a
debugger on the same exception disables all later Seeker sessions."
fix value: #'SeekerSessionHelpers class' value: #doCriticalInitialization:
    value: [ :source | (source includesSubstring: 'emergencyPreventLoading ifTrue:')
        and: [ (source includesSubstring: 'isInteractive') not ] ]
    value: ((SeekerSessionHelpers class >> #doCriticalInitialization:) sourceCode
        copyReplaceAll: 'emergencyPreventLoading ifTrue:'
        with: 'Smalltalk isInteractive ifFalse: [ ^ block value ].
    emergencyPreventLoading ifTrue:').

fix value: #'SkSelectiveExecutionRestorer class' value: #undoBlockForOGTempVariableAssignmentInContext:variable:
    value: [ :source | source includesSubstring: 'aContext writeVariableNamed: aVariable name value: originalValue' ]
    value: (((resolve value: #'SkSelectiveExecutionRestorer class') >> #undoBlockForOGTempVariableAssignmentInContext:variable:) sourceCode
        copyReplaceAll: 'aContext writeVariableNamed: aVariable name value: originalValue' with: 'aVariable write: originalValue inContext: aContext').

"The inline parser replaced the splitter in Microdown."
(Smalltalk globals includesKey: #MicInlineParser) ifTrue: [
    SkBugMarkdownEscapeCharTest testSelectors do: [ :selector |
        | source |
        source := (SkBugMarkdownEscapeCharTest >> selector) sourceCode.
        fix value: #SkBugMarkdownEscapeCharTest value: selector
            value: [ :original | original includesSubstring: 'MicInlineSplitter' ]
            value: ((source copyReplaceAll: 'MicInlineSplitter' with: 'MicInlineParser')
                copyReplaceAll: 'pillarFrom:' with: 'parse:') ] ].

"The program timestamp counts executed steps. A restart must allow
timeTravelTo: 0 before the first step. Local bytecode indices start at 1."

fix value: #'SeekerExecutor' value: #initialize
    value: [ :source | source includesSubstring: 'programTimestamp := 1.' ]
    value: (((resolve value: #'SeekerExecutor') >> #initialize) sourceCode
        copyReplaceAll: 'programTimestamp := 1.' with: 'programTimestamp := 0.').

fix value: #'SeekerExecutor' value: #restart
    value: [ :source | source includesSubstring: 'programTimestamp := 1.' ]
    value: (((resolve value: #'SeekerExecutor') >> #restart) sourceCode
        copyReplaceAll: 'programTimestamp := 1.' with: 'programTimestamp := 0.').

fix value: #'QueriesExamplesTests' value: #test3AmIInARecursiveCall
    value: [ :source | source includesSubstring: 'MicInlineSplitter new.' ]
    value: (((resolve value: #'QueriesExamplesTests') >> #test3AmIInARecursiveCall) sourceCode
        copyReplaceAll: 'MicInlineSplitter new.' with: 'MicInlineParser new.').

fix value: #'QueriesExamplesTests' value: #test3AmIInARecursiveCall
    value: [ :source | source includesSubstring: 'micSplitter pillarFrom:' ]
    value: (((resolve value: #'QueriesExamplesTests') >> #test3AmIInARecursiveCall) sourceCode
        copyReplaceAll: 'micSplitter pillarFrom:' with: 'micSplitter parse:').

fix value: #'TtdValidationMultiHelperTest' value: #testValidation
    value: [ :source | source includesSubstring: ' traceCr' ]
    value: (((resolve value: #'TtdValidationMultiHelperTest') >> #testValidation) sourceCode
        copyReplaceAll: ' traceCr' with: ' traceNewLine').

"Use the executor stop condition once all threads have finished.
Keep the same limit of one million steps for each repetition."

fix value: #'TtdValidationMultiHelperTest' value: #testValidation
    value: [ :source | source includesSubstring: 'maxStep timesRepeat: [ executor step ].' ]
    value: (((resolve value: #'TtdValidationMultiHelperTest') >> #testValidation) sourceCode
        copyReplaceAll: 'maxStep timesRepeat: [ executor step ].' with: 'executor stepUntil: [ executor programTimestamp >= maxStep ].').

"A context can finish between the two reads of the program counter.
Compare the value that passed the nil check."

fix value: #'SkTracedInstructionTraceTimeReference' value: #referencesTheLocalPastOrPresent:
    value: [ :source | (source includesSubstring: 'context pc ifNil:') and: [
        source includesSubstring: '^ context pc >= tracedInstructionPC pc' ] ]
    value: 'referencesTheLocalPastOrPresent: tracer
    | context pc |
    context := tracer currentContext.
    pc := context pc.
    pc ifNil: [ ^ false ].
    ^ pc >= tracedInstructionPC pc and: [
        context matchesTracedContextPC: tracedInstructionPC tracedContextPC ]'.

"Build the raw inspector with its owning presenter on Pharo 15."
(Smalltalk globals includesKey: #StRawInspectionPresenter) ifTrue: [
    #((SeekerDebuggerPresenter initializeEvaluatorPresenters)
      (EvaluatorDebuggerPresenter initializePresenters)) do: [ :pair |
        Smalltalk globals at: pair first ifPresent: [ :class |
            (class includesSelector: pair second) ifTrue: [
                fix value: pair first value: pair second
                    value: [ :source | source includesSubstring: 'nil inspectionRaw' ]
                    value: ((class >> pair second) sourceCode
                        copyReplaceAll: 'nil inspectionRaw'
                        with: 'self instantiate: StRawInspectionPresenter on: nil') ] ] ] ].

"Seeker copied the Spec table adapter. Use the current model bindings
when Spec no longer has the old filter event. Keep the Seeker widget."
(SpTablePresenter canUnderstand: #whenItemFilterBlockChangedDo:) ifFalse: [
    fix value: #SkSpMorphicSeekerTableAdapter value: #addModelTo:
        value: [ :source | source includesSubstring: 'whenItemFilterBlockChangedDo:' ]
        value: (SpMorphicTableAdapter >> #addModelTo:) sourceCode ].

"The current list adapter installs the keyboard bindings."
(SkSpMorphicSeekerTableAdapter canUnderstand: #addContextMenuKeyBindings:) ifFalse: [
    fix value: #SkSpMorphicSeekerTableAdapter value: #addKeyBindingsTo:
        value: [ :source | source includesSubstring: 'self addContextMenuKeyBindings:' ]
        value: 'addKeyBindingsTo: aWidget
    super addKeyBindingsTo: aWidget' ].

"The graph project moved the same eight nodes and eleven edges to
an instance fixture. Build the graph as AIHitsTest does."
((Smalltalk globals includesKey: #AIGraphFixture) not and: [
    Smalltalk globals includesKey: #AICyclicNonWeightedComplexFixture ]) ifTrue: [
    #(testReversal1 testSoftEqual3) do: [ :selector |
        fix value: #SeekerMiscTest value: selector
            value: [ :source | source includesSubstring: 'AIGraphFixture complexCycleGraph: hits.' ]
            value: ((SeekerMiscTest >> selector) sourceCode
                copyReplaceAll: 'AIGraphFixture complexCycleGraph: hits.'
                with: '[ | graph |
                graph := AICyclicNonWeightedComplexFixture new complexCycleGraph.
                hits nodes: graph nodes.
                hits edges: graph edges from: #first to: #second ] value.') ] ].

"The executor starts one worker per step. Do not read a context
while its worker changes it. Give the worker a turn if it is busy."
fix value: #SeekerExecutorLegacy value: #canStepExecutions
    value: [ :source | source includesSubstring: 'executionsAndLocksDictionary keysDo:' ]
    value: 'canStepExecutions
    executionsAndLocksDictionary keysAndValuesDo: [ :execution :lock |
        lock isSignaled ifFalse: [ ^ true ].
        execution tracer stepper cantStep ifFalse: [ ^ true ] ].
    ^ false'.

fix value: #SeekerExecutorLegacy value: #stepExecution:
    value: [ :source | source includesSubstring: 'sem isSignaled ifFalse:' ]
    value: 'stepExecution: anExecution
    | sem |
    sem := executionsAndLocksDictionary at: anExecution.
    sem isSignaled ifFalse: [ Processor yield. ^ self ].
    anExecution tracer stepper cantStep ifTrue: [ ^ self ].
    (sem wait: (Duration milliSeconds: 5000)) ifTrue: [
        abortFlag := true.
        SeekerMetaDebugHelper log: ''step timeout reached''.
        ^ self ].
    [ [ anExecution tracer stepBytecode ] ensure: [ sem signal ] ] fork'.

"A deep copy can change the capacity and order of the hash table.
Compare the associations. Separate the visited objects for sibling
values so that a repeated value cannot mask a change in another key."
fix value: #Dictionary value: #softEqualTo:withCache:
    value: [ :source | source includesSubstring: 'super softEqualTo: aDictionary withCache: objs' ]
    value: 'softEqualTo: aDictionary withCache: objs
    self == aDictionary ifTrue: [ ^ true ].
    self class == aDictionary class ifFalse: [ ^ false ].
    self size = aDictionary size ifFalse: [ ^ false ].
    (objs includes: self) ifTrue: [ ^ true ].
    objs add: self.
    self keysAndValuesDo: [ :key :value |
        | other |
        other := aDictionary at: key ifAbsent: [ ^ false ].
        (value softEqualTo: other withCache: objs copy) ifFalse: [ ^ false ] ].
    ^ true'.

add value: #SeekerMiscTest value: #testSoftDictionaryContents value: 'tests'
    value: 'testSoftDictionaryContents
    | a b |
    a := Dictionary new: 2.
    b := Dictionary new: 64.
    a at: #one put: 1; at: #two put: 1.
    b at: #two put: 1; at: #one put: 1.
    self assert: (a softEqualTo: b).
    b at: #two put: 2.
    self deny: (a softEqualTo: b).
    b removeKey: #two; at: #other put: 1.
    self deny: (a softEqualTo: b).
    a at: #one put: a.
    b removeKey: #other; at: #two put: 1; at: #one put: b.
    self assert: (a softEqualTo: b)'.

"Only choose an execution that can take a step. If all workers are
busy, wait for one to finish. Use the same five second limit as the
executor. Report a stalled worker instead of spinning indefinitely."
fix value: #SeekerExecutorLegacy value: #pickAnExecution
    value: [ :source | source includesSubstring: 'executions := executionsAndLocksDictionary keys.' ]
    value: 'pickAnExecution
    | ready started pending |
    started := Time millisecondClockValue.
    [
        pending := false.
        ready := OrderedCollection new.
        executionsAndLocksDictionary keysAndValuesDo: [ :execution :lock |
            lock isSignaled
                ifTrue: [ execution tracer stepper cantStep ifFalse: [ ready add: execution ] ]
                ifFalse: [ pending := true ] ].
        ready isNotEmpty ifTrue: [
            ^ ready at: (random nextIntegerBetween: 1 and: ready size) ].
        pending ifFalse: [ ^ nil ].
        (Time millisecondsSince: started) >= 5000 ifTrue: [
            self error: ''No Seeker worker completed a step in five seconds'' ].
        1 milliSecond wait
    ] repeat'.

fix value: #SeekerExecutorLegacy value: #scheduleAndExecuteAnInstruction
    value: [ :source | source includesSubstring: 'scheduledExecution := self pickAnExecution.' ]
    value: ((SeekerExecutorLegacy >> #scheduleAndExecuteAnInstruction) sourceCode
        copyReplaceAll: 'scheduledExecution := self pickAnExecution.'
        with: 'scheduledExecution := self pickAnExecution.
    scheduledExecution ifNil: [ ^ self ].').

"Keep the debugger demonstrations available under example selectors.
SUnit checks the values at the breakpoints and the expected exceptions."

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testMultiThreadExecutionReverse
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testMultiThreadExecutionReverse

	| procA ecu sharedObject objB ecuProc1 programState1 sem time0 |

	sem := Semaphore new.
	objB := ECUTestObject new.
	objB a: 0.
	sharedObject := nil.
	procA := [
	         | objA |
	         objA := sharedObject.
	         objA a: objA a + 1.
	         objB a: 1.
	         sem signal.
	         Processor activeProcess suspend ] newProcess.
	ecu := SeekerExecutor newFor:
		       { (SeekerDebugger headlessDebugBlock: [
			        sharedObject := ECUTestObject new.
			        sharedObject a: 0.
			        sharedObject a: sharedObject a + 1.
			        sharedObject a: sharedObject a + 1 ]) }.
	ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
	programState1 := (ecu tcus at: 1) tracer currentState.

	[
	self assert: objB a equals: 0.
	ecu stepUntil: [ sharedObject isNotNil ].
	ecu stepUntil: [ sharedObject a = 0 ].
	self assert: sharedObject a equals: 0.
	time0 := ecu programTimestamp.
	procA resume.
	sem wait.
	self
		assert: (procA suspendedContext readVariableNamed: #objA) a
		equals: 1.
	self assert: sharedObject a equals: 1.
	self assert: ecu programTimestamp equals: time0.
	ecu stepUntil: [ false ].
	self deny: ecu programTimestamp equals: time0.
	self assert: sharedObject a equals: 3.
	ecu timeTravelTo: time0.
	self assert: ecu programTimestamp equals: time0.
	self assert: sharedObject a equals: 0.
	self
		assert: (procA suspendedContext readVariableNamed: #objA) a
		equals: 0.
	self
		assert: (procA suspendedContext readVariableNamed: #objB) a
		equals: 1 ] ensure: [
		ecu resume.
		procA resume ]'.

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testSemaphore
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testSemaphore

	| ecu sharedObject ecuProc1 programState1 sem time0 |

	sem := Semaphore new.
	sharedObject := nil.
	ecu := SeekerExecutor newFor:
		       { (SeekerDebugger headlessDebugBlock: [
			        sharedObject := ECUTestObject new.
                    sharedObject a: 0.
                    sem wait.
                    sharedObject a: 1.
                    sem wait.
                    sharedObject a: 2 ]) }.

	ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
	programState1 := (ecu tcus at: 1) tracer currentState.

	[
	ecu stepUntil: [ sharedObject isNotNil ].
	ecu stepUntil: [ sharedObject a = 0 ].
	self assert: sharedObject a equals: 0.
	1 to: 100 do: [ :k | ecu step ].
	time0 := ecu programTimestamp.
	sem signal.
	self assert: sharedObject a equals: 0.
	ecu stepUntil: [ sharedObject a = 1 ].
	self assert: sharedObject a equals: 1.
	sem signal.
	ecu stepUntil: [ false ].
	self assert: sharedObject a equals: 2 ] ensure: [ ecu resume ]'.

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testSemaphoreSignaledFromMonitored
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testSemaphoreSignaledFromMonitored

	| procA ecu sharedObject objB ecuProc1 programState1 semA semB time0 testSem |

	testSem := Semaphore new.
	semA := Semaphore new.
	semB := Semaphore new.
	sharedObject := nil.
	ecu := SeekerExecutor newFor: {
			       (SeekerDebugger headlessDebugBlock: [
				        semA wait.
				        sharedObject a: 0.
				        sharedObject a: sharedObject a + 1.
				        semB signal.
				        semA wait.
				        sharedObject a: sharedObject a + 1 ]).
			       (SeekerDebugger headlessDebugBlock: [
				        sharedObject := ECUTestObject new.
				        sharedObject b: 0.
				        semA signal.
				        semB wait.
				        sharedObject b: sharedObject b + 1.
				        semA signal ]) }.

	ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
	programState1 := (ecu tcus at: 1) tracer currentState.

	[
	ecu stepUntil: [ sharedObject isNotNil ].
	ecu stepUntil: [ sharedObject b = 0 ].
	self assert: sharedObject b equals: 0.
	ecu stepUntil: [ sharedObject a = 0 ].
	self assert: sharedObject a equals: 0.

	ecu stepUntil: [ sharedObject b = 1 ].
	self assert: sharedObject a equals: 1.
	self assert: sharedObject b equals: 1.
	ecu stepUntil: [ false ].
	self assert: sharedObject b equals: 1.
	self assert: sharedObject a equals: 2 ] ensure: [ ecu resume ]'.

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testSemaphoreSignaledFromMonitoredDoesntBlock
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testSemaphoreSignaledFromMonitoredDoesntBlock

	"Takes around 10 secs"

	| ecu sharedObject ecuProc1 programState1 semA |

	semA := Semaphore new.
	sharedObject := sharedObject := ECUTestObject new.
	ecu := SeekerExecutor newFor: {
			       (SeekerDebugger headlessDebugBlock: [
				        semA wait.
				        sharedObject a: 0.
				        sharedObject a: sharedObject a + 1 ]).
			       (SeekerDebugger headlessDebugBlock: [
				        sharedObject b: 0.
				        semA signal ]) }.

	ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
	programState1 := (ecu tcus at: 1) tracer currentState.

	[ ecu stepUntil: [ false ]. self assert: sharedObject a equals: 1 ] ensure: [ ecu resume ]'.

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testSemaphoreSignaledFromMonitoredHaveExpectedValues
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testSemaphoreSignaledFromMonitoredHaveExpectedValues

	"slow tests. around 5 to 10 secs"

	| ecu sharedObject ecuProc1 programState1 semA |

	semA := Semaphore new.
	sharedObject := sharedObject := ECUTestObject new.
	ecu := SeekerExecutor newFor: {
			       (SeekerDebugger headlessDebugBlock: [
				        semA wait.
				        sharedObject a: 0.
				        sharedObject a: sharedObject b ]).
			       (SeekerDebugger headlessDebugBlock: [
				        sharedObject b: 0.
				        sharedObject b: 1.
				        semA signal ]) }.

	ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
	programState1 := (ecu tcus at: 1) tracer currentState.

	[
	ecu stepUntil: [ (ecu isBlocked: ecu tcus first) ].

	ecu stepUntil: [ sharedObject b = 1 ].
	self assert: sharedObject a isNil.
	ecu stepUntil: [ false ].
	self assert: sharedObject a equals: 1.
	self assert: sharedObject b equals: 1 ] ensure: [ ecu resume ]'.

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testSemaphoreSignaledFromUnmonitored
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testSemaphoreSignaledFromUnmonitored

	| ecu sharedObject ecuProc1 programState1 sem time0 |

	1 to: 20 do: [ :i |
		sem := Semaphore new.
		sharedObject := nil.
		ecu := SeekerExecutor newFor:
			       { (SeekerDebugger headlessDebugBlock: [
				        sharedObject := ECUTestObject new.
				        sharedObject a: 0.
				        sem wait.
                    sharedObject a: sharedObject a + 1.
				        sem wait.
				        sharedObject a: sharedObject a + 1 ]) }.

		ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
		programState1 := (ecu tcus at: 1) tracer currentState.

		[
		ecu stepUntil: [ sharedObject isNotNil ].
		ecu stepUntil: [ sharedObject a = 0 ].
		self assert: sharedObject a equals: 0.
		1 to: 100 do: [ :k | ecu step ].
		time0 := ecu programTimestamp.
		sem signal.
		self assert: sharedObject a equals: 0.
		ecu stepUntil: [ sharedObject a = 1 ].
		self assert: sharedObject a equals: 1.
		sem signal.
		ecu stepUntil: [ false ].
		self assert: sharedObject a equals: 2 ] ensure: [ ecu resume ] ]'.

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testSemaphores
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testSemaphores

	"Takes around 10 secs"

	| ecu sharedObject ecuProc1 programState1 semA |

	semA := Semaphore new.
	sharedObject := sharedObject := ECUTestObject new.
	ecu := SeekerExecutor newFor:
		       { (SeekerDebugger headlessDebugBlock: [ semA wait ]) }.

	ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
	programState1 := (ecu tcus at: 1) tracer currentState.

	[ 1 to: 10 do: [ :s | ecu step ]. self deny: ecuProc1 isTerminated ] ensure: [ semA signal. ecu resume ]'.

fix value: #'ExecutionControlUnitSemaphorBasedTest' value: #testSemaphores1
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testSemaphores1

	"Takes around 10 secs"

	| ecu sharedObject ecuProc1 programState1 semA |

	semA := Semaphore new.
	sharedObject := sharedObject := ECUTestObject new.
	ecu := SeekerExecutor newFor:
		       { (SeekerDebugger headlessDebugBlock: [ semA wait ]) }.

	ecuProc1 := (ecu tcus at: 1) tracer debuggedProcess.
	programState1 := (ecu tcus at: 1) tracer currentState.

	[
	ecu stepUntil: [ (ecu isBlocked: ecu tcus first) ].
	self assert: (ecu isBlocked: ecu tcus first).
	semA signal ] ensure: [ ecu resume ]'.

add value: #'Context' value: #writeVariableNamed:value: value: 'accessing' value:
'writeVariableNamed: aName value: aValue
    ^ (self lookupVar: aName) write: aValue inContext: self'.

fix value: #'RecursionExamples' value: #directForwardConcatenation:separator:
    value: [ :source | source includesSubstring: 'aString , '' ''' ]
    value: 'directForwardConcatenation: parts separator: separator
    parts ifEmpty: [ ^ '''' ].
    parts size = 1 ifTrue: [ ^ parts first ].
    ^ parts first , separator , (self directForwardConcatenation: parts allButFirst separator: separator)'.

fix value: #'QueriesExamplesTests' value: #directForwardConcatenation:separator:
    value: [ :source | source includesSubstring: 'aString , '' ''' ]
    value: 'directForwardConcatenation: parts separator: separator
    parts ifEmpty: [ ^ '''' ].
    parts size = 1 ifTrue: [ ^ parts first ].
    ^ parts first , separator , (self directForwardConcatenation: parts allButFirst separator: separator)'.

(GeneralSeekerTests includesSelector: #testExceptionScenario) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleExceptionScenario value: 'examples'
        value: ('exampleExceptionScenario' , ((GeneralSeekerTests >> #testExceptionScenario) sourceCode allButFirst: #testExceptionScenario size)) ].

fix value: #'GeneralSeekerTests' value: #testExceptionScenario
    value: [ :source | source includesSubstring: 'self assert: true' ]
    value: 'testExceptionScenario
    self should: [ self exampleExceptionScenario ] raise: ZeroDivide'.

(GeneralSeekerTests includesSelector: #testExceptionStepCount) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleExceptionStepCount value: 'examples'
        value: ('exampleExceptionStepCount' , ((GeneralSeekerTests >> #testExceptionStepCount) sourceCode allButFirst: #testExceptionStepCount size)) ].

fix value: #'GeneralSeekerTests' value: #testExceptionStepCount
    value: [ :source | source includesSubstring: 'self assert: true' ]
    value: 'testExceptionStepCount
    self should: [ self exampleExceptionStepCount ] raise: ZeroDivide'.

(GeneralSeekerTests includesSelector: #testFindInStack) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleFindInStack value: 'examples'
        value: ('exampleFindInStack' , ((GeneralSeekerTests >> #testFindInStack) sourceCode allButFirst: #testFindInStack size)) ].

fix value: #'GeneralSeekerTests' value: #testFindInStack
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testFindInStack
    | context |
    context := [ SkContextHelpers findContextInStack: [ :frame |
        frame isBlockContext not and: [ frame selector = #testFindInStack ] ]
        startingContext: thisContext ] value.
    self assert: context identicalTo: thisContext'.

(GeneralSeekerTests includesSelector: #testFindTestContextInStack) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleFindTestContextInStack value: 'examples'
        value: ('exampleFindTestContextInStack' , ((GeneralSeekerTests >> #testFindTestContextInStack) sourceCode allButFirst: #testFindTestContextInStack size)) ].

fix value: #'GeneralSeekerTests' value: #testFindTestContextInStack
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testFindTestContextInStack
    | context |
    context := [ SkContextHelpers findContextInStack: [ :frame |
        frame receiver == self and: [ frame isBlockContext not and: [ frame selector = self selector ] ] ]
        startingContext: thisContext ] value.
    self assert: context identicalTo: thisContext'.

(GeneralSeekerTests includesSelector: #testCreateIndexlessStepDescriptorForConditionInStack) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleCreateIndexlessStepDescriptorForConditionInStack value: 'examples'
        value: ('exampleCreateIndexlessStepDescriptorForConditionInStack' , ((GeneralSeekerTests >> #testCreateIndexlessStepDescriptorForConditionInStack) sourceCode allButFirst: #testCreateIndexlessStepDescriptorForConditionInStack size)) ].

fix value: #'GeneralSeekerTests' value: #testCreateIndexlessStepDescriptorForConditionInStack
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testCreateIndexlessStepDescriptorForConditionInStack
    | node |
    node := SkContextHelpers currentNodeOf: thisContext isTopContext: true.
    self assert: node methodNode selector equals: self selector'.

(GeneralSeekerTests includesSelector: #testVariableChange) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleVariableChange value: 'examples'
        value: ('exampleVariableChange' , ((GeneralSeekerTests >> #testVariableChange) sourceCode allButFirst: #testVariableChange size)) ].

fix value: #'GeneralSeekerTests' value: #testVariableChange
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testVariableChange
	| aCol aNumber |
	aNumber := -1.
	aNumber := 0.
	aCol := OrderedCollection new.
	aCol add: 1.
	aCol add: 1.
	aNumber := aCol size.
	aCol := OrderedCollection new.
	aCol add: 1.
	aCol add: 1.
	aNumber := aCol size.
    self assert: aNumber equals: 2'.

(GeneralSeekerTests includesSelector: #testVariableTracking) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleVariableTracking value: 'examples'
        value: ('exampleVariableTracking' , ((GeneralSeekerTests >> #testVariableTracking) sourceCode allButFirst: #testVariableTracking size)) ].

fix value: #'GeneralSeekerTests' value: #testVariableTracking
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testVariableTracking
	| aCol aNumber |
	aNumber := -1.
	aNumber := 0.
	aCol := OrderedCollection new.
	aCol add: 1.
	aCol add: 1.
	aNumber := aCol size.
	aCol := OrderedCollection new.
	aCol add: 1.
	aCol add: 1.
	self assert: aNumber equals: 2.
	aNumber := aCol size.
    self assert: aNumber equals: 2'.

(GeneralSeekerTests includesSelector: #testVariableOfObject) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleVariableOfObject value: 'examples'
        value: ('exampleVariableOfObject' , ((GeneralSeekerTests >> #testVariableOfObject) sourceCode allButFirst: #testVariableOfObject size)) ].

fix value: #'GeneralSeekerTests' value: #testVariableOfObject
    value: [ :source | source includesSubstring: 'self assert: person name equals: ''unnamed''' ]
    value: 'testVariableOfObject
	| dog person |
	dog := SkDog new.
	person := SkPerson new.
	dog name: ''dogname''.
	person name: ''person name''.
	dog name: ''renamed dog''.
	person name: ''renamed person''.
    self assert: person name equals: ''renamed person''.
    self assert: dog name equals: ''renamed dog'''.

(GeneralSeekerTests includesSelector: #testMarkers) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleMarkers value: 'examples'
        value: ('exampleMarkers' , ((GeneralSeekerTests >> #testMarkers) sourceCode allButFirst: #testMarkers size)) ].

fix value: #'GeneralSeekerTests' value: #testMarkers
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testMarkers
	| aCol aNumber aMarkerBlock |
	aMarkerBlock := [ SeekerSessionHelpers marker: ''Should be the fourth'' ].
	aCol := OrderedCollection new.
	aNumber := 0.
	SeekerSessionHelpers marker.
	SeekerGlobals instance auxiliaryTempStorage1: 1.
	aNumber := aNumber + 10.
	SeekerGlobals instance auxiliaryTempStorage1: 2.
	SeekerSessionHelpers marker.
	aNumber := aNumber + 10.
	SeekerGlobals instance auxiliaryTempStorage1: aMarkerBlock.
	SeekerSessionHelpers marker.
	SeekerGlobals instance auxiliaryTempStorage1 value.
    self assert: aNumber equals: 20.
    self assert: SeekerGlobals instance auxiliaryTempStorage1 identicalTo: aMarkerBlock'.

(GeneralSeekerTests includesSelector: #testNonLocalObjectVariable) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleNonLocalObjectVariable value: 'examples'
        value: ('exampleNonLocalObjectVariable' , ((GeneralSeekerTests >> #testNonLocalObjectVariable) sourceCode allButFirst: #testNonLocalObjectVariable size)) ].

fix value: #'GeneralSeekerTests' value: #testNonLocalObjectVariable
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testNonLocalObjectVariable
	| aCol aNumber |
	aCol := OrderedCollection new.
	aNumber := 0.
	SeekerGlobals instance auxiliaryTempStorage1: 1.
	aNumber := aNumber + 10.
	SeekerGlobals instance auxiliaryTempStorage1: 2.
	aNumber := aNumber + 10.
	SeekerGlobals instance auxiliaryTempStorage1: 3.
    self assert: aNumber equals: 20.
    self assert: SeekerGlobals instance auxiliaryTempStorage1 equals: 3'.

(GeneralSeekerTests includesSelector: #testNonderministicIdentities) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleNonderministicIdentities value: 'examples'
        value: ('exampleNonderministicIdentities' , ((GeneralSeekerTests >> #testNonderministicIdentities) sourceCode allButFirst: #testNonderministicIdentities size)) ].

fix value: #'GeneralSeekerTests' value: #testNonderministicIdentities
    value: [ :source | source includesSubstring: 'self halt.' ]
    value: 'testNonderministicIdentities
	| nObjects objectsDictionary |
	objectsDictionary := IdentitySet new.
	nObjects := 100.
	1 to: nObjects do: [ :i |
		objectsDictionary add: (SkExampleObjWithText new
				 text: ''Object '' , i asString;
				 yourself) ].
    self assert: objectsDictionary size equals: nObjects.
    self assert: (objectsDictionary collect: #text) asSet size equals: nObjects'.

(GeneralSeekerTests includesSelector: #testPlusEqual) ifTrue: [
    add value: #GeneralSeekerTests value: #examplePlusEqual value: 'examples'
        value: ('examplePlusEqual' , ((GeneralSeekerTests >> #testPlusEqual) sourceCode allButFirst: #testPlusEqual size)) ].

fix value: #'GeneralSeekerTests' value: #testPlusEqual
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testPlusEqual
	| a b |
	a := 0.
	self assert: a equals: 0.
	a += 1.
    self assert: a equals: 1'.

(QueriesExamplesTests includesSelector: #test2ReturnValuesOfEachRecursionFibonacci) ifTrue: [
    add value: #QueriesExamplesTests value: #example2ReturnValuesOfEachRecursionFibonacci value: 'examples'
        value: ('example2ReturnValuesOfEachRecursionFibonacci' , ((QueriesExamplesTests >> #test2ReturnValuesOfEachRecursionFibonacci) sourceCode allButFirst: #test2ReturnValuesOfEachRecursionFibonacci size)) ].

fix value: #'QueriesExamplesTests' value: #test2ReturnValuesOfEachRecursionFibonacci
    value: [ :source | source includesSubstring: 'self assert: result equals: -8' ]
    value: 'test2ReturnValuesOfEachRecursionFibonacci
	|result|
	result := self directFibonacci: 5.
	self assert: result equals: 8'.

(QueriesExamplesTests includesSelector: #test6ReturnOfMethodSatisfies) ifTrue: [
    add value: #QueriesExamplesTests value: #example6ReturnOfMethodSatisfies value: 'examples'
        value: ('example6ReturnOfMethodSatisfies' , ((QueriesExamplesTests >> #test6ReturnOfMethodSatisfies) sourceCode allButFirst: #test6ReturnOfMethodSatisfies size)) ].

fix value: #'QueriesExamplesTests' value: #test6ReturnOfMethodSatisfies
    value: [ :source | source includesSubstring: 'self assert: result equals: -8' ]
    value: 'test6ReturnOfMethodSatisfies
	| result parameter |
	parameter := 5.
	result := self directFibonacci: parameter.
	parameter := 6.
	result := self directFibonacci: parameter.
	parameter := nil.
	self assert: result equals: 13'.

(QueriesExamplesTests includesSelector: #test4SimpleVariableChange) ifTrue: [
    add value: #QueriesExamplesTests value: #example4SimpleVariableChange value: 'examples'
        value: ('example4SimpleVariableChange' , ((QueriesExamplesTests >> #test4SimpleVariableChange) sourceCode allButFirst: #test4SimpleVariableChange size)) ].

fix value: #'QueriesExamplesTests' value: #test4SimpleVariableChange
    value: [ :source | source includesSubstring: 'self assert: aNumber equals: 0' ]
    value: 'test4SimpleVariableChange
	| aCol aNumber |
	aNumber := -1.
	aNumber := 0.
	aCol := OrderedCollection new.
	aCol add: 1.
	aCol add: 1.
	aNumber := aCol size.
	aCol := OrderedCollection new.
	aCol add: 1.
	aCol add: 1.
	aNumber := aCol size.
	self assert: aNumber equals: 2'.

(QueriesExamplesTests includesSelector: #test5ComplexVariableChange) ifTrue: [
    add value: #QueriesExamplesTests value: #example5ComplexVariableChange value: 'examples'
        value: ('example5ComplexVariableChange' , ((QueriesExamplesTests >> #test5ComplexVariableChange) sourceCode allButFirst: #test5ComplexVariableChange size)) ].

fix value: #'QueriesExamplesTests' value: #test5ComplexVariableChange
    value: [ :source | source includesSubstring: 'self assert: name equals: ''unnamed''' ]
    value: 'test5ComplexVariableChange
	| name dog person |
	name := ''temporaryVariable name''.
	dog := SkDog new.
	dog name: ''dog name''.

	person := SkPerson new.
	person name: ''person name''.

	dog name: ''renamed dog''.
	person name: ''renamed person''.
	name := ''renamed temporary''.

	self assert: name equals: ''renamed temporary'''.

(QueriesExamplesTests includesSelector: #test7ExceptionScenario) ifTrue: [
    add value: #QueriesExamplesTests value: #example7ExceptionScenario value: 'examples'
        value: ('example7ExceptionScenario' , ((QueriesExamplesTests >> #test7ExceptionScenario) sourceCode allButFirst: #test7ExceptionScenario size)) ].

fix value: #'QueriesExamplesTests' value: #test7ExceptionScenario
    value: [ :source | source includesSubstring: 'self assert: true' ]
    value: 'test7ExceptionScenario
    self should: [ self example7ExceptionScenario ] raise: ZeroDivide'.

fix value: #'QueriesExamplesTests' value: #returns200WithExceptionInOriginalBlock
    value: [ :source | source includesSubstring: '^ 4 / 0' ]
    value: 'returns200WithExceptionInOriginalBlock
    [ [ ^ 4 / 0 ] ensure: [ ^ 200 ] ] on: ZeroDivide do: [ :error | error return: 100 ]'.

(RecursionExamples includesSelector: #testDirectRecursion) ifTrue: [
    add value: #RecursionExamples value: #exampleDirectRecursion value: 'examples'
        value: ('exampleDirectRecursion' , ((RecursionExamples >> #testDirectRecursion) sourceCode allButFirst: #testDirectRecursion size)) ].

fix value: #'RecursionExamples' value: #testDirectRecursion
    value: [ :source | source includesSubstring: 'self assert: result equals: -8' ]
    value: 'testDirectRecursion
	|result|
	result := self directFibonacci: 22.
	self assert: result equals: 28657'.

(RecursionExamples includesSelector: #testIndirectRecursion) ifTrue: [
    add value: #RecursionExamples value: #exampleIndirectRecursion value: 'examples'
        value: ('exampleIndirectRecursion' , ((RecursionExamples >> #testIndirectRecursion) sourceCode allButFirst: #testIndirectRecursion size)) ].

fix value: #'RecursionExamples' value: #testIndirectRecursion
    value: [ :source | source includesSubstring: 'self assert: result equals: -8' ]
    value: 'testIndirectRecursion
	|result|
	result := self deferredFibonacci: 10.
	self assert: result equals: 89'.

(RecursionExamples includesSelector: #testDirectRecursionConcatenationShortExample) ifTrue: [
    add value: #RecursionExamples value: #exampleDirectRecursionConcatenationShortExample value: 'examples'
        value: ('exampleDirectRecursionConcatenationShortExample' , ((RecursionExamples >> #testDirectRecursionConcatenationShortExample) sourceCode allButFirst: #testDirectRecursionConcatenationShortExample size)) ].

fix value: #'RecursionExamples' value: #testDirectRecursionConcatenationShortExample
    value: [ :source | source includesSubstring: 'self assert: result equals: ''One ''' ]
    value: 'testDirectRecursionConcatenationShortExample
	|	stringCollection separator	result|
	stringCollection := { ''One''}.
	separator := '',''.
	result := self directForwardConcatenation: stringCollection  separator:  separator .
	self assert: result equals: ''One'''.

(RecursionExamples includesSelector: #testDirectRecursionConcatenationShorterExample) ifTrue: [
    add value: #RecursionExamples value: #exampleDirectRecursionConcatenationShorterExample value: 'examples'
        value: ('exampleDirectRecursionConcatenationShorterExample' , ((RecursionExamples >> #testDirectRecursionConcatenationShorterExample) sourceCode allButFirst: #testDirectRecursionConcatenationShorterExample size)) ].

fix value: #'RecursionExamples' value: #testDirectRecursionConcatenationShorterExample
    value: [ :source | source includesSubstring: 'self assert: result equals: 0' ]
    value: 'testDirectRecursionConcatenationShorterExample
	|	collection	result|
	collection := { #one }.
	result := self directForwardCount: collection startingAt:  1.
	self assert: result equals: 1'.

fix value: #'RecursionExamples' value: #testFindFirstStatementInSequence
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testFindFirstStatementInSequence

	| aCol block |
	"Run the test, it will fail and open a window. set the initial context and do:
	seeker stepper replayAndBuildExecutionMap.
	seeker stepper goBackToTheBeginningOfLastMethodWithSelector: #add:"
	aCol := OrderedCollection new.
	aCol add: 1.
	aCol add: 1.
	aCol size = 2 ifTrue: [
		aCol add: 1.
		aCol add: 1 ].
	block := [
	         aCol add: ''inblok1''.
	         aCol add: ''inblock2'' ].
	aCol add: 3.
	{ 1 . 3 } do: [ :each | block value ].

	self assert: aCol asArray equals: #(1 1 1 1 3 ''inblok1'' ''inblock2'' ''inblok1'' ''inblock2'')'.

fix value: #'RecursionExamples' value: #doNewRecursion:
    value: [ :source | source includesSubstring: 'context push: depth.' ]
    value: 'doNewRecursion: aNumber
    | context depth position after |
    context := thisContext.
    depth := context stackDepth.
    position := context stackPtr.
    aNumber > 0 ifTrue: [ self assert: (self doNewRecursion: aNumber - 1) > depth ].
    after := context stackPtr.
    self assert: after equals: position.
    self assert: (context tempNamed: #depth) equals: depth.
    ^ depth'.

fix value: #'RecursionExamples' value: #testContextStackSize
    value: [ :source | source includesSubstring: 'self assert: false' ]
    value: 'testContextStackSize
    self assert: (self doNewRecursion: 5) > 0'.

fix value: #'AutomatedDebugSessionTests' value: #testInvertReceiverAndSender
    value: [ :source | source includesSubstring: 'New with:' ]
    value: 'testInvertReceiverAndSender
    | number calc |
    number := 0.
    calc := { #number -> [ number ]. #add -> [ :n | number := number + n ].
        #subtract -> [ :n | number := number - n ] } asDictionary.
    (calc at: #add) ! 1.
    self assert: (calc at: #number) value equals: 1.
    (calc at: #subtract) ! 1.
    self assert: (calc at: #number) value equals: 0'.

add value: #'SeekerExecutor' value: #isBlocked: value: 'private' value:
'isBlocked: aDebugger
    | state |
    state := aDebugger tracer currentState.
    ^ state isMessageSend and: [ state isWaitPrimitive and: [ state messageReceiver isSignaled not ] ]'.

fix value: #'SeekerExecutor' value: #canStep
    value: [ :source | source includesSubstring: 'each tracer canStep' ]
    value: 'canStep
    ^ tcus anySatisfy: [ :each |
        each tracer canStep and: [ (self isBlocked: each) not ] ]'.

fix value: #'SeekerExecutor' value: #chooseNextTCUIndex
    value: [ :source | source includesSubstring: 't tracer canStep' ]
    value: 'chooseNextTCUIndex
    | indices |
    indices := (1 to: tcus size) asOrderedCollection shuffleBy: random.
    ^ indices detect: [ :i | | debugger |
        debugger := tcus at: i.
        debugger tracer canStep and: [ (self isBlocked: debugger) not ] ]'.

(Smalltalk globals includesKey: #SkTownApple) ifFalse: [
    (Object << #SkTownApple) slots: { #id. #healthy }; package: 'Seeker'; install ].

add value: #'SkTownApple' value: #id: value: 'private' value:
'id: anInteger
    id := anInteger'.

add value: #'SkTownApple' value: #id value: 'private' value:
'id
    ^ id'.

add value: #'SkTownApple' value: #healthy: value: 'private' value:
'healthy: aBoolean
    healthy := aBoolean'.

add value: #'SkTownApple' value: #healthy value: 'private' value:
'healthy
    ^ healthy ifNil: [ true ]'.

fix value: #TownEvent value: #organizeEvent
    value: [ :s | s includesSubstring: '(Apple new' ]
    value: ((TownEvent >> #organizeEvent) sourceCode copyReplaceAll: '(Apple new' with: '(SkTownApple new').

fix value: #'TownEventTest' value: #testEvent
    value: [ :source | source includesSubstring: 't population do: [ :villager | self deny: villager status equals: #kia ]' ]
    value: 'testEvent

	| t |
	t := TownEventTrueRandom new.
	t organizeEvent.
	t start.

	self assert: t population size equals: t class numberOfParticipants.
    self assert: (t population count: [ :villager | villager status = #kia ]) equals: 1'.

"Use the original demonstrations in images that include them. The
headless tests exercise the same operations on the Pharo 15 APIs."

fix value: #'SkExperimentTasks' value: #test_T01_MetacelloVersionNumberTestCase_testApproxVersion02
    value: [ :source | source includesSubstring: 'browse' ]
    value: 'test_T01_MetacelloVersionNumberTestCase_testApproxVersion02
    Smalltalk globals at: #MetacelloVersionNumberTestCase ifPresent: [ :example |
        (example includesSelector: #testApproxVersion02) ifTrue: [ ^ (example selector: #testApproxVersion02) runCase ] ].
    self checkT01'.

add value: #'SkExperimentTasks' value: #checkT01 value: 'private' value:
'checkT01
    | version |
    version := [ :s | MetacelloVersionNumber fromString: s ].
    self assert: ((version value: ''1.2.4'') ~> (version value: ''1.2.3'')).
    self deny: ((version value: ''1.3.0'') ~> (version value: ''1.2.3''))'.

fix value: #'SkExperimentTasks' value: #test_T02_FuzzyMatcherTest_testAllMatchingIn
    value: [ :source | source includesSubstring: 'browse' ]
    value: 'test_T02_FuzzyMatcherTest_testAllMatchingIn
    Smalltalk globals at: #FuzzyMatcherTest ifPresent: [ :example |
        (example includesSelector: #testAllMatchingIn) ifTrue: [ ^ (example selector: #testAllMatchingIn) runCase ] ].
    self checkT02'.

add value: #'SkExperimentTasks' value: #checkT02 value: 'private' value:
'checkT02
    | input matches |
    input := #(''0g'' ''ogb'' ''gat'' ''dog'' ''FroG'' ''hog'' ''goh'' ''hgo'').
    matches := input select: [ :candidate | candidate asLowercase includesInOrder: ''og'' ].
    self assert: matches equals: #(''ogb'' ''dog'' ''FroG'' ''hog'')'.

fix value: #'SkExperimentTasks' value: #test_T07_MicToPillarBasicTest_testHeader
    value: [ :source | source includesSubstring: 'browse' ]
    value: 'test_T07_MicToPillarBasicTest_testHeader
    Smalltalk globals at: #MicToPillarBasicTest ifPresent: [ :example |
        (example includesSelector: #testHeader) ifTrue: [ ^ (example selector: #testHeader) runCase ] ].
    self checkT07'.

add value: #'SkExperimentTasks' value: #checkT07 value: 'private' value:
'checkT07
    | headers |
    headers := (Microdown parse: ''# Header1

## Header 2

### Header 3'') children select: [ :node | node isKindOf: MicHeaderBlock ].
    self assert: (headers collect: #level) asArray equals: #(1 2 3)'.

fix value: #'SkExperimentTasks' value: #test_T08_MicToPillarBasicTest_testCodeBlock
    value: [ :source | source includesSubstring: 'browse' ]
    value: 'test_T08_MicToPillarBasicTest_testCodeBlock
    Smalltalk globals at: #MicToPillarBasicTest ifPresent: [ :example |
        (example includesSelector: #testCodeBlock) ifTrue: [ ^ (example selector: #testCodeBlock) runCase ] ].
    self checkT08'.

add value: #'SkExperimentTasks' value: #checkT08 value: 'private' value:
'checkT08
    | document |
    document := Microdown parse: ''```language=pharo
1-2
```''.
    self assert: document children first class equals: MicCodeBlock.
    self assert: (document children first body includesSubstring: ''1-2'')'.

fix value: #'SeekerExecutorLegacyTest' value: #testDelayExecutionsNotFreezing
    value: [ :source | source includesSubstring: 'true ifTrue: [ ^ self ]' ]
    value: 'testDelayExecutionsNotFreezing
    | debugger executor value |
    value := 0.
    executor := SeekerExecutorLegacy new.
    debugger := SeekerDebugger headlessDebugBlock: [
        | a |
        a := 2.
        (Delay forMilliseconds: 1) wait.
        a := a + 1.
        value := a factorial ].
    executor addExecution: debugger.
    executor startExecutions.
    self assert: value equals: 6.
    self assert: (debugger interruptedProcess suspendedContext readVariableNamed: #a) equals: 3.
    debugger tracer restartAtBytecodeOne.
    self assert: (debugger interruptedProcess suspendedContext readVariableNamed: #a) isNil'.

"The legacy executor can change workers between steps. Only that
executor needs to schedule and wait in the same worker."
add value: #SkSystemCallsHandler value: #waitInOneWorker value: 'initialization'
    value: 'waitInOneWorker
    systemCalls add: (Delay lookupSelector: #wait)'.

fix value: #SeekerExecutorLegacy value: #addExecution:
    value: [ :source | (source includesSubstring: 'executionsAndLocksDictionary at: aSeekerDebugger put:') and: [
        (source includesSubstring: 'waitInOneWorker') not ] ]
    value: ((SeekerExecutorLegacy >> #addExecution:) sourceCode
        copyReplaceAll: 'executionsAndLocksDictionary at: aSeekerDebugger put:'
        with: 'aSeekerDebugger tracer systemCallsHandler waitInOneWorker.
    executionsAndLocksDictionary at: aSeekerDebugger put:').

"ClassNameAnalyser supplies the class extension for the Famix example.
Keep it available for manual debugging. The regression test must finish the
same lookup without recursion."
(GeneralSeekerTests includesSelector: #testFamixJavaclass) ifTrue: [
    add value: #GeneralSeekerTests value: #exampleFamixJavaclass value: 'examples'
        value: 'exampleFamixJavaclass
    | result |
    result := (Smalltalk globals at: #FamixJavaClass) rootAccordingTo: Object.
    self assert: false' ].

fix value: #GeneralSeekerTests value: #testFamixJavaclass
    value: [ :source | source includesSubstring: 'FamixJavaClass rootAccordingTo: Object' ]
    value: 'testFamixJavaclass
    | target |
    target := Smalltalk globals at: #FamixJavaClass ifAbsent: [
        self error: ''This example needs the original FamixJavaClass and its rootAccordingTo: extension'' ].
    (target respondsTo: #rootAccordingTo:) ifFalse: [
        self error: ''The original rootAccordingTo: extension is missing'' ].
    self assert: (target rootAccordingTo: Object)
        identicalTo: (target withAllSuperclasses detect: [ :each | each superclass == Object ])'.

"An AST cache can replace a scope between two steps. Read a local
variable with the scope of its own assignment node. A scope from
another parse cannot identify the context that owns the variable."
fix value: #SeekerCurrentStateInterface value: #assignmentCurrentValue
    value: [ :source | source includesSubstring: 'self assignmentNodeVariable readInContext: self context' ]
    value: 'assignmentCurrentValue
    <qwpSubCached>
    | assignment variable |
    assignment := self node.
    variable := assignment variable variable.
    (variable isKindOf: LocalVariable) ifFalse: [ ^ variable readInContext: self context ].
    ^ variable readFromContext: self context scope: assignment methodOrBlockNode scope'.
