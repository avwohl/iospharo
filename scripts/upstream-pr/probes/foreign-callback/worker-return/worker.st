| scenario vm worker lib runner callback count checked registered callerReturned
  enteredBeforeReturn result expected |
scenario := OSEnvironment current at: 'WORKER_PROBE_CASE'.
(#('nested' 'join' 'registration' 'stored') includes: scenario)
    ifFalse: [ self error: 'Unknown worker callback case' ].
Stdio stdout nextPutAll: SystemVersion current printString; lf;
    nextPutAll: Smalltalk vm version; lf; nextPutAll: scenario; lf; flush.

#(macLibraryName unix64LibraryName win32LibraryName) do: [ :selector |
    TFTestLibraryUsingSameThreadRunner compile: selector asString, '
        ^ OSEnvironment current at: ''WORKER_PROBE_LIB''' ].
TFUFFICallbackTest compile: 'recordVM
    ^ self ffiCall: #(void recordVM())'.
TFUFFICallbackTest compile: 'isOnVM
    ^ self ffiCall: #(int isOnVM())'.
TFUFFICallbackTest compile: 'identifyWorker
    ^ self ffiCall: #(int identifyWorker())'.
TFUFFICallbackTest compile: 'isOnWorker
    ^ self ffiCall: #(int isOnWorker())'.
TFUFFICallbackTest compile: 'simple: n
    ^ self ffiCall: #(int simple(int n))'.
TFUFFICallbackTest compile: 'callAndJoin: cb value: n
    ^ self ffiCall: #(int callAndJoin(void* cb, int n))'.
TFUFFICallbackTest compile: 'inlineCallback: cb value: n
    ^ self ffiCall: #(int inlineCallback(void* cb, int n))'.
TFUFFICallbackTest compile: 'saveOnly: cb
    ^ self ffiCall: #(void saveOnly(void* cb))'.
TFUFFICallbackTest compile: 'callStored
    ^ self ffiCall: #(int callStored())'.
TFUFFICallbackTest compile: 'subscribe: cb after: flag
    ^ self ffiCall: #(int subscribe(void* cb, int flag))'.
TFUFFICallbackTest compile: 'markEntered
    ^ self ffiCall: #(void markEntered())'.
TFUFFICallbackTest compile: 'releaseChild
    ^ self ffiCall: #(void releaseChild())'.
TFUFFICallbackTest compile: 'delivered
    ^ self ffiCall: #(int delivered())'.

vm := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingSameThreadRunner.
worker := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingWorker.
lib := worker ffiLibrary uniqueInstance.
runner := lib runner.
vm assert: runner class equals: TFWorker.
vm recordVM.
vm assert: vm isOnVM equals: 1.
vm assert: worker identifyWorker equals: 1.
vm assert: worker isOnWorker equals: 1.

count := 0.
checked := 0.
callback := lib newCallback: FFICallback signature: #(int (int a)) block: [ :a |
    count := count + 1.
    vm isOnVM = 1 ifTrue: [ checked := checked + 1 ].
    Smalltalk garbageCollect.
    (Delay forMilliseconds: 2) wait.
    count <= 2 ifTrue: [
        Stdio stdout nextPutAll: 'callback '; nextPutAll: count printString; lf; flush ].
    scenario = 'registration' ifTrue: [
        enteredBeforeReturn := callerReturned not.
        vm markEntered.
        registered wait ].
    (scenario = 'nested' or: [ scenario = 'stored' and: [ a = 20 ] ])
        ifTrue: [ worker simple: a ]
        ifFalse: [ a + 1 ] ].
vm assert: callback backendCallback runner identicalTo: runner.

scenario = 'registration' ifTrue: [
    expected := 10.
    0 to: 1 do: [ :after |
        1 to: 5 do: [ :trial |
            registered := Semaphore new.
            callerReturned := false.
            vm assert: (worker subscribe: callback after: after) equals: 1.
            callerReturned := true.
            registered signal.
            after = 1 ifTrue: [ vm releaseChild ].
            result := 0.
            1 to: 300 do: [ :i | result = 0 ifTrue: [
                (Delay forMilliseconds: 5) wait.
                result := vm delivered ] ].
            vm assert: result equals: 42.
            vm assert: enteredBeforeReturn equals: (after = 0).
            vm assert: (worker simple: 41) equals: 42.
            vm assert: vm isOnVM equals: 1 ].
        Stdio stdout nextPutAll: '5/5 registration, after='; nextPutAll: after printString; lf; flush ] ]
ifFalse: [
    expected := 20.
    scenario = 'stored' ifTrue: [
        expected := 40.
        worker saveOnly: callback ].
    1 to: 20 do: [ :n |
        scenario = 'stored' ifTrue: [
            vm assert: worker callStored equals: 21.
            vm assert: worker callStored equals: 42 ]
        ifFalse: [
            result := scenario = 'join'
                ifTrue: [ worker callAndJoin: callback value: n ]
                ifFalse: [ worker inlineCallback: callback value: n ].
            vm assert: result equals: n + 1 ].
        vm assert: vm isOnVM equals: 1.
        vm assert: (worker simple: 41) equals: 42 ] ].

vm assert: callback backendCallback runner identicalTo: runner.
vm assert: count equals: expected.
vm assert: checked equals: expected.
Stdio stdout nextPutAll: 'PASS '; nextPutAll: scenario; nextPutAll: ' ';
    nextPutAll: checked printString; nextPutAll: ' callbacks on VM and next calls'; lf; flush.
