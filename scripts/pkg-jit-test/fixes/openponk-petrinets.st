"Undo the capacity change before you restore the previous token count."
fix value: #OPPetriNetSimulationGUITest value: #testMidSimulationModelEditAndCapacityReductionSurviveResetAndCloseWithoutCorruption
    value: [ :source | source includesSubstring: 'sourcePlace capacity: 2.' ]
    value: (((OPPetriNetSimulationGUITest >> #testMidSimulationModelEditAndCapacityReductionSurviveResetAndCloseWithoutCorruption) sourceCode
        copyReplaceAll: 'sourcePlace capacity: 2.'
        with: 'undoManager execute: (OPPropertyChangeCommand
        viewModel: sourceViewModel
        selector: #capacity
        oldValue: 10
        newValue: 2).
    self assert: sourcePlace capacity equals: 2.')
        copyReplaceAll: 'undoManager undo.'
        with: 'undoManager undo.
    self assert: sourcePlace capacity equals: 10.
    self assert: sourcePlace tokens equals: 2.
    undoManager undo.').
