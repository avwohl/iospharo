"Pharo uses the same equality for symbols and strings. MessagePack
in GToolkit uses a special dictionary for images with strict symbols."
fix value: #MpDecoder value: #createDictionary:
    value: [ :source | (source includesSubstring: 'GtStringContentDictionary') and: [
        (Smalltalk globals includesKey: #GtStringContentDictionary) not and: [ #a = 'a' ] ] ]
    value: 'createDictionary: size
    ^ Dictionary new: size'.

fix value: #'LanguageLinkMsgPackSocketStreamTest' value: #assertSerialize:
    value: [ :source | source includesSubstring: 'serverStream next sameContentAs: anObject' ]
    value: (((resolve value: #'LanguageLinkMsgPackSocketStreamTest') >> #assertSerialize:) sourceCode
        copyReplaceAll: 'serverStream next sameContentAs: anObject' with: 'serverStream next = anObject').

fix value: #'PharoLinkPromiseRegistryTest' value: #testAddPromise
    value: [ :source | source includesSubstring: 'promiseTable anyOne proxyObjectId' ]
    value: (((resolve value: #'PharoLinkPromiseRegistryTest') >> #testAddPromise) sourceCode
        copyReplaceAll: 'promiseTable anyOne proxyObjectId' with: 'promiseTable anyOne id').
