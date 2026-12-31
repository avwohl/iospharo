| test callback registered done timedOut result failures after |
TFTestLibraryUsingSameThreadRunner compile: 'macLibraryName
    ^ OSEnvironment current at: ''REGISTRATION_LIB'''.
TFTestLibraryUsingSameThreadRunner compile: 'unix64LibraryName
    ^ OSEnvironment current at: ''REGISTRATION_LIB'''.
TFUFFICallbackTest compile: 'subscribe: cb after: flag
    ^ self ffiCall: #(int subscribe(void* cb, int flag))'.
TFUFFICallbackTest compile: 'callbackAnswer
    ^ self ffiCall: #(int callbackAnswer())'.
test := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingSameThreadRunner.
test assert: test ffiLibrary uniqueInstance runner class equals: TFSameThreadRunner.
failures := 0.
after := (OSEnvironment current at: 'AFTER_RETURN') asInteger.
callback := test newCallbackWithSignature: #(int (int a)) block: [ :a |
    Stdio stderr nextPutAll: 'Pharo callback waits for caller'; lf; flush.
    timedOut := registered waitTimeoutMilliseconds: 700.
    Stdio stderr nextPutAll: 'Pharo callback timeout = ', timedOut printString; lf; flush.
    done signal.
    timedOut ifTrue: [ -1 ] ifFalse: [ a + 1 ] ].
1 to: 5 do: [ :trial |
    registered := Semaphore new.
    done := Semaphore new.
    timedOut := nil.
    test assert: (test subscribe: callback after: after) equals: 1.
    Stdio stderr nextPutAll: 'Pharo caller signals registration'; lf; flush.
    registered signal.
    test deny: (done waitTimeoutMilliseconds: 3000).
    result := 0.
    1 to: 100 do: [ :i | result = 0 ifTrue: [ (Delay forMilliseconds: 5) wait. result := test callbackAnswer ] ].
    result = 42 ifFalse: [ failures := failures + 1 ].
    Stdio stderr nextPutAll: 'trial ', trial printString, ' result ', result printString; lf; flush ].
Stdio stdout nextPutAll: 'failures ', failures printString, '/5'; lf; flush.
failures = 0 ifFalse: [ Smalltalk exit: 1 ].
