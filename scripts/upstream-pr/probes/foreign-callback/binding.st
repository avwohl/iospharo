| vm worker callback count wrongThread workerCallback |
TFTestLibraryUsingSameThreadRunner compile: 'macLibraryName
    ^ OSEnvironment current at: ''JOIN_TEST_LIB'''.
TFTestLibraryUsingSameThreadRunner compile: 'unix64LibraryName
    ^ OSEnvironment current at: ''JOIN_TEST_LIB'''.
TFUFFICallbackTest compile: 'callAndJoin: cb value: value
    ^ self ffiCall: #(int callAndJoin(void* cb, int value))'.
TFUFFICallbackTest compile: 'joinCallback: cb value: n
    | nativeRunner |
    nativeRunner := self ffiLibrary uniqueInstance runner.
    (nativeRunner isKindOf: TFWorker) ifFalse: [
        self error: ''This call waits for a callback. Use a worker for the native call.'' ].
    (cb backendCallback runner isKindOf: TFSameThreadRunner) ifFalse: [
        self error: ''This call needs a callback on the VM runner.'' ].
    ^ self callAndJoin: cb value: n'.
TFUFFICallbackTest compile: 'markVMThread
    ^ self ffiCall: #(void markVMThread())'.
TFUFFICallbackTest compile: 'onVMThread
    ^ self ffiCall: #(int onVMThread())'.
TFUFFICallbackTest compile: 'joinCalls
    ^ self ffiCall: #(int joinCalls())'.
vm := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingSameThreadRunner.
worker := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingWorker.
vm assert: vm ffiLibrary uniqueInstance runner class equals: TFSameThreadRunner.
vm assert: worker ffiLibrary uniqueInstance runner class equals: TFWorker.
vm markVMThread.
vm assert: vm onVMThread equals: 1.
count := 0.
wrongThread := 0.
callback := vm newCallbackWithSignature: #(int (int a)) block: [ :a |
    vm onVMThread = 1 ifFalse: [ wrongThread := wrongThread + 1 ].
    count := count + 1.
    Smalltalk garbageCollect.
    (Delay forMilliseconds: 2) wait.
    a + 1 ].
workerCallback := worker newCallbackWithSignature: #(int (int a)) block: [ :a | a + 1 ].
vm should: [ vm joinCallback: callback value: 4 ]
    raise: Error
    withExceptionDo: [ :ex | vm assert: ex messageText equals: 'This call waits for a callback. Use a worker for the native call.' ].
vm should: [ worker joinCallback: workerCallback value: 4 ]
    raise: Error
    withExceptionDo: [ :ex | vm assert: ex messageText equals: 'This call needs a callback on the VM runner.' ].
vm assert: count equals: 0.
vm assert: vm joinCalls equals: 0.
Stdio stdout nextPutAll: 'PASS both invalid pairs failed before the native call'; lf; flush.
1 to: 20 do: [ :n |
    vm assert: (worker joinCallback: callback value: n) equals: n + 1.
    vm assert: vm onVMThread equals: 1 ].
vm assert: count equals: 20.
vm assert: vm joinCalls equals: 20.
vm assert: wrongThread equals: 0.
Stdio stdout nextPutAll: 'PASS 20/20. C joined on a worker. All callbacks ran on the VM thread.'; lf; flush.
