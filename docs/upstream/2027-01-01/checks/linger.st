| client probe |
TFTestLibraryUsingSameThreadRunner compile: 'macLibraryName
    ^ OSEnvironment current at: ''CHECK_LIB'''.
TFUFFICallbackTest compile: 'readLinger: port seconds: seconds
    ^ self ffiCall: #(int readLinger(int port, int seconds))'.
probe := TFUFFICallbackTest new ffiLibrary: TFTestLibraryUsingSameThreadRunner.
client := Socket newTCP.
[ client bindToPort: 0.
  probe assert: client localPort > 0.
  probe assert: (client setOption: 'SO_LINGER' value: 5) equals: #(0 5).
  probe assert: (client getOption: 'SO_LINGER') equals: #(0 5).
  probe assert: (probe readLinger: client localPort seconds: 1) equals: 5.
  probe assert: (probe readLinger: client localPort seconds: 0) equals: 500.
  probe assert: (client setOption: 'SO_LINGER' value: 0) equals: #(0 0).
  probe assert: (client getOption: 'SO_LINGER') equals: #(0 0).
  probe assert: (probe readLinger: client localPort seconds: 1) equals: -3 ]
    ensure: [ client closeAndDestroy ].
Stdio stdout nextPutAll: 'PASS 5 seconds, 500 ticks, then disabled'; lf; flush.
