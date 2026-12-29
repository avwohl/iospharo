"Load the process wrapper from the GToolkit utility checkout.
The other system extensions target the GToolkit image."
(Smalltalk globals includesKey: #GtSubprocessWithInMemoryOutput) ifFalse: [
    | directory files definitions |
    directory := FileLocator imageDirectory / 'pharo-local' / 'iceberg' / 'feenkcom'
        / 'gtoolkit-utility' / 'src' / 'GToolkit-Utility-System'.
    files := #('GtSubprocessError.class.st' 'GtSubprocessWithInMemoryOutput.class.st').
    (Smalltalk globals includesKey: #BioGtUnixSubprocess) ifTrue: [
        files := files copyWith: 'GtUnixSubprocess.class.st' ].
    definitions := files
        flatCollect: [ :name | (directory / name) readStreamDo: [ :input |
            TonelParser parseStream: input ] ].
    (MCSnapshot fromDefinitions: definitions) install.
    (Smalltalk globals includesKey: #GtSubprocessWithInMemoryOutput)
        ifFalse: [ self error: 'Cannot install the GToolkit process wrapper' ] ].

"The process gives each pipe to the caller once. Release the handles
that runOnce saved. A failed start can leave them empty."
fix value: #GtSubprocessWithInMemoryOutput value: #closeAndCleanStreams
    value: [ :source | source includesSubstring: 'process asynchronousStdout release' ]
    value: 'closeAndCleanStreams
    stdoutBuffer ifNotNil: [ stdoutBuffer release. stdoutBuffer := nil ].
    stderrBuffer ifNotNil: [ stderrBuffer release. stderrBuffer := nil ].
    stdinStream ifNotNil: [ stdinStream release. stdinStream := nil ]'.

fix value: #'TGtWithStringBox' value: #primStringHandleFromString:
    value: [ :source | (source includesSubstring: 'aString isUnicodeString')
        and: [ (source includesSubstring: 'respondsTo: #isUnicodeString') not ] ]
    value: (((resolve value: #'TGtWithStringBox') >> #primStringHandleFromString:) sourceCode
        copyReplaceAll: 'aString isUnicodeString' with: '((aString respondsTo: #isUnicodeString) and: [ aString isUnicodeString ])').

fix value: #'TGtWithBareStringBox' value: #primStringHandleFromString:
    value: [ :source | (source includesSubstring: 'aString isUnicodeString')
        and: [ (source includesSubstring: 'respondsTo: #isUnicodeString') not ] ]
    value: (((resolve value: #'TGtWithBareStringBox') >> #primStringHandleFromString:) sourceCode
        copyReplaceAll: 'aString isUnicodeString' with: '((aString respondsTo: #isUnicodeString) and: [ aString isUnicodeString ])').

"Copy the exact number of bytes before the native buffer goes out of scope.
Only a ByteArray can decode UTF-8 in this image."
(FFIExternalArray canUnderstand: #utf8Decoded) ifFalse: [
    fix value: #GtStringBox value: #string
        value: [ :source | source includesSubstring: 'anExternalArray utf8Decoded' ]
        value: ((GtStringBox >> #string) sourceCode
            copyReplaceAll: 'anExternalArray utf8Decoded'
            with: '| bytes |
                bytes := ByteArray new: anExternalArray size.
                1 to: bytes size do: [ :i | bytes at: i put: (anExternalArray at: i) ].
                bytes utf8Decoded') ].
