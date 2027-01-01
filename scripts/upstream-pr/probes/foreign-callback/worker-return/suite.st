| suite result |
suite := TFUFFICallbackTest suite.
Stdio stdout nextPutAll: 'TFUFFICallbackTest size '; nextPutAll: suite tests size printString; lf; flush.
result := suite run.
Stdio stdout nextPutAll: result printString; lf.
result errors do: [ :each | Stdio stdout nextPutAll: 'ERROR '; nextPutAll: each printString; lf ].
result failures do: [ :each | Stdio stdout nextPutAll: 'FAIL '; nextPutAll: each printString; lf ].
result skipped do: [ :each | Stdio stdout nextPutAll: 'SKIP '; nextPutAll: each printString; lf ].
Stdio stdout flush.
(result runCount > 0 and: [ result hasPassed ]) ifFalse: [ Smalltalk exit: 1 ].
