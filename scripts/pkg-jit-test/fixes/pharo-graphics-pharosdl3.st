"On macOS the SDL Unix backend reports st_ctime. Compare that field to
changeTime. Check both directions of each subsecond difference."
OSPlatform current isMacOS ifTrue: [
    fix value: #SDL3FileTest value: #test01FileInfo
        value: [ :source | source includesSubstring: 'pathInfo createDateAndTime - fileReference creationTime' ]
        value: 'test01FileInfo
    | pathString fileReference pathInfo |
    pathString := Smalltalk vm vmFileName.
    fileReference := pathString asFileReference.
    pathInfo := sdl pathInfoAt: pathString.
    self assert: pathInfo size equals: fileReference size.
    self assert: (pathInfo createDateAndTime - fileReference changeTime) abs < 1 second.
    self assert: (pathInfo accessDateAndTime - fileReference accessTime) abs < 1 second.
    self assert: (pathInfo modifyDateAndTime - fileReference modificationTime) abs < 1 second' ].
