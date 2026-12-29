"Calypso needs a method with the expectedFailure pragma. As in SUnitTest,
keep the example separate from the test that checks its behavior."

(resolve value: #ClyTestedClassMockTest) ifNotNil: [ :mock |
	(resolve value: #ClyExpectedFailedTestMethodsQueryTest) ifNotNil: [ :queries |
		| original usesExample selectors |
		original := [ :source |
			(source includesSubstring: '<expectedFailure>') and: [
				source includesSubstring: 'self assert: false description: ''it is example test with expected failure''' ] ].
		usesExample := [ :source | source includesSubstring: 'ClyTestedClassMockTest >> #testExpectedFailure' ].
		selectors := #(testCheckIfEmpty testFromTwoMethods testSelectsTestMethodWithExpectedFailurePragma).
		"Check both classes before we change either one."
		((mock includesSelector: #testExpectedFailure) and: [
			(original value: (mock >> #testExpectedFailure) sourceCode) and: [
			(mock canUnderstand: #expectedFailureExample) not and: [
			selectors allSatisfy: [ :sel |
				(queries includesSelector: sel) and: [ usesExample value: (queries >> sel) sourceCode ] ] ] ] ]) ifTrue: [
			add value: mock name value: #expectedFailureExample value: 'private' value:
'expectedFailureExample
	<expectedFailure>
	self fail: ''Calypso example failure'''.
			fix value: mock name value: #testExpectedFailure value: original value:
'testExpectedFailure

	| example |
	example := self class selector: #expectedFailureExample.
	self deny: example shouldPass.
	self
		should: [ example performTest ]
		raise: TestFailure
		withExceptionDo: [ :failure |
			self assert: failure messageText equals: ''Calypso example failure'' ]'.
			selectors do: [ :sel |
				fix value: queries name value: sel value: usesExample
					value: ((queries >> sel) sourceCode
						copyReplaceAll: 'testExpectedFailure' with: 'expectedFailureExample') ] ] ] ].
