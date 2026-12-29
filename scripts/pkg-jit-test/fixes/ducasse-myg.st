#(testClassFor testClassForMissingCharacterIsRaisingAnError) do: [ :selector |
    fix value: #TMygLevelImporterTest value: selector
        value: [ :source | source includesSubstring: 'RPackageOrganizer default' ]
        value: ((TMygLevelImporterTest >> selector) sourceCode
            copyReplaceAll: 'RPackageOrganizer default' with: 'Smalltalk organization') ].

"Use the headless Bloc host when there is no window system."
(Smalltalk isInteractive not and: [ Smalltalk globals includesKey: #BlHeadlessHost ]) ifTrue: [
    fix value: #MygSkBoardElement value: #openWithModel:
        value: [ :source | source includesSubstring: 'space := BlSpace new.' ]
        value: ((MygSkBoardElement >> #openWithModel:) sourceCode
            copyReplaceAll: 'space := BlSpace new.'
            with: 'space := BlSpace new host: BlHeadlessHost new; yourself.') ].

"A scaled icon is a new form. Compare its dimensions and all pixel values."
add value: #MBoardElementTest value: #assertIcon:equals: value: 'asserting'
    value: 'assertIcon: actual equals: expected
    self assert: actual extent equals: expected extent.
    self assert: actual depth equals: expected depth.
    self assert: actual bits asArray equals: expected bits asArray'.

"Use the current child lookup and lay out each box before checking its icon."
#(testClickOnMine testMouseClickOnMine testMouseRightClick testRightClick) do: [ :selector |
    | source |
    source := (MBoardElementTest >> selector) sourceCode.
    source := ((source copyReplaceAll: '<skip>' with: '')
        copyReplaceAll: 'self skip.' with: 'board forceLayout.')
        copyReplaceAll: 'childNamed:' with: 'childWithId:'.
    source := source copyReplaceAll: 'findMouseEventTargetAt: 200 @ 50'
        with: 'findMouseEventTargetAt: box bounds inParent center'.
    source := (source copyReplaceAll: 'assert: box background image'
        with: 'assertIcon: box background image')
        copyReplaceAll: 'assert: (box childWithId: ''png'') background image'
        with: 'assertIcon: (box childWithId: ''png'') background image'.
    fix value: #MBoardElementTest value: selector
        value: [ :original | original includesSubstring: 'self skip.' ]
        value: source ].
