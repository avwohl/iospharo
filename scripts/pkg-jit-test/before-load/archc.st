"PreSmalltalks replaces perform: before its primitive wrapper is available."
(Object includesSelector: #primPerform:withArguments:inSuperclass:) ifFalse: [
    | original |
    original := Object >> #perform:withArguments:inSuperclass:.
    (original primitive = 100) ifTrue: [
        Object compile: ('primP', (original sourceCode allButFirst: 1))
            classified: original protocolName ] ].
