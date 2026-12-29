(Smalltalk globals includesKey: #OCSimpleFormatter) ifTrue: [
    fix value: #Stash value: #sourceCode
        value: [ :source | source includesSubstring: 'RBSimpleFormatter' ]
        value: (((Stash >> #sourceCode) sourceCode
            copyReplaceAll: 'RBSimpleFormatter' with: 'OCSimpleFormatter')
            copyReplaceAll: 'RBParser' with: 'OCParser') ].

"The serialization tests reuse these layout fixtures. Return the container
after the layout assertions so the serializer receives the actual element."
{ BlLinearLayoutHorizontalTest. BlLinearLayoutVerticalTest } do: [ :test |
    | selector source |
    selector := #testOneChildSetVisibilityGone.
    source := (test >> selector) sourceCode.
    fix value: test name value: selector
        value: [ :current | (current includesSubstring: 'aBlue extent')
            and: [ (current includesSubstring: '^ aContainer') not ] ]
        value: source trimRight , '.
    ^ aContainer' ].

"BlElement now serializes the two insets directly. Check the exact source
and keep the assertions that reconstruct and compare the element."
#(testMargin2 testMargin3 testPadding2 testPadding3 testMarginAndPadding) do: [ :selector |
    | source |
    source := (StashBlocConstraintsTest >> selector) sourceCode.
    source := ((source
        copyReplaceAll: 'constraintsDo: [:constraints |  constraints ' with: '')
        copyReplaceAll: ') ];' with: ');').
    source := (source
        copyReplaceAll: 'padding: (BlInsets top: 1.0 right: 4.0 bottom: 3.0 left: 2.0).'
        with: 'margin: (BlInsets top: 1.0 right: 4.0 bottom: 3.0 left: 2.0);')
        copyReplaceAll: '      constraints margin:' with: '   padding:'.
    fix value: #StashBlocConstraintsTest value: selector
        value: [ :current | current includesSubstring: 'constraintsDo: [:constraints |  constraints ' ]
        value: source ].
