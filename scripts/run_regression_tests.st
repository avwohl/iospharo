"Regression test runner for callback changes.
 Results: /tmp/regression_test_results.txt"!

Object subclass: #RegressionRunner
  instanceVariableNames: ''
  classVariableNames: ''
  package: 'Tests-Runner'!

!RegressionRunner class methodsFor: 'running'!
runAllTests
  | stream classes testCount passCount failCount errorCount skipCount expectedCount missingCount |
  stream := '/tmp/regression_test_results.txt' asFileReference writeStream.
  stream truncate.

  classes := #(
    SmallIntegerTest
    IntegerTest
    FloatTest
    FractionTest
    CharacterTest
    PointTest
    SetTest
    DictionaryTest
    SortedCollectionTest
    FFICalloutAPITest
    FFICompilerPluginTest
    FFICallbackTest
    FFICallbackParametersTest
    TFCallbacksTest
    TFBasicTypeMarshallingInCallbacksTest
    TFUFFICallbackTest
    ProcessTest
    SemaphoreTest
    MutexTest
    DelayTest
  ).

  testCount := 0.
  passCount := 0.
  failCount := 0.
  errorCount := 0.
  skipCount := 0.
  expectedCount := 0.
  missingCount := 0.

  classes do: [ :className |
    | cls suite |
    cls := Smalltalk globals at: className ifAbsent: [ nil ].
    cls ifNil: [
      missingCount := missingCount + 1.
      stream nextPutAll: 'MISSING: '; nextPutAll: className asString;
        nextPutAll: ' (class not found)'; cr.
    ] ifNotNil: [
      stream nextPutAll: '=== '; nextPutAll: className asString;
        nextPutAll: ' ==='; cr.
      suite := cls buildSuite.
      suite tests do: [ :test |
        | testResult |
        testCount := testCount + 1.
        [ testResult := test run.
          passCount := passCount + testResult expectedPassCount.
          testResult skipped do: [ :each |
            skipCount := skipCount + 1.
            stream nextPutAll: '  SKIP: '; nextPutAll: each printString; cr ].
          testResult expectedDefects do: [ :each |
            expectedCount := expectedCount + 1.
            stream nextPutAll: '  XFAIL: '; nextPutAll: each printString; cr ].
          testResult failures do: [ :each |
            failCount := failCount + 1.
            stream nextPutAll: '  FAIL: '; nextPutAll: each printString; cr ].
          testResult errors do: [ :each |
            errorCount := errorCount + 1.
            stream nextPutAll: '  ERROR: '; nextPutAll: each printString; cr ].
        ] on: Error do: [ :ex |
          errorCount := errorCount + 1.
          stream nextPutAll: '  ERROR: '; nextPutAll: test printString;
            nextPutAll: ' - '; nextPutAll: ex description; cr.
        ].
      ].
      stream nextPutAll: '  Tests: '; nextPutAll: suite tests size printString; cr.
    ].
  ].

  stream cr.
  stream nextPutAll: '=== SUMMARY ==='; cr.
  stream nextPutAll: 'Total: '; nextPutAll: testCount printString; cr.
  stream nextPutAll: 'Pass: '; nextPutAll: passCount printString; cr.
  stream nextPutAll: 'Fail: '; nextPutAll: failCount printString; cr.
  stream nextPutAll: 'Error: '; nextPutAll: errorCount printString; cr.
  stream nextPutAll: 'Skip: '; nextPutAll: skipCount printString; cr.
  stream nextPutAll: 'XFail: '; nextPutAll: expectedCount printString; cr.
  stream nextPutAll: 'Missing classes: '; nextPutAll: missingCount printString; cr.
  stream close.

  Smalltalk exit: 0.! !

!RegressionRunner class methodsFor: 'startup'!
startUp: resuming
  resuming ifFalse: [^ self].
  self runAllTests! !

!RegressionRunner class methodsFor: 'startup'!
shutDown: quitting! !

"Register for startup"
SessionManager default
  register: (ClassSessionHandler forClassNamed: #RegressionRunner)
  inCategory: SessionManager default userCategory
  atPriority: 90!
