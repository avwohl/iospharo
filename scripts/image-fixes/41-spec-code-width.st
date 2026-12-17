"The interactive Pharo 15 width test passes with the prepared desktop.
 Remove its stale expected failure so an actual regression fails SUnit.
 The inherited width assertion and the headless guard stay in place."

SystemVersion current major = 15 ifTrue: [
	fix value: #SpCodePresenterTest value: #expectedFailures
		value: [ :source | source trimBoth endsWith: '^ #(testPropagateNaturalWidth)' ]
		value: 'expectedFailures
	^ super expectedFailures' ].
