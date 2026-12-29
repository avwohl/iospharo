"The presenter ignores repeated assignments. Simulate the color selection event."
fix value: #PyramidColorInputPresenterTest value: #triggerValueChangedOf:
    value: [ :source | source includesSubstring: 'svMorph selectedColor:' ]
    value: 'triggerValueChangedOf: anInput
    anInput svMorph triggerEvent: #colorSelected with: anInput value'.

(Smalltalk globals includesKey: #OCSimpleFormatter) ifTrue: [
    fix value: #Stash value: #sourceCode
        value: [ :source | source includesSubstring: 'RBSimpleFormatter' ]
        value: (((Stash >> #sourceCode) sourceCode
            copyReplaceAll: 'RBSimpleFormatter' with: 'OCSimpleFormatter')
            copyReplaceAll: 'RBParser' with: 'OCParser') ].

"The headless runner supplies a world. The editor must still open and close."
#(openFromBlSpace testOpenFromBlSpace testOpenNewEditor) do: [ :selector |
    fix value: #PyramidEditorTest value: selector
        value: [ :source | source includesSubstring: 'Smalltalk isInteractiveGraphic ifFalse: [ ^ self skip ]' ]
        value: ((PyramidEditorTest >> selector) sourceCode
            copyReplaceAll: 'Smalltalk isInteractiveGraphic ifFalse: [ ^ self skip ].' with: '') ].

"Use the image clipboard. Do not change the system clipboard."
Clipboard default class = Clipboard ifTrue: [
    fix value: #PyramidCopyPastePluginTest value: #testCopyAsStonMenu
        value: [ :source | source includesSubstring: 'self skip.' ]
        value: (((PyramidCopyPastePluginTest >> #testCopyAsStonMenu) sourceCode
            copyReplaceAll: 'self skip.' with: 'Clipboard reset.')
            copyReplaceAll: 'materialize := Clipboard clipboardText materializeAsBlElement'
            with: 'PyramidCopyPastePlugin new pasteFromClipboard: [ :items | materialize := items ]') ].

fix value: #PyramidPluginEditOnRunningTest value: #testBlSpaceShortcutAddAndRemove
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: (((PyramidPluginEditOnRunningTest >> #testBlSpaceShortcutAddAndRemove) sourceCode
        copyReplaceAll: 'self skip.' with: '')
        copyReplaceAll: 'space show.' with: 'space show. space settle.').

fix value: #'PyramidCopyPastePlugin' value: #pasteFromClipboard:
    value: [ :source | source includesSubstring: 'BlSerializer materialize: Clipboard clipboardText.' ]
    value: (((resolve value: #'PyramidCopyPastePlugin') >> #pasteFromClipboard:) sourceCode
        copyReplaceAll: 'BlSerializer materialize: Clipboard clipboardText.' with: 'BlSerializer materialize: Clipboard clipboardText asString.').
