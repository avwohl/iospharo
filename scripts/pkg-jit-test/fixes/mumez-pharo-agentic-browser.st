"The topic must wait for a response to each request.
The approval interactor records each request and resumes after the final response."
fix value: #AbTopicApprovalInteractor value: #addAiPermissionRequestAndWaitForHuman:options:
    value: [ :source | (source includesSubstring: 'self topic stateMachine handleEvent: #permissionRequested.')
        and: [ (source includesSubstring: 'isWaitingForHuman') not ] ]
    value: ((AbTopicApprovalInteractor >> #addAiPermissionRequestAndWaitForHuman:options:) sourceCode
        copyReplaceAll: 'self topic stateMachine handleEvent: #permissionRequested.'
        with: 'self topic isWaitingForHuman ifFalse: [
        self topic stateMachine handleEvent: #permissionRequested ].').

"Rubric asks the interaction model to handle a double click."
add value: #MicMorphicMicrodownAdapter value: #interactionModel value: 'accessing'
    value: 'interactionModel
    ^ self presenter'.

"The headless VM restores a small desktop at startup. Give each layout
test enough space and restore the previous extent after the test."
{ #AbPackagePrefixesDialogTest -> #(testButtonsFitInsideWindow).
  #AbWidePopupDropListPresenterTest -> #(testPopupListWidensToFitWidestItem
      testPopupListWidensWhenOpeningAbove testPopupListKeepsButtonWidthForShortItems
      testPopupListStaysInsideWorld) } do: [ :pair |
    | cls |
    cls := resolve value: pair key.
    pair value do: [ :selector |
        (cls notNil and: [ cls includesSelector: selector ]) ifTrue: [
            | source guard |
            source := (cls >> selector) sourceCode.
            guard := (source includesSubstring: 'SmalltalkImage current isInteractiveGraphic')
                ifTrue: [ 'SmalltalkImage current isInteractiveGraphic ifFalse: [ ^ self skip ].' ]
                ifFalse: [ 'SmalltalkImage current isInteractive ifFalse: [ ^ self skip ].' ].
            fix value: pair key value: selector
                value: [ :current | current includesSubstring: guard ]
                value: ((source copyReplaceAll: guard
                    with: '^ [ | originalExtent |
    originalExtent := self currentWorld extent.
    [ Smalltalk isInteractive ifFalse: [
        self currentWorld extent: (originalExtent max: 1024@768) ].') ,
    ' ] ensure: [ self currentWorld extent: originalExtent ] ] value') ] ] ].

"The headless window manager limits the initial size to the physical screen.
Use the size from the presenter to lay out the buttons on the virtual screen."
fix value: #AbPackagePrefixesDialogTest value: #testButtonsFitInsideWindow
    value: [ :source | (source includesSubstring: 'windowMorph fullBounds.')
        and: [ (source includesSubstring: 'window initialExtent') not ] ]
    value: ((AbPackagePrefixesDialogTest >> #testButtonsFitInsideWindow) sourceCode
        copyReplaceAll: 'windowMorph fullBounds.'
        with: 'Smalltalk isInteractive ifFalse: [ windowMorph extent: window initialExtent ].
    windowMorph fullBounds.').
