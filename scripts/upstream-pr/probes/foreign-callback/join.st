| test callout callback count |
TFTestLibraryUsingSameThreadRunner compile: 'macLibraryName
    ^ OSEnvironment current at: ''JOIN_TEST_LIB'''.
TFTestLibraryUsingSameThreadRunner compile: 'unix64LibraryName
    ^ OSEnvironment current at: ''JOIN_TEST_LIB'''.
TFUFFICallbackTest compile: 'callAndJoin: cb value: value
    ^ self ffiCall: #(int callAndJoin(void* cb, int value))'.
test := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingSameThreadRunner.
test assert: test ffiLibrary uniqueInstance runner class equals: TFSameThreadRunner.
callout := test.
(OSEnvironment current at: 'JOIN_ON_WORKER' ifAbsent: [ '0' ]) = '1' ifTrue: [
    callout := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingWorker.
    test assert: callout ffiLibrary uniqueInstance runner class equals: TFWorker ].
count := 0.
callback := test newCallbackWithSignature: #(int (int a)) block: [ :a |
    count := count + 1.
    Smalltalk garbageCollect.
    (Delay forMilliseconds: 2) wait.
    a + 1 ].
1 to: 20 do: [ :n |
    Stdio stdout nextPutAll: 'Call ', n printString; lf; flush.
    test assert: (callout callAndJoin: callback value: n) equals: n + 1 ].
test assert: count equals: 20.
Stdio stdout nextPutAll: 'PASS 20/20'; lf; flush.
