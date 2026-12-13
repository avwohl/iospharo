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
