"An import runs in another process. The Intel VM can take more
than 100 ms to install the first model. Wait for that model before
updating the test browser. Keep the check for exactly one model."
fix value: #MiModelsBrowserTest value: #testHandleDropFileImportsModel
    value: [ :source | (source includesSubstring: '0.1 second wait') and: [
        source includesSubstring: 'browser handleDropFile: file' ] ]
    value: 'testHandleDropFileImportsModel
    | file started |
    file := self stModelFile.
    [ self assertEmpty: browser specModel entities.
      self settingNamed: #modelImportIsAutomatic setValue: true.
      browser handleDropFile: file.
      started := Time millisecondClockValue.
      [ MooseModel root isEmpty and: [ (Time millisecondsSince: started) < 5000 ] ]
          whileTrue: [ 10 milliSeconds wait ].
      browser updateList.
      self assert: browser specModel entities size equals: 1 ]
          ensure: [ file delete ]'.

"Form copies its bitmap and offset in postCopy. The browser can
color that copy without changing the original icon."

fix value: #'MiIconProvider' value: #iconForTag:
    value: [ :source | source includesSubstring: ']) deepCopy.' ]
    value: (((resolve value: #'MiIconProvider') >> #iconForTag:) sourceCode
        copyReplaceAll: ']) deepCopy.' with: ']) copy.').

"Avoid repeated deprecation notifications during layout."
#( #(BlSpace hasDirtyElements) #(BlElement hasChildren) #(HNode hasChildren)
    #(ToInnerFiniteListDataSourceManager hasFinalStepCommand)
    #(MiDuplicationCloneHierarchy buildEntityHierarchy) ) do: [ :entry |
    Smalltalk globals at: entry first ifPresent: [ :class |
        class methodDictionary at: entry last ifPresent: [ :method |
            fix value: entry first value: entry last
                value: [ :source | source includesSubstring: ' notEmpty' ]
                value: (method sourceCode copyReplaceAll: ' notEmpty' with: ' isNotEmpty') ] ] ].

"The layout can finish a pulse before the browser submits the map.
Wait for the first drawing before selecting its first box."
(Smalltalk globals includesKey: #MiArchitecturalRuntimeTest) ifTrue: [
    fix value: #MiArchitecturalRuntimeTest value: #selectInBlocMapBrowser:
        value: [ :source | (source includesSubstring: 'view := aBrowser view.') and: [
            source includesSubstring: 'view boxes first' ] ]
        value: 'selectInBlocMapBrowser: aBrowser
    | view node started |
    started := Time millisecondClockValue.
    aBrowser space deferAndSettle: [ view := aBrowser view ].
    [ view isNil and: [ (Time millisecondsSince: started) < 5000 ] ]
        whileTrue: [
            10 milliSeconds wait.
            aBrowser space deferAndSettle: [ view := aBrowser view ] ].
    self assert: view isNotNil description: ''The browser did not draw its map''.
    node := view nodeOf: view boxes first.
    aBrowser space deferAndSettle: [ view selectNodes: { node } ].
    ^ { node entity }' ].

"Use the command state when a browser has no settings, tags or
entities to propagate. Check delivery on the bus for browsers that
inherit the default follow and highlight checks."

fix value: #'MiAbstractBrowserTest' value: #testCanOpenSettings
    value: [ :source | source includesSubstring: 'browser hasSettings ifFalse: [ ^ self skip ].' ]
    value: 'testCanOpenSettings

	browser hasSettings ifFalse: [
		^ self deny: (MiSettingsCommand forSpecContext: browser) canBeExecuted ].

	"This should not raise an error"
	settingsWindow := browser openSettings'.

fix value: #'MiAbstractBrowserTest' value: #testSettingsClickCancel
    value: [ :source | source includesSubstring: 'browser hasSettings ifFalse: [ ^ self skip ].' ]
    value: 'testSettingsClickCancel

	browser hasSettings ifFalse: [
		^ self deny: (MiSettingsCommand forSpecContext: browser) canBeExecuted ].

	settingsWindow := browser openSettings.
	settingsWindow triggerCancelAction'.

fix value: #'MiAbstractBrowserTest' value: #testSettingsClickReset
    value: [ :source | source includesSubstring: 'browser hasSettings ifFalse: [ ^ self skip ].' ]
    value: 'testSettingsClickReset

	browser hasSettings ifFalse: [
		^ self deny: (MiSettingsCommand forSpecContext: browser) canBeExecuted ].

	settingsWindow := browser openSettings.
	settingsWindow presenter resetToDefault'.

fix value: #'MiAbstractBrowserTest' value: #testSettingsClickOK
    value: [ :source | source includesSubstring: 'browser hasSettings ifFalse: [ ^ self skip ].' ]
    value: 'testSettingsClickOK

	browser hasSettings ifFalse: [
		^ self deny: (MiSettingsCommand forSpecContext: browser) canBeExecuted ].

	settingsWindow := browser openSettings.
	settingsWindow triggerOkAction'.

fix value: #'MiAbstractBrowserTest' value: #assertFollowActionFor:
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'assertFollowActionFor: entities
	self assert: self bus logger mostRecentEntities identicalTo: entities.
	self assert: (self bus browsers includes: browser).
	self assert: browser receivingMode equals: MiFollowMode'.

fix value: #'MiAbstractBrowserTest' value: #assertHighlightActionFor:
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'assertHighlightActionFor: entities
	self assert: self bus logger mostRecentEntities identicalTo: entities.
	self assert: (self bus browsers includes: browser).
	self assert: browser receivingMode equals: MiHighlightMode'.

fix value: #'MiAbstractBrowserTest' value: #testPropagateToOtherBrowser
    value: [ :source | source includesSubstring: 'browser canPropagate ifFalse: [ self skip ].' ]
    value: 'testPropagateToOtherBrowser
	"checking that can propagate to another browser.
	MiExportBrowser for example"

	self receiveEntityToSelect.

	browser canPropagate ifFalse: [
		^ self deny: (MiPropagateMenuCommand forSpecContext: browser) canBeExecuted ].

	browser propagateToOtherBrowser: MiExportBrowser.

	otherBrowser := browser application browsers
		                detect: [ :br | br class = MiExportBrowser ]
		                ifNone: [ nil ].

	self assert: otherBrowser isNotNil.
	self
		assertCollection: otherBrowser miSelectedEntities
		hasSameElements: browser miSelectedItemToPropagate'.

fix value: #'MiAbstractBrowserTest' value: #testTagMenuListsTags
    value: [ :source | source includesSubstring: 'browser canTagEntities ifFalse: [ self skip ].' ]
    value: 'testTagMenuListsTags
	"The tags are defined in the ''current MooseModel''
	 To find this model, one of its entities need to be propagated to the browser
	 But some browsers expect a _collection_ of entities. for these one, the test must be redefined"
	| mooseModel |

	browser canTagEntities ifFalse: [
		^ self deny: (MiSelectTagCommand forSpecContext: browser) canBeExecuted ].

	mooseModel := FamixStModel new.
	self populateBrowser: mooseModel.

	self assert: browser tagList size equals: 0.
	mooseModel tagNamed: ''blah''.
	self assert: browser tagList size equals: 1'.

fix value: #'MiAbstractBrowserTest' value: #testSelectedTagSetAndGet
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'testSelectedTagSetAndGet
    | tag |
    browser canTagEntities ifFalse: [
		self deny: (MiTagCommand forSpecContext: browser) canBeExecuted.
		^ self assert: browser selectedTag isNil ].
	tag := FamixStModel new tagNamed: ''Example''.    browser selectedTag: tag.    self assert: browser selectedTag identicalTo: tag'.

fix value: #'MiCoUsageMapBrowserTest' value: #testSelectedTagSetAndGet
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'testSelectedTagSetAndGet

	| model entity entity2 tag |

	model := FamixRepTestModel new.
	tag := model tagNamed: ''aTag''.
	entity := FamixRepTestClass new
		          name: ''aClass'';
		          mooseModel: model;
		          yourself.
	entity2 := FamixRepTestClass new
		           name: ''anotherClass'';
		           mooseModel: model;
		           yourself.

	browser followEntities: {
			entity.
			entity2 }.
	browser selectedTag: tag.
	self assert: browser selectedTag equals: tag'.

fix value: #'MiCoUsageMapBrowserTest' value: #testSettingsClickCancel
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'testSettingsClickCancel

	self assert: browser specModel settings innerBoxExtractor equals: browser specModel settings defaultInnerBoxExtractor.

	settingsWindow := browser openSettings.
	self settingsInnerBoxExtractorListPresenter selectItem: MiCoInnerEntitiesClientClassesExtractor.

	self settingsCloseButtonPresenter click.

	self assert: browser specModel settings innerBoxExtractor equals: MiCoInnerEntitiesAttributeAccessExtractor'.

fix value: #'MiTagCreationPresenterTest' value: #testIsConsumerOfFQAbstractQuery
    value: [ :source | source includesSubstring: 'self skip: #TODO.' ]
    value: 'testIsConsumerOfFQAbstractQuery



	self assert:
		((browser application consumersOf: FQAbstractQuery) anySatisfy: [ :elt |
			 elt = creationForm ])'.

fix value: #'MiAbstractBrowserTest' value: #testHighlightEntities
    value: [ :source | source includesSubstring: 'self mooseObjects do: [ :mooseObject |' ]
    value: 'testHighlightEntities

	browser privateReceivingMode: MiHighlightMode.
	self mooseObjects do: [ :each |
            | mooseObject |
            mooseObject := each isCollection ifTrue: [ each ] ifFalse: [ { each } ].
			self application miPropagate: mooseObject.
			self assertHighlightActionFor: mooseObject ]'.

fix value: #'MiCoUsageMapBrowser' value: #openSettings
    value: [ :source | source includesSubstring: 'settings: specModel settings;' ]
    value: 'openSettings
    ^ MiCoUsageMapSettingsPresenter new
        settings: specModel settings copy;
        specModel: specModel;
        openDialog'.

add value: #'MiCoUsageMapSettings' value: #postCopy value: 'copying' value:
'postCopy
    super postCopy.
    properties := properties copy'.

fix value: #'MiCoUsageMapSettingsPresenter' value: #initializeDialogWindow:
    value: [ :source | source includesSubstring: 'settings innerBoxExtractor: lstInnerBoxExtractor selectedItem.' ]
    value: 'initializeDialogWindow: aDialog
    aDialog
        addButton: ''Reset'' do: [ :dialog | self resetToDefault ];
        addButton: ''Cancel'' do: [ :dialog | dialog close ];
        addButton: ''Apply'' do: [ :dialog |
            specModel settings
                innerBoxExtractor: settings innerBoxExtractor;
                innerBoxScaleType: settings innerBoxScaleType;
                thresholdPercent: settings thresholdPercent;
                innerBoxRange: settings innerBoxRange.
            specModel refreshVisualization.
            dialog close ]'.

add value: #'MiCoUsageMapSettingsPresenter' value: #resetToDefault value: 'private' value:
'resetToDefault
    settings reset.
    lstInnerBoxExtractor selectItem: settings innerBoxExtractor.
    innerBoxWidthScale selectItem: settings innerBoxScaleType.
    threshold setValue: settings thresholdPercent.
    rangeInnerWidth setValue: settings innerBoxRange'.

fix value: #'MiCoUsageMapBrowserTest' value: #settingsResetButtonPresenter
    value: [ :source | source includesSubstring: '^nil' ]
    value: 'settingsResetButtonPresenter
    ^ settingsWindow buttons detect: [ :button | button label = ''Reset'' ]'.

fix value: #'MiCoUsageMapBrowserTest' value: #testSettingsClickReset
    value: [ :source | source includesSubstring: 'Blah' ]
    value: 'testSettingsClickReset
    | settings list |
    settings := browser specModel settings.
    settings innerBoxExtractor: MiCoInnerEntitiesClientClassesExtractor.
    settingsWindow := browser openSettings.
    list := self settingsInnerBoxExtractorListPresenter.
    self assert: list selectedItem equals: MiCoInnerEntitiesClientClassesExtractor.
    self settingsResetButtonPresenter click.
    self assert: list selectedItem equals: settings defaultInnerBoxExtractor.
    self assert: settings innerBoxExtractor equals: MiCoInnerEntitiesClientClassesExtractor.
    self settingsApplyButtonPresenter click.
    self assert: settings innerBoxExtractor equals: settings defaultInnerBoxExtractor'.

fix value: #'MiTagBrowser' value: #createTag
    value: [ :source | source includesSubstring: '^MiTagCreationPresenter new' ]
    value: 'createTag
    | form |
    form := MiTagCreationPresenter new tagBrowser: self; yourself.
    form open.
    application registerConsumer: form for: FQAbstractQuery.
    form window whenClosedDo: [ application unregisterConsumer: form ].
    ^ form'.

add value: #'MiBlAbstractMapBrowser' value: #showLoadingMessage value: 'private' value:
'showLoadingMessage
    self space root
        removeChildren;
        addChild: (BlTextElement new text: ''Loading...'' asRopedText; yourself)'.

fix value: #'MiBlAbstractMapBrowser' value: #runVisualization
    value: [ :source | source includesSubstring: 'tree := self buildTree.' ]
    value: 'runVisualization
    | tree |
    self space defer: [ self showLoadingMessage ].
    tree := self buildTree.
    self space defer: [ self showTree: tree ]'.

fix value: #'MiBlArchitecturalMapBrowserTest' value: #testShowLoadingMessage
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'testShowLoadingMessage
    browser space deferAndSettle: [
        browser showLoadingMessage.
        self assert: browser space root children first text asString equals: ''Loading...'' ].
    browser followEntities: { entity1. entity2 }.
    browser space deferAndSettle: [
        self assert: browser space root children first identicalTo: browser view viewport ]'.

fix value: #'MiInspectorBrowserTest' value: #testNavigationTabIsSorted
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'testNavigationTabIsSorted

	| entity |

	entity := FamixStClass new.
	entity addAttribute: FamixStAttribute new.
	entity addMethod: FamixStMethod new.
	entity addComment: FamixStComment new.
	entity typeContainer: FamixStPackage new.

	browser followEntities: { entity }.

	[ | names |
    names := (self inspectorNavigationTab roots collect: #key) asArray.
    self assert: (names includesAll: #(attributes comments methods typeContainer)).
    self assert: names equals: names sorted ] value'.

fix value: #'MiArchitectureRulesTest' value: #testOnlyTheRoassalFrontEndUsesRoassal
    value: [ :source | source includesSubstring: 'self skip: ''Need to finish separating Roassal from MooseIDE''.' ]
    value: 'testOnlyTheRoassalFrontEndUsesRoassal
	"Only the Roassal front-end (see #roassalFrontEnd module in `MiArchitectureModulesResource`) uses Roassal (see #roassalLibrary module in `MiArchitectureModulesResource`), so that MooseIDE can load without Roassal with the Bloc front-end.
	onlyCan: any entity of the model outside #roassalFrontEnd that refers to a Roassal class or subclasses is a violation.
	Only references and inheritance are checked: invocations are not reliable in Smalltalk, a message send links to every method with that selector.
	An extension method is in the module of the package defining it: an extension method of a Roassal or Hierarchical class defined in a MooseIDE package is in that package''s module.
	If failing, #violations are found in the debugger"



	self assertRule: ((self roassalFrontEndModule onlyCan reference: self roassalLibraryModule)
		description: ''Something outside RoassalFrontEnd references Roassal'').

	self assertRule: ((self roassalFrontEndModule onlyCan inherit: self roassalLibraryModule)
		description: ''Something outside RoassalFrontEnd inherits from Roassal'')'.

"Move the Roassal presenters, menu items and extensions to their
front end. Keep the architecture rule and its module definitions."
#(MiSelection MiAbstractVisualization MiAbstractHierarchicalVisualization
  MiAbstractHierarchicalMapBuilder MiNodeStyler HMiPropagateMenuItem
  HSelectRelatedMenuItem HUnselectRelatedMenuItem HUpdateTagsMenuItem
  HMiInspectMenuItem HDefaultStyleWithTags RSAbstractTextAttribute
  RSAttributedText RSAttributedTextExamples RSForgroundColorEmphasisAttribute
  RSLineResult RSLinkEmphasisAttribute RSTagEmphasisAttribute) do: [ :name |
    Smalltalk globals at: name ifPresent: [ :class |
        (class packageName beginsWith: 'MooseIDE-') ifTrue: [
            class package: 'MooseIDE-Roassal' ] ] ].
HMiPropagateMenuItemTest package: 'MooseIDE-Roassal-Tests'.
#('MooseIDE-Core' 'MooseIDE-Visualization' 'MooseIDE-Famix') do: [ :name |
    (MiAbstractBrowser packageOrganizer packageNamed: name) extensionMethods copy do: [ :method |
        | target |
        target := method methodClass instanceSide packageName.
        ((target beginsWith: 'Hierarchical') or: [ target beginsWith: 'Roassal' ]) ifTrue: [
            method methodClass classify: method selector under: '*MooseIDE-Roassal' ] ] ].
