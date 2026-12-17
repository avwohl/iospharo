"CIG assumes a particular Linux installation of libstdc++. Allow an
 explicit GNU C++ include directory and SDK root when preparing the image.
 Keep paths as separate libclang arguments, including paths with spaces."

(OSEnvironment current at: 'PKG_CIG_CXX_INCLUDE' ifAbsent: [ nil ]) ifNotNil: [ :path |
	| root target arguments sdk |
	root := path asFileReference.
	(root / 'array') isFile ifFalse: [ self error: 'Missing C++ <array> in ', root fullName ].
	target := root directories detect: [ :each | (each / 'bits' / 'c++config.h') isFile ]
		ifNone: [ nil ].
	arguments := #('-E' '-xc++' '-std=c++14' '-nostdinc++' '-isystem') copyWith: root fullName.
	target ifNotNil: [ arguments := arguments, { '-isystem'. target fullName } ].
	sdk := OSEnvironment current at: 'PKG_CIG_SDKROOT' ifAbsent: [ nil ].
	sdk ifNotNil: [ arguments := arguments, { '-isysroot'. sdk } ].

	fix value: #CigCppTranslatedUnit value: #defaultClangArguments
		value: [ :source | source includesSubstring: '/usr/include/c++/14.1.1' ]
		value: 'defaultClangArguments
	^ ', arguments storeString.

	fix value: #CigTranslatedUnitTest value: #testResolveIncludeFileName
		value: [ :source | source includesSubstring: '/usr/include/c++/' ]
		value: 'testResolveIncludeFileName
	| unit expected |
	unit := CigCppTranslatedUnit new.
	expected := ', (root / 'array') fullName storeString, '.
	self assert: expected asFileReference isFile.
	self assert: (unit resolveIncludeFileName: expected) equals: expected.
	self assert: (unit resolveIncludeFileName: ''array'') equals: expected' ].

"A class template may be declared in a dependency and then defined in the
 requested header. Reuse its existing node for the definition's children."
fix value: #CigTranslatedUnit value: #insertNode:
	value: [ :source | (source includesSubstring: 'self insertElement: element at: aCursor semanticParent semanticPath')
		and: [ (source includesSubstring: 'CXCursor_ClassTemplate') not ] ]
	value:
'insertNode: aCursor
	| element |
	aCursor kind = CXCursor_ClassTemplate ifTrue: [
		(self elementAtPath: aCursor semanticPath) ifNotNil: [ :existing |
			existing kind = aCursor kind ifTrue: [ ^ existing ] ] ].
	element := self newNode: aCursor.
	self insertElement: element at: aCursor semanticParent semanticPath.
	^ element'.
