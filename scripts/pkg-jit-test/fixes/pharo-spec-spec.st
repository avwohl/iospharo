"Compute the expected subset from class names. The set of Fuel classes
can change when the image changes."
#(testAddItemUsingFilter testRemoveItemUsingFilter) do: [ :selector |
    | source index |
    source := (SpChooserPresenterTest >> selector) sourceCode.
    index := source indexOfSubCollection: 'hasSameElements: {'.
    index > 0 ifTrue: [
        source := (source copyFrom: 1 to: index - 1), 'hasSameElements: matches'.
        source := (source copyReplaceAll: selector asString
            with: selector asString, '
    | matches |
    matches := self items select: [ :each | each name includesSubstring: ''HashedCollection'' ].
    self assert: matches isNotEmpty.')
            copyReplaceAll: 'self items size - 3' with: 'self items size - matches size'.
        fix value: #SpChooserPresenterTest value: selector
            value: [ :original | original includesSubstring: 'FLHashedCollectionSerializationTest' ]
            value: source ] ].

"The selectable row handles checkbox clicks. A shift click selects
the items between the focused row and the clicked row."
fix value: #SpFilteredSelectableRowPresenter value: #initializePresenters
    value: [ :source | source includesSubstring: 'self doToggleSelection.' ]
    value: ((SpFilteredSelectableRowPresenter >> #initializePresenters) sourceCode
        copyReplaceAll: 'self doToggleSelection.'
        with: '(event shiftPressed and: [ stateProvider listPresenter selectedItem notNil ])
            ifTrue: [
                | items |
                items := stateProvider listPresenter items.
                stateProvider
                    selectFrom: (items indexOf: stateProvider listPresenter selectedItem)
                    to: (items indexOf: self model) ]
            ifFalse: [ self doToggleSelection ].').

"Dispatch a mouse event to the row presenter in the content view."
add value: #SpFilteringListSelectableAdapterTest value: #clickItemAt:shift: value: 'simulation'
    value: 'clickItemAt: index shift: shift
    | widget target event |
    window adapter widget extent: 480@400; fullBounds.
    widget := presenter listPresenter contentView adapter widget.
    backendForTest drawAndLayOut: widget.
    target := (widget container submorphs at: index) submorphs first submorphs last.
    event := MouseButtonEvent new
        setType: #mouseDown
        position: target bounds center
        which: MouseButtonEvent redButton
        buttons: (MouseButtonEvent redButton | (shift ifTrue: [ 8 ] ifFalse: [ 0 ]))
        hand: self currentHand
        stamp: Time millisecondClockValue.
    target handleMouseDown: event.
    target handleMouseUp: event'.

#(testClickOnRowTogglesSelection testClickOnRowWithShiftSelectsRange
  testClickOnRowWithShiftSelectsRangeReversed) do: [ :selector |
    | source |
    source := (SpFilteringListSelectableAdapterTest >> selector) sourceCode.
    source := source copyReplaceAll: 'self skip. "Failing on CI"' with: ''.
    source := source copyReplaceAll: 'presenter listPresenter adapter sendClickEventToRow: 2.'
        with: 'self clickItemAt: 2 shift: false.'.
    #(2 4) do: [ :index |
        source := source copyReplaceAll: 'presenter listPresenter adapter sendClickWithShiftEventToRow: ', index asString, '.'
            with: 'self clickItemAt: ', index asString, ' shift: true.' ].
    fix value: #SpFilteringListSelectableAdapterTest value: selector
        value: [ :original | original includesSubstring: 'presenter listPresenter adapter sendClick' ]
        value: source ].

"Use a desktop large enough for the same natural size checks as in the UI."
#(testPropagateNaturalHeight testPropagateNaturalHeightWithMultipleLines testPropagateNaturalWidth)
    do: [ :selector |
        | source guard |
        guard := 'Smalltalk isInteractive ifFalse: [ ^ self skip ].'.
        source := (SpTextPresenterTest >> selector) sourceCode.
        source := source copyReplaceAll: 'self openInstance.'
            with: 'self openInstance.
    window adapter widget extent: window initialExtent; fullBounds.
    presenter text: ''''; text: ', (selector = #testPropagateNaturalWidth
        ifTrue: [ 'lipsum' ]
        ifFalse: [ selector = #testPropagateNaturalHeight
            ifTrue: [ 'String loremIpsum' ]
            ifFalse: [ 'string' ] ]), '.'.
        fix value: #SpTextPresenterTest value: selector
            value: [ :original | original includesSubstring: guard ]
            value: ((source copyReplaceAll: guard with:
                '^ [ | extent |
    extent := self currentWorld extent.
    [ self currentWorld extent: 1024@768.')
                , ' ] ensure: [ self currentWorld extent: extent ] ] value') ].
