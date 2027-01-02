| worker library callback |
#(macLibraryName unix64LibraryName) do: [ :selector |
    TFTestLibraryUsingSameThreadRunner compile: selector asString, '
        ^ OSEnvironment current at: ''WORKER_PROBE_LIB''' ].
TFUFFICallbackTest compile: 'joinEight: callback
    ^ self ffiCall: #(int joinEight(void* callback))'.
TFUFFICallbackTest compile: 'nextCall: n
    ^ self ffiCall: #(int simple(int n))'.
TFUFFICallbackTest compile: 'identifyWorker
    ^ self ffiCall: #(int identifyWorker())'.
TFUFFICallbackTest compile: 'recordVM
    ^ self ffiCall: #(void recordVM())'.
(TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingSameThreadRunner) recordVM.
worker := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingWorker.
worker assert: worker identifyWorker equals: 1.
library := worker ffiLibrary uniqueInstance.
callback := library newCallback: FFICallback signature: #(int (int n)) block: [ :n | n + 1 ].
worker assert: callback backendCallback runner identicalTo: library runner.
1 to: 50 do: [ :i |
    worker assert: (worker joinEight: callback) equals: 8.
    worker assert: (worker nextCall: 41) equals: 42.
    Stdio stdout nextPutAll: 'Batch ', i printString; lf; flush ].
Stdio stdout nextPutAll: 'PASS 50 batches of 8 callbacks and 50 subsequent calls'; lf; flush.
