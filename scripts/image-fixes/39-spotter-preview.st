"StSpotter replaces its presenters as each batch arrives. The list clears
 selection and selects the same presenter again. Rebuilding the preview
 for both announcements loses its state and repeats expensive work. While
 updating, refresh once if the final presenter actually changed. Normal
 selection events outside the update still go straight to showPreview:."

(resolve value: #StSpotter) ifNotNil: [ :cls | | panel update listener selection |
	panel := cls compiledMethodAt: #addPreviewPanelTo: ifAbsent: [ nil ].
	update := cls compiledMethodAt: #queuedUpdateResultList ifAbsent: [ nil ].
	listener := 'self showPreview: selection selectedItem'.
	selection := 'ifNotNil: [ resultList selectItem: selectedPresenter ].'.
	(panel notNil and: [ update notNil and: [
		(panel sourceCode includesSubstring: listener) and: [
		(panel sourceCode includesSubstring: 'updating') not and: [
		(update sourceCode includesSubstring: 'updating := true.') and: [
		(update sourceCode includesSubstring: 'resultList presenters: presenters.') and: [
		update sourceCode includesSubstring: selection ] ] ] ] ] ]) ifTrue: [
		fix value: #StSpotter value: #addPreviewPanelTo:
			value: [ :source | source includesSubstring: listener ]
			value: (panel sourceCode copyReplaceAll: listener with:
				'updating ifFalse: [ self showPreview: selection selectedItem ]').
		fix value: #StSpotter value: #queuedUpdateResultList
			value: [ :source | source includesSubstring: selection ]
			value: ((update sourceCode copyReplaceAll: 'resultList presenters: presenters.' with:
'[ | previous |
		previous := resultList selectedItem.
		resultList presenters: presenters.')
				copyReplaceAll: selection with: selection, '
		(previewContainer notNil and: [ previous ~~ resultList selectedItem ])
			ifTrue: [ self showPreview: resultList selectedItem ] ] value.') ] ].

"NewTools now waits for the end of a search and has no updating variable.
Only suppress the preview listener. Other selection listeners still run."
(resolve value: #StSpotter) ifNotNil: [ :cls | | panel update listener replace normalized |
	panel := cls compiledMethodAt: #addPreviewPanelTo: ifAbsent: [ nil ].
	update := cls compiledMethodAt: #queuedUpdateResultList ifAbsent: [ nil ].
	normalized := [ :text | text withLineEndings: String cr ].
	listener := 'self showPreview: selection selectedItem'.
	replace := normalized value: 'resultList presenters: presenters.
	selectedPresenter ifNotNil: [ resultList selectItem: selectedPresenter ]'.
	(panel notNil and: [ update notNil and: [
		(panel sourceCode includesSubstring: listener) and: [
		(panel sourceCode includesSubstring: '#updatingSpotterResults') not and: [
		(update sourceCode includesSubstring: 'self model isSearchFinished') and: [
		(normalized value: update sourceCode) includesSubstring: replace ] ] ] ] ]) ifTrue: [
		fix value: #StSpotter value: #addPreviewPanelTo:
			value: [ :source | source includesSubstring: listener ]
			value: (panel sourceCode copyReplaceAll: listener with:
				'(self propertyAt: #updatingSpotterResults ifAbsent: [ false ])
			ifFalse: [ self showPreview: selection selectedItem ]').
		fix value: #StSpotter value: #queuedUpdateResultList
			value: [ :source | (normalized value: source) includesSubstring: replace ]
			value: ((normalized value: update sourceCode) copyReplaceAll: replace with:
				'[ | previous |
	previous := resultList selectedItem.
	self propertyAt: #updatingSpotterResults put: true.
	[ resultList presenters: presenters.
	  selectedPresenter ifNotNil: [ resultList selectItem: selectedPresenter ] ]
		ensure: [ self removeProperty: #updatingSpotterResults ].
	(previewContainer notNil and: [ previous ~~ resultList selectedItem ])
		ifTrue: [ self showPreview: resultList selectedItem ] ] value') ] ].
