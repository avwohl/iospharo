"The world menu has no browser items. It can ask about browser commands."
Smalltalk globals at: #ClyBrowserItemContext ifPresent: [ :context |
    | method |
    method := context >> #describes:.
    (method sourceCode includesSubstring: '^aBrowserContext isAboutBrowserItemType:') ifTrue: [
        context compile: 'describes: aBrowserContext
    ^ (aBrowserContext respondsTo: #isAboutBrowserItemType:) and: [
        aBrowserContext isAboutBrowserItemType: itemType ]'
            classified: method protocolName ] ].
