"Machine-code semantics checks for the ARM64 and x86-64 JITs (machine-code frames).

 Each test runs its expression in a loop so the methods involved are compiled
 and the compiled path is the one being checked. Every case below differed from
 the interpreter (and from stock Cog) on some build:

 - the inline `=` for byte objects compared any two byte objects, so large
   integers of opposite sign and 'ab' = #[97 98] answered true (2026-10-14);
 - lazy outer contexts must read live values: a block's outerContext answers
   its sender, temps and stack as image code would see them;
 - blocks with a non-local return are called natively and must still return
   to the right activation, and their local returns must deliver their value;
 - super sends and 3+ argument sends exit or call natively through a helper;
 - primitive 188 (withArgs:executeMethod:, valueWithReceiver:arguments:) ran
   BlockClosure>>value's primitive with method_ set to BlockClosure>>value,
   so the caller's frame was recorded with the wrong method; after a process
   switch it resumed as BlockClosure>>value on a CompiledMethod (DNU
   #numArgsError:).  Method proxies (methodproxies, OCSpecialSelectorTest)
   reach it through valueUnpreemptively;
 - the simStack (deferred operand pushes) must keep a pending read of a
   temp ahead of a store to it, and the IC site numbering of == (2026-10-14);
 - two-way become (primitive 128) moved the identity hash with the contents;
   Spur keeps it with the references (copyHash false), so an IdentitySet
   still finds what its slot now refers to (ReStore's exclusion sets).

 Written 2026-10-14."!

TestCase subclass: #JITSemanticsTest
  instanceVariableNames: 'counter'
  classVariableNames: ''
  package: 'Tests-Kernel'!

!JITSemanticsTest methodsFor: 'helpers'!
repeat: aBlock
  "Evaluate aBlock often enough that the methods it runs are compiled,
   and answer the last value."
  | last |
  1 to: 3000 do: [ :i | last := aBlock value ].
  ^ last! !

!JITSemanticsTest methodsFor: 'helpers'!
found: anObject in: aCollection
  "includes: compares with = in compiled code."
  ^ aCollection includes: anObject! !

!JITSemanticsTest methodsFor: 'helpers'!
firstOver: n in: aCollection
  "A non-local return from a block called natively."
  aCollection do: [ :each | each > n ifTrue: [ ^ each ] ].
  ^ nil! !

!JITSemanticsTest methodsFor: 'helpers'!
outerOf: x
  "A block whose outerContext is this activation."
  | t b |
  t := x * 2.
  b := [ ^ t ].
  ^ b outerContext! !

!JITSemanticsTest methodsFor: 'helpers'!
three: a with: b and: c
  ^ a + b + c! !

!JITSemanticsTest methodsFor: 'helpers'!
pendingRead: x
  "simStack: the pending read of a takes its value before the store."
  | a |
  a := x.
  ^ a + (a := 10)! !

!JITSemanticsTest methodsFor: 'helpers'!
nilOrThree: x
  "simStack: == fused with a conditional jump."
  ^ x == nil ifTrue: [#isNil] ifFalse: [x == 3 ifTrue: [#three] ifFalse: [#other]]! !

!JITSemanticsTest methodsFor: 'helpers'!
keep: x
  "simStack: a store that keeps its value on the stack."
  | y z |
  z := (y := x + 1) + 1.
  ^ {y. z}! !

!JITSemanticsTest methodsFor: 'helpers'!
sum: n
  "simStack: arithmetic in registers, with overflow into LargeInteger."
  | s |
  s := SmallInteger maxVal - n.
  1 to: n + 2 do: [:i | s := s + 1].
  ^ s! !

!JITSemanticsTest methodsFor: 'tests'!
testByteObjectEqualityNeedsStrings
  self deny: (self repeat: [ self found: (2 raisedTo: 100) in: (Array with: (2 raisedTo: 100) negated) ]).
  self deny: (self repeat: [ self found: #[97 98] in: (Array with: 'ab') ]).
  self assert: (self repeat: [ self found: 'ab' in: (Array with: #[97 98]) ]).
  self assert: (self repeat: [ self found: #abc in: (Array with: 'abc') ]).
  self assert: (self repeat: [ self found: 'abc' copy in: (Array with: 'abc') ]).
  self deny: (self repeat: [ self found: 'abd' in: (Array with: 'abc') ]).
  "Symbol>>=: identical -> true, another Symbol -> false, a String -> compare."
  self assert: (self repeat: [ self found: 'abc' copy in: (Array with: #abc) ]).
  self deny: (self repeat: [ self found: #abd in: (Array with: #abc) ]).
  self deny: (self repeat: [ self found: 'abd' in: (Array with: #abc) ])! !

!JITSemanticsTest methodsFor: 'tests'!
testArithmeticOnNonSmallIntegers
  self assert: (self repeat: [ (2 raisedTo: 100) + 1 ]) equals: 1267650600228229401496703205377.
  self assert: (self repeat: [ (1/2) + (1/3) ]) equals: 5/6.
  self assert: (self repeat: [ (3@4) + 1 ]) equals: 4@5.
  self assert: (self repeat: [ $a < $b ]).
  self deny: (self repeat: [ nil = 3 ])! !

!JITSemanticsTest methodsFor: 'tests'!
testNonLocalReturnFromNativeBlock
  self assert: (self repeat: [ self firstOver: 5 in: (1 to: 10) ]) equals: 6.
  self assert: (self repeat: [ self firstOver: 50 in: (1 to: 10) ]) isNil! !

!JITSemanticsTest methodsFor: 'tests'!
testBlockLocalReturns
  self assert: (self repeat: [ (1 to: 5) collect: [ :x | x even ifTrue: [ x ] ifFalse: [ nil ] ] ])
    equals: #(nil 2 nil 4 nil).
  self assert: (self repeat: [ [ :x | ] value: 3 ]) isNil.
  self assert: (self repeat: [ (1 to: 30) inject: 0 into: [ :s :e | s + ([ :q | q * 2 ] value: e) ] ])
    equals: 930! !

!JITSemanticsTest methodsFor: 'tests'!
testLazyOuterContextReadsLiveValues
  | ctx |
  ctx := self repeat: [ self outerOf: 7 ].
  self assert: (ctx tempAt: 1) equals: 7.
  self assert: (ctx tempAt: 2) equals: 14.
  self assert: ctx isDead.
  ctx := self repeat: [ [ :x | | t b | t := x * 2. b := [ ^ t ]. b outerContext sender ] value: 3 ].
  self assert: ctx notNil! !

!JITSemanticsTest methodsFor: 'tests'!
testExecuteMethodOnBlockAcrossProcessSwitch
  | r |
  r := OrderedCollection new.
  [ 30 timesRepeat: [ Processor yield ] ] forkAt: Processor activePriority.
  1 to: 20 do: [ :i |
    r add: ((BlockClosure >> #value) valueWithReceiver: [ Processor yield. i ] arguments: #()) ].
  self assert: r asArray equals: (1 to: 20) asArray! !

!JITSemanticsTest methodsFor: 'tests'!
testTwoWayBecomeKeepsHashWithReferences
  | a b h set |
  a := Object new. b := Object new. h := a identityHash.
  set := IdentitySet with: a.
  a become: b.
  self assert: a identityHash equals: h.
  self assert: (set includes: a).
  self deny: (set includes: b).
  a := Array new: 3. b := 'xy' copy. h := a identityHash.
  set := IdentitySet with: a.
  a become: b.
  self assert: a identityHash equals: h.
  self assert: (set includes: a).
  self assert: a class equals: ByteString! !

!JITSemanticsTest methodsFor: 'tests'!
testSimStackSemantics
  self assert: (self repeat: [ self pendingRead: 4 ]) equals: 14.
  self assert: (self repeat: [ self nilOrThree: nil ]) equals: #isNil.
  self assert: (self repeat: [ self nilOrThree: 3 ]) equals: #three.
  self assert: (self repeat: [ self nilOrThree: 'x' ]) equals: #other.
  self assert: (self repeat: [ self keep: 10 ]) equals: #(11 12).
  self assert: (self repeat: [ self sum: 5 ]) equals: SmallInteger maxVal + 2.
  self assert: (self repeat: [ self sum: 5 ]) class equals: LargePositiveInteger! !

!JITSemanticsTest methodsFor: 'tests'!
testSuperAndLongSends
  self assert: (self repeat: [ self three: 1 with: 2 and: 3 ]) equals: 6.
  self assert: (self repeat: [ (WriteStream on: String new) nextPutAll: 'ab'; nextPutAll: 'cd'; contents ])
    equals: 'abcd'! !

!JITSemanticsTest methodsFor: 'tests'!
testFullBlockWithReceiverAndCopiedValues
  "The receiver is below both copied values. Keep their order after compilation."
  | literal method block |
  (OCIRBuilder canUnderstand: #pushFullClosureCompiledBlock:copiedValues:outerContextNeeded:receiverOnStack:)
    ifFalse: [ ^ self skip: 'This compiler cannot put the receiver on the stack' ].
  literal := (Object compiler
    source: 'probe | a b | a := 7. b := 9. ^ [ { self. a. b } ]';
    compile) literals detect: [ :each | each isCompiledBlock ].
  method := (OCIRBuilder new
    addTemps: #(a b);
    pushLiteral: 7; storeTemp: #a; popTop;
    pushLiteral: 9; storeTemp: #b; popTop;
    pushLiteral: 42;
    pushFullClosureCompiledBlock: literal copiedValues: #(a b)
      outerContextNeeded: true receiverOnStack: true;
    returnTop; ir) compiledMethod.
  block := self repeat: [ method valueWithReceiver: 3 ].
  self assert: block outerContext isNotNil.
  self assert: block receiver equals: 42.
  self assert: block value equals: #(42 7 9)! !

!JITSemanticsTest methodsFor: 'tests'!
testFullBlockWithoutOuterContext
  | literal method block |
  (OCIRBuilder canUnderstand: #pushFullClosureCompiledBlock:copiedValues:outerContextNeeded:receiverOnStack:)
    ifFalse: [ ^ self skip: 'This compiler cannot put the receiver on the stack' ].
  literal := (Object compiler source: 'probe ^ [ self ]'; compile)
    literals detect: [ :each | each isCompiledBlock ].
  method := (OCIRBuilder new
    pushLiteral: 42;
    pushFullClosureCompiledBlock: literal copiedValues: #()
      outerContextNeeded: false receiverOnStack: true;
    returnTop; ir) compiledMethod.
  block := self repeat: [ method valueWithReceiver: 3 ].
  self assert: block outerContext isNil.
  self assert: block value equals: 42! !

!JITSemanticsTest methodsFor: 'tests'!
testIndexedReadErrorCodes
  | method read |
  method := Object compiler source: 'readIndex: index <primitive: 60 error: code> ^ code'; compile.
  read := [ :object :index | method valueWithReceiver: object arguments: { index } ].
  self assert: (read value: Object new value: 1) equals: #'bad receiver'.
  self assert: (read value: 1 @ 2 value: 0) equals: #'bad receiver'.
  self assert: (read value: 42 value: 1) equals: #'inappropriate operation'.
  self assert: (read value: 1.5 value: 1) equals: #'inappropriate operation'.
  self assert: (1.5 basicAt: 1) equals: 1073217536.
  self assert: (1.5 basicAt: 2) equals: 0.
  self assert: (read value: #(5) value: #invalid) equals: #'bad argument'.
  self assert: (read value: #(5) value: 0) equals: #'bad index'.
  self assert: (read value: #[1] value: 2) equals: #'bad index'.
  self assert: (read value: #(5) value: 1) equals: 5! !
