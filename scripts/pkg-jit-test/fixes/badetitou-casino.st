"Recent Famix releases use FamixJavaAccess."
(Smalltalk globals includesKey: #FAMIXAccess) ifFalse: [
    fix value: #CSNWidget value: #variable
        value: [ :source | source includesSubstring: 'isKindOf: FAMIXAccess' ]
        value: 'variable
    | action |
    action := self affectedActions.
    ^ (action isKindOf: FamixJavaAccess)
        ifTrue: [ action variable ]
        ifFalse: [ action ]' ].

"Moose preserves the group when a query returns associations."
fix value: #'CSNMultiValueDictionary class' value: #newFrom:
    value: [ :source | source includesSubstring: 'aDict associationsDo:' ]
    value: ((CSNMultiValueDictionary class >> #newFrom:) sourceCode
        copyReplaceAll: 'aDict associationsDo:'
        with: '((aDict isKindOf: MooseAbstractGroup)
            ifTrue: [ aDict asArray ]
            ifFalse: [ aDict ]) associationsDo:').

"Famix uses the Java package separator in qualified names."
(FamixJavaAttribute canUnderstand: #typing:) ifTrue: [
    { CSNWebModelJava -> #(widgetNamespaces gwtWidgetNamespace addWidgetsActions).
      CSNWebModelJavaAddParentFromSourceTest ->
        (CSNWebModelJavaAddParentFromSourceTest selectors select: [ :selector |
            selector beginsWith: 'prepare' ]) } do: [ :pair |
        pair value do: [ :selector |
            fix value: pair key name value: selector
                value: [ :source | source includesSubstring: '::' ]
                value: ((pair key >> selector) sourceCode
                    copyReplaceAll: '::' with: '.') ] ] ].

fix value: #'CSNWebModelJava' value: #getClassNamed:
    value: [ :source | source includesSubstring: 'a mooseName = aClassName' ]
    value: (((resolve value: #'CSNWebModelJava') >> #getClassNamed:) sourceCode
        copyReplaceAll: 'a mooseName = aClassName' with: 'a mooseName = aClassName or: [ a mooseName = (aClassName copyReplaceAll: ''::'' with: ''.'') ]').

fix value: #'CSNBuModelImporterCreateDTOTest' value: #famixModel
    value: [ :source | source includesSubstring: 'declaredType: integerPrimitiveType' ]
    value: (((resolve value: #'CSNBuModelImporterCreateDTOTest') >> #famixModel) sourceCode
        copyReplaceAll: 'declaredType: integerPrimitiveType' with: 'typing: ((self createInFamixModel: FamixJavaEntityTyping)
            declaredType: integerPrimitiveType; yourself)').

"Famix attaches the type arguments to a typing association. Read the
arguments for that use of the class. A class can have several uses."
(Smalltalk globals includesKey: #FamixJavaParameterizedType) ifFalse: [
    add value: #CSNBuModelImporter value: #argumentsOf: value: 'importing'
        value: 'argumentsOf: aType
    (aType respondsTo: #concretizations) ifTrue: [
        ^ aType concretizations asArray collect: #typeArgument ].
    ^ aType arguments'.
    add value: #CSNBuModelImporter value: #classOf: value: 'importing'
        value: 'classOf: aType
    ^ (aType respondsTo: #concretizations)
        ifTrue: [ aType declaredType ]
        ifFalse: [ aType ]'.
    #(importCollectionType: importSetType: importDictionaryType:) do: [ :selector |
        | source |
        source := (CSNBuModelImporter >> selector) sourceCode.
        source := source copyReplaceAll: 'aClass arguments' with: '(self argumentsOf: aClass)'.
        #('source: aClass' 'buildDefaultDtoFrom: aClass' 'aClass typedEntities' 'aClass isStub') do: [ :fragment |
            source := source copyReplaceAll: fragment
                with: (fragment copyReplaceAll: 'aClass' with: '(self classOf: aClass)') ].
        fix value: #CSNBuModelImporter value: selector
            value: [ :original | original includesSubstring: 'aClass arguments' ]
            value: source ].
    #(testImportCollectionType testImportCollectionTypeWithoutArgument
        testImportSetType testImportSetTypeWithoutArguments
        testImportDictionaryType testImportDictionaryTypeWithoutArgument) do: [ :selector |
        | source |
        source := (CSNBuModelImporterTest >> selector) sourceCode.
        source := source copyReplaceAll: 'FamixJavaParameterizedType' with: 'FamixJavaParametricClass'.
        #('List' 'Map' 'Set') do: [ :name |
            | assignment |
            assignment := 'name: ', name printString, '.'.
            source := source copyReplaceAll: assignment with: assignment,
                ' sourceClass := (self createInFamixModel: FamixJavaParametricEntityTyping)
                    declaredType: sourceClass; yourself.' ].
        #('argument' 'argument2') do: [ :arg |
            source := source copyReplaceAll: 'sourceClass addArgument: ', arg, '.'
                with: 'sourceClass addConcretization: ((self createInFamixModel: FamixJavaConcretization)
                    typeArgument: ', arg, '; yourself).' ].
        source := (source copyReplaceAll: 'sourceClass typedEntities: (Array with:' with: 'sourceClass typedEntity:')
            copyReplaceAll: 'attr''))).' with: 'attr'')).'.
        fix value: #CSNBuModelImporterTest value: selector
            value: [ :original | original includesSubstring: 'FamixJavaParameterizedType' ]
            value: source ] ].

"The Java visitor includes the metamodel name in the selector."
#(Class Enum Interface Parameter PrimitiveType Type) do: [ :kind |
    | selector modern |
    selector := ('visit', kind, ':') asSymbol.
    modern := ('visitFamixJava', kind, ':') asSymbol.
    (CSNBuModelImporter includesSelector: selector) ifTrue: [
        add value: #CSNBuModelImporter value: modern value: 'visiting'
            value: modern, ' entity
    ^ self ', selector, ' entity' ] ].

fix value: #'CSNWidgetFactoryAngular' value: #createPageFromXMLElement:
    value: [ :source | source includesSubstring: 'abstractHomePhase subclassHierarchy first mooseName' ]
    value: (((resolve value: #'CSNWidgetFactoryAngular') >> #createPageFromXMLElement:) sourceCode
        copyReplaceAll: 'abstractHomePhase subclassHierarchy first mooseName' with: 'abstractHomePhase subclassHierarchy first mooseName copyReplaceAll: ''.'' with: ''::''').

"Only named entities have the stub flag. Keep it on the method that
owns the invocations. Preserve the source anchors and positions."
(FamixJavaIndexedFileAnchor canUnderstand: #isStub:) ifFalse: [
    | selector source |
    selector := #testGetWidgetContainerOfWidgetWithoutAffectation.
    source := (CSNWebModelJavaLinkWidgetWithoutAffectationTest >> selector) sourceCode.
    fix value: #CSNWebModelJavaLinkWidgetWithoutAffectationTest value: selector
        value: [ :original | original includesSubstring: 'FamixJavaIndexedFileAnchor' ]
        value: ((source copyFrom: 1 to: (source indexOfSubCollection: 'invocationSonAnchor :=' ) - 1) ,
            ((source copyFrom: (source indexOfSubCollection: 'invocationSonAnchor :=') to: source size)
                copyReplaceAll: 'isStub: true;' with: '')) ].

"Translate the old Java constructor records before importing the fixture.
Famix now represents constructors with a separate class."
(Smalltalk globals includesKey: #FamixJavaInitializer) ifTrue: [
    add value: #CSNWebModelJavaAddParentFromSourceTest value: #javaModelStreamFrom:
        value: 'resources' value: 'javaModelStreamFrom: stream
    | entities |
    entities := STONJSON fromString: (stream contents copyReplaceAll: '',}'' with: ''}'').
    entities do: [ :entity |
        ((entity at: ''FM3'') = ''Famix-Java-Entities.Method'' and: [
            (entity at: ''kind'' ifAbsent: [ nil ]) = ''constructor'' or: [
                (entity at: ''name'') = ''<Initializer>'' ] ]) ifTrue: [
            entity at: ''FM3'' put: ''Famix-Java-Entities.Initializer''.
            entity removeKey: ''kind'' ifAbsent: [ ] ] ].
    "Fame requires the metamodel and identifier before the other fields."
    ^ (STONJSON toString: (entities collect: [ :item |
        | record |
        record := OrderedDictionary new.
        record at: ''FM3'' put: (item removeKey: ''FM3'').
        record at: ''id'' put: (item removeKey: ''id'').
        item associationsDo: [ :pair | record add: pair ].
        record ])) readStream'.
    fix value: #CSNWebModelJavaAddParentFromSourceTest value: #setUp
        value: [ :source | source includesSubstring: 'importFromJSONStream: stream' ]
        value: ((CSNWebModelJavaAddParentFromSourceTest >> #setUp) sourceCode
            copyReplaceAll: 'importFromJSONStream: stream'
            with: 'importFromJSONStream: (self javaModelStreamFrom: stream)') ].
