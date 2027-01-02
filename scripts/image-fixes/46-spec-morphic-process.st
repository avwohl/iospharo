"Run the UI tests on the Morphic process. The extra headless loop must
 not take a deferred action while the Morphic process waits."

(resolve value: #SpMorphicBackendTest) ifNotNil: [ :tests |
    ((tests includesSelector: #setUp) and: [
        (tests >> #setUp) sourceCode includesSubstring: 'self assert: backend isRunningInUIProcess' ]) ifTrue: [
        add value: tests name value: #runCase value: 'running' value:
'runCase
    | loop failure |
    (MorphicUIManager uiProcess isNil or: [ MorphicUIManager uiProcess == Processor activeProcess ])
        ifTrue: [ ^ super runCase ].
    loop := Smalltalk globals at: #FakeGUICycleLoop ifAbsent: [ nil ].
    loop ifNotNil: [ loop suspend ].
    [
        SpMorphicBackend new runInUIProcess: [
            [ super runCase ] on: Error, TestFailure, TestSkipped, Warning, Halt
                do: [ :exception | failure := exception ] ] startingWithin: 3 seconds
    ] ensure: [ loop ifNotNil: [ loop resume ] ].
    failure ifNotNil: [ failure signal ]' ] ].
