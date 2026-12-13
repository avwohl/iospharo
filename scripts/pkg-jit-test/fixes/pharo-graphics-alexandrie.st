"The headless runner resets TestResources after each case. Cairo font
 faces can still refer to the FreeType faces and library at that point.
 The constructors already register these objects for automatic release.
 Drop the fixture's references and let the existing owners control lifetime."

(((AeFTLibrary class >> #newInitialized) sourceCode includesSubstring: 'autoRelease')
	and: [ (AeFTLibrary >> #newFaceFromBytes:index:) sourceCode includesSubstring: 'autoRelease' ])
	ifTrue: [
		fix value: #AeFTLibraryResource value: #tearDown
			value: [ :source | (source includesSubstring: 'sourceSansProBold externallyFree')
				and: [ source includesSubstring: 'library externallyFree' ] ]
			value:
'tearDown
	sourceSansProRegular := nil.
	sourceSansProBold := nil.
	emojiFTFace := nil.
	library := nil.
	super tearDown' ].
