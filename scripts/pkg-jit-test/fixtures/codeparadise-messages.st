"Encode the test class in a disposable server image. The tiny client
installs it and sends one reply per successful check. The server never
installs a method from a client."
| probe bytes message |
probe := (Object << #CpRoundTripProbe)
    slots: { #first. #second. #third };
    sharedVariables: { #Counter. #Other };
    package: 'CodeParadise-RemoteEnvironment-Tests';
    install.
probe compile: 'answer: index
    CpClientEnvironment current sendEncodedMessage: (ByteArray with: 123 with: index)'.
probe compile: 'checkClass
    ((Smalltalk classNamed: #CpRoundTripProbe) == self class and: [ self class instSize = 3 ])
        ifTrue: [ self answer: 1 ]'.
probe compile: 'checkSimple
    self temporaryMethod = 42 ifTrue: [ self answer: 2 ]'.
probe compile: 'checkClassVariable
    self class increment.
    Counter = 1 ifTrue: [ self answer: 3 ]'.
probe compile: 'checkInstanceVariables
    self change.
    (first = 123 and: [ second == self ]) ifTrue: [ self answer: 4 ]'.
probe compile: 'checkMethod: method
    (method selector = #temporaryMethod and: [ method numArgs = 0 and: [ method methodClass == self class ] ]) ifTrue: [ self answer: 5 ]'.
probe compile: 'checkPragma: method
    (method selector = #withPragma and: [ (method literalAt: method numLiterals - 1) class == AdditionalMethodState ])
        ifTrue: [ self answer: 6 ]'.
probe compile: 'checkSorted: items empty: empty
    (empty isEmpty and: [ items first = 3 and: [ items last = 1 ] ]) ifFalse: [ ^ self ].
    items add: 4.
    (items first = 4 and: [ items last = 1 ]) ifTrue: [ self answer: 7 ]'.
bytes := ByteArray new writeStream.
message := [ :receiver :selector :args |
    | chunk |
    chunk := (CpServerEnvironment
    encodedMessageForPerform: selector withArguments: args receiver: receiver).
    bytes nextPut: chunk size // 256; nextPut: chunk size \\ 256; nextPutAll: chunk ].
message value: nil value: #installClass: value: { probe }.
message value: nil value: #createInstanceOf:withId: value: { probe name. 42 }.
message value: 42 value: #checkClass value: #().
probe compile: 'temporaryMethod ^ 42'.
probe class compile: 'increment Counter := 1'.
probe compile: 'change first := 123. second := self'.
probe compile: 'withPragma <somePragma: #someValue> ^ 24'.
{ probe >> #temporaryMethod. probe class >> #increment. probe >> #change } do: [ :method |
    message value: nil value: #installMethod: value: { method } ].
#(checkSimple checkClassVariable checkInstanceVariables) do: [ :name |
    message value: 42 value: name value: #() ].
message value: 42 value: #checkMethod: value: { probe >> #temporaryMethod }.
message value: 42 value: #checkPragma: value: { probe >> #withPragma }.
message value: 42 value: #checkSorted:empty: value: {
    (SortedCollection sortBlock: [ :a :b | a > b ]) addAll: #(1 3 2); yourself.
    SortedCollection sortBlock: [ :a :b | a > b ] }.
(OSEnvironment current at: 'PKG_ROUNDTRIP') asFileReference binaryWriteStreamDo: [ :out | out nextPutAll: bytes contents ].
