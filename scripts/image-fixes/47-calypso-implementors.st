"Pharo 15 opens a message list and returns a status symbol.
Check both results and close only the windows that the test opens."
(resolve value: #ClyBrowserMorph) ifNotNil: [ :browser |
    ((browser includesSelector: #browseImplementorsOf:inNameResolver:) and: [
        (browser >> #browseImplementorsOf:inNameResolver:) sourceCode includesSubstring: 'self spawnQueryBrowserOn: (ClyMessageImplementorsQuery of: aSymbol).' ]) ifTrue: [
        fix value: #NavigationInteractionTest value: #testBrowseMethodViaImplementorActuallyBrowseTheClass
            value: [ :source | (source includesSubstring: 'self skip.') and: [
                source includesSubstring: 'res second equals: #NormalImplementorBrowse' ] ]
            value: 'testBrowseMethodViaImplementorActuallyBrowseTheClass
    | browser before opened |
    browser := ClyFullBrowserMorph openOnClass: Object.
    before := self currentWorld windowsSatisfying: [ :each | true ].
    opened := [ self currentWorld windowsSatisfying: [ :each | (before includes: each) not ] ].
    [
        self assert: (browser browseImplementorsOf: #add: inNameResolver: Object)
            equals: #NormalImplementorBrowse.
        self denyEmpty: opened value
    ] ensure: [
        opened value do: #delete.
        browser close ]' ] ].
