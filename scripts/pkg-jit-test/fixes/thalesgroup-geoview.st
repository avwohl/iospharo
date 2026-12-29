(BlHeadlessHost respondsTo: #default) ifTrue: [
    fix value: #GeoViewAbstractElementTest value: #setUp
        value: [ :source | source includesSubstring: 'BlHeadlessHost new' ]
        value: ((GeoViewAbstractElementTest >> #setUp) sourceCode
            copyReplaceAll: 'BlHeadlessHost new' with: 'BlHeadlessHost default') ].

(BlSpace canUnderstand: #settle) ifTrue: [
    fix value: #GeoViewAbstractElementTest value: #setUp
        value: [ :source | source includesSubstring: 'container forceLayout' ]
        value: (((GeoViewAbstractElementTest >> #setUp) sourceCode
            copyReplaceAll: 'container forceLayout' with: 'space extent: self geoViewSize; show')
            copyReplaceAll: 'space pulse' with: 'space settle').
    add value: #GeoViewAbstractElementTest value: #tearDown value: 'running' value:
'tearDown
    [ space ifNotNil: [ space close ] ] ensure: [ super tearDown ]' ].

"Wait for the last batch and the layout before you compare model sizes."
(TKTFuture canUnderstand: #waitForCompletion:) ifTrue: [
    fix value: #GeoViewElementTest value: #testCreateUpdateRemoveObjects
        value: [ :source | source includesSubstring: 'updateTask stop.' ]
        value: (((GeoViewElementTest >> #testCreateUpdateRemoveObjects) sourceCode
            copyReplaceAll: 'updateTask stop.
	uiTask stop.
	spacePulseTask stop.'
            with: '{ updateTask stop. uiTask stop. spacePulseTask stop }
        do: [ :future | future waitForCompletion: 2 seconds ].')
            copyReplaceAll: '2 seconds wait.' with: 'space settle.') ].

"A projection update can put deleted shapes back into the graphic model.
Keep the display lock until the graphic model has used the snapshot."
fix value: #GeoViewDomainObjectsLayer value: #updateModel:
    value: [ :source | (source includesSubstring: 'datas := self displayModel getDatas].')
        and: [ source includesSubstring: 'self updateDShapes: dShapes' ] ]
    value: 'updateModel: aContext
    super updateModel: aContext.
    self isVisible ifFalse: [ ^ self ].
    self displayModelMutex critical: [
        | datas shapes |
        datas := self displayModel getDatas.
        aContext isProjectionChanges
            ifTrue: [ shapes := datas select: [ :each | each hasUserComputing ] ]
            ifFalse: [
                self dShapesWaitingToBeUpdated ifNotEmpty: [ :pending |
                    datas do: [ :each | pending at: each key ifAbsentPut: [ each ] ].
                    datas := pending values.
                    self dShapesWaitingToBeUpdated: nil ].
                shapes := datas collect: [ :each |
                    each isComposite ifTrue: [ each updateChildrenInDepth ].
                    each ] ].
        self updateDShapes: shapes ]'.
