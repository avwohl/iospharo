"A command-line VM can keep libtty beside its executable."
fix value: #LibTTY value: #macLibraryName
    value: [ :source | source includesSubstring: 'FFIMacLibraryFinder findLibrary:' ]
    value: 'macLibraryName
    | library |
    library := Smalltalk vm binary parent / ''libtty.dylib''.
    ^ library isFile
        ifTrue: [ library fullName ]
        ifFalse: [ FFIMacLibraryFinder findLibrary: ''libtty.dylib'' ]'.
