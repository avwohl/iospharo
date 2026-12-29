"EpLog can return an Array for references and an OrderedCollection for entries."
fix value: #AIAEpLogTest value: #testEntriesForAll
    value: [ :source | source includesSubstring: 'entriesForAll: references) equals: entries' ]
    value: ((AIAEpLogTest >> #testEntriesForAll) sourceCode
        copyReplaceAll: 'entriesForAll: references) equals: entries'
        with: 'entriesForAll: references) asArray equals: entries asArray').

"The fallback only lists Mistral. Use the provider examples from
the package tests. No provider credentials belong in the image."
AIAiliensFile current: (AIAiliensFile fromString: '# MistralApi
- codestral-latest
- mistral-large-latest
# ClaudeApi
- claude-haiku-4-5-20251001
- claude-opus-5
# GeminiApi
- gemini-pro
# OpenAIApi
- gpt-5.5
- gpt-6-luna low medium high
- gpt-6-astra low medium high xhigh max
# OllamaApi
- llama3.2').
AilienApi provider: MistralApi.
MistralApi defaultModel: 1.

"The configuration already checks that each class is a provider.
Test providers can belong to a separate package."
fix value: #'AilienApi class' value: #providers
    value: [ :source | source includesSubstring: 'cls package name' ]
    value: 'providers
    | configuration |
    configuration := AIAiliensFile current.
    ^ (configuration providerNames collect: [ :name |
        configuration providerClassFor: name ]) select: [ :provider |
            provider package name = ''AIActions'' or: [
                provider name = #AIAiliensTestApi ] ]'.
fix value: #AIAProvidersPresenter value: #setWindowTitle
    value: [ :source | source includesSubstring: 'window title: AilienApi info' ]
    value: 'setWindowTitle
    window ifNotNil: [ window title: AilienApi info ]'.

"Keep one registration per history. The limit applies only to empty,
untitled drafts. Never remove a conversation or a saved file."
fix value: #AIAHistory value: #includeInHistories
    value: [ :source | source includesSubstring: 'Histories add: self.' ]
    value: 'includeInHistories
    | drafts |
    Histories ifNil: [ self class clearHistories ].
    (Histories identityIncludes: self) ifTrue: [ ^ self ].
    Histories add: self.
    drafts := Histories select: [ :each |
        (each instVarNamed: #fileStore) isNil and: [ each title isNil and: [ each messages isEmpty and: [
            each firstRoles isEmpty and: [ each lastRoles isEmpty and: [
                each preHistories isEmpty ] ] ] ] ] ].
    drafts size > 25 ifTrue: [ Histories remove: drafts first ].
    SystemAnnouncer uniqueInstance announce: AIAHistoriesChanged new'.

"Use the test directory for the channel archive."
fix value: #'AIAYouTubeUI class' value: #channelDictionary
    value: [ :source | source includesSubstring: '/Users/kasper/' ]
    value: 'channelDictionary
    ^ (FileSystem disk workingDirectory / ''YouTube'') fullName, FileSystem disk delimiter asString'.

fix value: #'AIAHistoryPresenterTest' value: #testSelectedHistoryDisplaysCompleteConversation
    value: [ :source | source includesSubstring: '[LLM] MistralApi: codestral-latest' ]
    value: (((resolve value: #'AIAHistoryPresenterTest') >> #testSelectedHistoryDisplaysCompleteConversation) sourceCode
        copyReplaceAll: '[LLM] MistralApi: codestral-latest' with: '[LLM] codestral-latest@MistralApi').

fix value: #'AIAHistoryPresenterTest' value: #testSaveButtonWritesSelectedHistory
    value: [ :source | source includesSubstring: 'directory := history fileStore rootDirectory.' ]
    value: (((resolve value: #'AIAHistoryPresenterTest') >> #testSaveButtonWritesSelectedHistory) sourceCode
        copyReplaceAll: 'directory := history fileStore rootDirectory.' with: 'self assert: FileLocator home resolve equals: FileSystem disk workingDirectory.
    directory := FileLocator home / ''Downloads''.
    directory ensureCreateDirectory.').

"Report errors from the worker to the caller. The caller would
otherwise wait for a response until the timeout."
[ | method |
    method := (AIAHistory >> #getResponse) sourceCode.
    ((method includesSubstring: '| aiProcess secs |') and: [
        (method includesSubstring: 'aiProcess := [') and: [
            (method includesSubstring: '] newProcess.') and: [
                method includesSubstring: '1 to: secs * 2 do: [ :each |' ] ] ]) ifTrue: [
        method := method copyReplaceAll: '| aiProcess secs |' with: '| aiProcess secs failure |'.
        method := method copyReplaceAll: 'aiProcess := [' with: 'aiProcess := [ ['.
        method := method copyReplaceAll: '] newProcess.'
            with: '] on: Error do: [ :error | failure := error messageText ] ] newProcess.'.
        method := method copyReplaceAll: '1 to: secs * 2 do: [ :each |'
            with: '1 to: secs * 2 do: [ :each |
                                failure ifNotNil: [ self error: failure ].'.
        fix value: #AIAHistory value: #getResponse
            value: [ :source | source includesSubstring: '| aiProcess secs |' ]
            value: method ] ] value.

"A provider must exist in the image and be absent from the file.
GrokApi still ships with this package. TogetherApi moved to the archive."

fix value: #'AIAProvidersPresenterTest' value: #testRefreshShowsOnlyProvidersListedInFile
    value: [ :source | source includesSubstring: '#TogetherApi' ]
    value: (((resolve value: #'AIAProvidersPresenterTest') >> #testRefreshShowsOnlyProvidersListedInFile) sourceCode
        copyReplaceAll: '#TogetherApi' with: '#GrokApi').

"Test the current class names. The comment check needs a method
that has a comment. Check the complete name of that method."

fix value: #'AIASourceCodeBuilderTest' value: #testClassHeaderForSuperOn
    value: [ :source | source includesSubstring: 'AIABuilder' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testClassHeaderForSuperOn) sourceCode
        copyReplaceAll: 'AIABuilder' with: 'Object').

fix value: #'AIASourceCodeBuilderTest' value: #testForTagIn
    value: [ :source | source includesSubstring: 'MistralApiWithTools' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testForTagIn) sourceCode
        copyReplaceAll: 'MistralApiWithTools' with: 'MistralApi').

fix value: #'AIASourceCodeBuilderTest' value: #testSystemForMethodUsedIn
    value: [ :source | source includesSubstring: 'AIASourceCodeBuilder >> #forMethod:' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testSystemForMethodUsedIn) sourceCode
        copyReplaceAll: 'AIASourceCodeBuilder >> #forMethod:' with: 'AIASourceCode >> #forMethod:').

fix value: #'AIASourceCodeBuilderTest' value: #testclassHeaderForSuperOn
    value: [ :source | source includesSubstring: '#methodNameAndCommentFor:in:' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testclassHeaderForSuperOn) sourceCode
        copyReplaceAll: '#methodNameAndCommentFor:in:' with: '#forMethod:').

fix value: #'AIASourceCodeBuilderTest' value: #testclassHeaderForSuperOn
    value: [ :source | source includesSubstring: 'Method: AIASourceCodeBuilder>>#forMethod:' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testclassHeaderForSuperOn) sourceCode
        copyReplaceAll: 'Method: AIASourceCodeBuilder>>#forMethod:' with: 'Method: AIASourceCode>>#forMethod:').

fix value: #'AIASourceCodeBuilderTest' value: #testmethodNameAndCommentForIn
    value: [ :source | source includesSubstring: '#methodNameAndCommentFor:in:' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testmethodNameAndCommentForIn) sourceCode
        copyReplaceAll: '#methodNameAndCommentFor:in:' with: '#forMethod:').

fix value: #'AIASourceCodeBuilderTest' value: #testmethodNameAndCommentForIn
    value: [ :source | source includesSubstring: 'Method: AIASourceCodeBuilder>>#forMethod:' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testmethodNameAndCommentForIn) sourceCode
        copyReplaceAll: 'Method: AIASourceCodeBuilder>>#forMethod:' with: 'Method: AIASourceCode>>#forMethod:').

"Set the package boundary before the traversal. Retain the check
for both the superclass and the methods on its class side."

fix value: #'AIASourceCodeBuilderTest' value: #testForSuperClassesOf
    value: [ :source | source includesSubstring: 'stream := builder forSuperClassesOf:' ]
    value: (((resolve value: #'AIASourceCodeBuilderTest') >> #testForSuperClassesOf) sourceCode
        copyReplaceAll: 'stream := builder forSuperClassesOf:' with: 'builder instVarNamed: #sourcePackage put: AIAPackageComment package name.
	stream := builder forSuperClassesOf:').

fix value: #'AIASourceCodeBuilderAITest_G1' value: #testForTagsLike
    value: [ :source | source includesSubstring: '## Class: AIASourceCodeBuilder class' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_G1') >> #testForTagsLike) sourceCode
        copyReplaceAll: '## Class: AIASourceCodeBuilder class' with: '## Class: AIASourceCode class').

fix value: #'AIASourceCodeBuilderAITest_G1' value: #testMethodNameAndCommentForIn
    value: [ :source | source includesSubstring: 'Method: AIASourceCodeBuilder>>' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_G1') >> #testMethodNameAndCommentForIn) sourceCode
        copyReplaceAll: 'Method: AIASourceCodeBuilder>>' with: 'Method: AIASourceCode>>').

fix value: #'AIASourceCodeBuilderAITest_02' value: #testMethodNameAndCommentForIn01
    value: [ :source | source includesSubstring: '''Method: methodNameAndCommentFor:in:''' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_02') >> #testMethodNameAndCommentForIn01) sourceCode
        copyReplaceAll: '''Method: methodNameAndCommentFor:in:''' with: '''Method: AIASourceCode>>#methodNameAndCommentFor:in:''').

fix value: #'AIASourceCodeBuilderAITest_02' value: #testMethodNameAndCommentForIn01
    value: [ :source | source includesSubstring: '''Method: =''' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_02') >> #testMethodNameAndCommentForIn01) sourceCode
        copyReplaceAll: '''Method: =''' with: '''Method: Object>>#=''').

"The type predicate takes one argument. Pass its result to assert:."

fix value: #'AIASourceCodeBuilderAITest_02' value: #testInitialize02
    value: [ :source | source includesSubstring: 'self assert: (refAIASourceCode instVarNamed: #response) isKindOf: WriteStream.' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_02') >> #testInitialize02) sourceCode
        copyReplaceAll: 'self assert: (refAIASourceCode instVarNamed: #response) isKindOf: WriteStream.' with: 'self assert: ((refAIASourceCode instVarNamed: #response) isKindOf: WriteStream).').

fix value: #'AIASourceCodeBuilderAITest_02' value: #testInitialize02
    value: [ :source | source includesSubstring: 'self assert: (refAIASourceCode instVarNamed: #classList) isKindOf: Set.' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_02') >> #testInitialize02) sourceCode
        copyReplaceAll: 'self assert: (refAIASourceCode instVarNamed: #classList) isKindOf: Set.' with: 'self assert: ((refAIASourceCode instVarNamed: #classList) isKindOf: Set).').

fix value: #'AIASourceCodeBuilderAITest_02' value: #testInitialize03
    value: [ :source | source includesSubstring: 'self assert: (refAIASourceCode instVarNamed: #response) isKindOf: WriteStream.' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_02') >> #testInitialize03) sourceCode
        copyReplaceAll: 'self assert: (refAIASourceCode instVarNamed: #response) isKindOf: WriteStream.' with: 'self assert: ((refAIASourceCode instVarNamed: #response) isKindOf: WriteStream).').

fix value: #'AIASourceCodeBuilderAITest_02' value: #testInitialize03
    value: [ :source | source includesSubstring: 'self assert: (refAIASourceCode instVarNamed: #classList) isKindOf: Set.' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_02') >> #testInitialize03) sourceCode
        copyReplaceAll: 'self assert: (refAIASourceCode instVarNamed: #classList) isKindOf: Set.' with: 'self assert: ((refAIASourceCode instVarNamed: #classList) isKindOf: Set).').

"Lynx centers headings at half the display width. A width of 1000
adds almost 500 spaces to each short heading in the prompt."

fix value: #'ApiToolWebReader' value: #lynxReadUrl:
    value: [ :source | source includesSubstring: ' -dump -width=1000' ]
    value: (((resolve value: #'ApiToolWebReader') >> #lynxReadUrl:) sourceCode
        copyReplaceAll: ' -dump -width=1000' with: ' -dump -width=100').

fix value: #'AIASourceCodeBuilderAITest_G1' value: #testForSuperClassesOf
    value: [ :source | source includesSubstring: 'sourcePackage: ''Kernel''.' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_G1') >> #testForSuperClassesOf) sourceCode
        copyReplaceAll: 'sourcePackage: ''Kernel''.' with: 'instVarNamed: #sourcePackage put: Magnitude package name.').

fix value: #'AIASourceCodeBuilderAITest_G1' value: #testForSuperClassesOf
    value: [ :source | source includesSubstring: 'classList: OrderedCollection new.' ]
    value: (((resolve value: #'AIASourceCodeBuilderAITest_G1') >> #testForSuperClassesOf) sourceCode
        copyReplaceAll: 'classList: OrderedCollection new.' with: 'instVarNamed: #classList put: Set new.').

"Use the package and stream of the current source generator."

fix value: #'AI_PackagesAsOllamaSystemTest' value: #testClassesInPackage
    value: [ :source | source includesSubstring: 'instVarNamed: #responce put:' ]
    value: (((resolve value: #'AI_PackagesAsOllamaSystemTest') >> #testClassesInPackage) sourceCode
        copyReplaceAll: 'instVarNamed: #responce put:' with: 'response:').

fix value: #'AI_PackagesAsOllamaSystemTest' value: #testMethodsFor
    value: [ :source | source includesSubstring: 'instVarNamed: #responce put:' ]
    value: (((resolve value: #'AI_PackagesAsOllamaSystemTest') >> #testMethodsFor) sourceCode
        copyReplaceAll: 'instVarNamed: #responce put:' with: 'response:').

fix value: #'AI_PackagesAsOllamaSystemTest' value: #testInstanceVariablesFor
    value: [ :source | source includesSubstring: 'instVarNamed: #responce put:' ]
    value: (((resolve value: #'AI_PackagesAsOllamaSystemTest') >> #testInstanceVariablesFor) sourceCode
        copyReplaceAll: 'instVarNamed: #responce put:' with: 'response:').

fix value: #'AI_PackagesAsOllamaSystemTest' value: #testClassesInPackage
    value: [ :source | source includesSubstring: 'RPackageSet named: ''AI-OllamaKasper''' ]
    value: (((resolve value: #'AI_PackagesAsOllamaSystemTest') >> #testClassesInPackage) sourceCode
        copyReplaceAll: 'RPackageSet named: ''AI-OllamaKasper''' with: 'AIASourceCode package').

fix value: #'AI_PackagesAsOllamaSystemTest' value: #testClassesInPackage
    value: [ :source | source includesSubstring: 'classNames := package classes' ]
    value: (((resolve value: #'AI_PackagesAsOllamaSystemTest') >> #testClassesInPackage) sourceCode
        copyReplaceAll: 'classNames := package classes' with: 'classNames := package definedClasses').

fix value: #'AI_PackagesAsOllamaSystemTest' value: #testFor
    value: [ :source | source includesSubstring: '''AI-OllamaKasper''' ]
    value: (((resolve value: #'AI_PackagesAsOllamaSystemTest') >> #testFor) sourceCode
        copyReplaceAll: '''AI-OllamaKasper''' with: 'AIASourceCode package name').

fix value: #'AI_PackagesAsOllamaSystemTest' value: #testFor
    value: [ :source | source includesSubstring: '## Class: AI_PackagesAsOllamaSystem' ]
    value: (((resolve value: #'AI_PackagesAsOllamaSystemTest') >> #testFor) sourceCode
        copyReplaceAll: '## Class: AI_PackagesAsOllamaSystem' with: '## Class: AIASourceCode').

"The class definition and comment can span several lines. Check
all five fields without a fixed line number or a method sort order."
fix value: #AI_PackagesAsOllamaSystemTest value: #testForClass
    value: [ :source | source includesSubstring: 'resourse fifth' ]
    value: 'testForClass
    | lines |
    lines := (AIASourceCode new forClass: RxParser) lines.
    self assert: (lines first beginsWith: ''## Class: RxParser'').
    #(''### Instance variables:'' ''### Methods for RxParser:''
      ''#### Protocol:'' ''parse:'') do: [ :field |
        self assert: (lines anySatisfy: [ :line | line beginsWith: field ]) ]'.

"Heap>>array exposes the backing store. The public conversion
asArray copies its live elements. Check both contracts."
fix value: #HeapAITest value: #testArray
    value: [ :source | source includesSubstring: 'result isKindOf: Heap' ]
    value: 'testArray
    | result |
    self assert: (refHeap array isKindOf: Array).
    self assert: refHeap asArray isEmpty.
    refHeap add: 5; add: 3; add: 8; add: 1; add: 9.
    result := refHeap asArray.
    self assert: (result isKindOf: Array).
    self assert: result size equals: 5.
    self assert: result equals: (refHeap array copyFrom: 1 to: refHeap size).
    self assert: result first equals: 1.
    result at: 1 put: 100.
    self assert: refHeap first equals: 1.
    self assert: refHeap size equals: 5'.

"The old tests require the bug in isSorted and isSortedBy:. Keep
the error checks on at: and check the order of the live elements."
fix value: #HeapAITest value: #testIsSorted
    value: [ :source | source includesSubstring: 'should: [ refHeap isSorted ]' ]
    value: 'testIsSorted
    self assert: refHeap isEmpty.
    self assert: refHeap isSorted.
    refHeap add: 42.
    self assert: refHeap size equals: 1.
    self assert: refHeap isSorted.
    refHeap add: 10.
    self should: [ refHeap at: 1 ] raise: ShouldNotImplement.
    self assert: refHeap isSorted.
    refHeap add: 20.
    self deny: refHeap isSorted'.

fix value: #HeapAITest value: #testIsSortedBy
    value: [ :source | source includesSubstring: 'should: [ heap isSortedBy: sortBlock ]' ]
    value: 'testIsSortedBy
    | order |
    order := [ :a :b | a <= b ].
    self assert: (refHeap isSortedBy: order).
    refHeap add: 42.
    self assert: (refHeap isSortedBy: order).
    refHeap add: 10.
    self should: [ refHeap at: 1 ] raise: ShouldNotImplement.
    self assert: (refHeap isSortedBy: order).
    refHeap add: 20.
    self deny: (refHeap isSortedBy: order)'.

"MicroSequenceDiagram keeps the model and the drawing objects
separate. Check positions on the drawing objects."

fix value: #'MicroUMLSDAstBuilderAITest' value: #testRenderDiagram
    value: [ :source | source includesSubstring: 'instVarNamed: #x' ]
    value: 'testRenderDiagram
    | diagram actors messages |
    refMicroUMLSDAstBuilder , ''ActorA''.
    refMicroUMLSDAstBuilder , ''ActorB''.
    refMicroUMLSDAstBuilder & ''ActorA'' -> ''ActorB'' => ''hello''.
    diagram := MicroUMLSequenceDiagram fromActorsAndMessages: refMicroUMLSDAstBuilder actorsAndMessages.
    diagram renderDiagram.
    actors := diagram instVarNamed: #actors.
    messages := diagram instVarNamed: #messages.
    self assert: actors size equals: 2.
    self assert: messages size equals: 1.
    self assert: actors first x < actors second x.
    self assert: messages first y isNotNil.
    self assert: messages first message description equals: ''hello''.
    self assert: messages first message messageType equals: #call'.

fix value: #'MicroUMLSDForCodeAITest' value: #testAst47BuildPackageMessageArg
    value: [ :source | source includesSubstring: 'self assert: (msg instVarNamed: #lastMethod) equals: #someMethod.' ]
    value: 'testAst47BuildPackageMessageArg
	| astBuilder messages message msg |

	"Override setUp''s default instance with a package-scoped variant for testing"
	refMicroUMLSDForCode := MicroUMLSDForPackageCode new scope: ''Colors''.
	astBuilder := MicroUMLSDAstBuilder new.
	refMicroUMLSDForCode instVarNamed: #astBuilder put: astBuilder.

	"--- Case 1: sender OUT of scope (Object in Kernel), receiver IN scope (Color in Colors), synchronous call ---"
	"Expects: astBuilder & ''O'' -> Color name => #alpha  (a call from O to Color)"
	astBuilder , ''O''.
	astBuilder , Color name.
	message := { Object. Color. #alpha. false. nil }.
	refMicroUMLSDForCode ast47BuildPackageMessage: message.
	messages := astBuilder instVarNamed: #messages.
	self assert: messages size equals: 1.
	msg := messages first.
	self assert: (msg fromActor name) equals: ''O''.
	self assert: (msg toActor name) equals: Color name.
	self assert: (msg description) equals: #alpha.
	self assert: (msg messageType) equals: #call.

	"--- Case 2: sender OUT of scope, receiver IN scope, return message ---"
	"Expects: astBuilder & Color name -> ''O'' --> #alpha  (a return from Color to O)"
	messages removeAll.
	message := { Object. Color. #alpha. true. nil }.
	refMicroUMLSDForCode ast47BuildPackageMessage: message.
	self assert: messages size equals: 1.
	msg := messages first.
	self assert: (msg fromActor name) equals: Color name.
	self assert: (msg toActor name) equals: ''O''.
	self assert: (msg description) equals: #alpha.
	self assert: (msg messageType) equals: #return.

	"--- Case 3: sender IN scope (Color), receiver anything, synchronous (internal) call ---"
	"Expects: astBuilder & Color name => #copy  (internal call on Color)"
	messages removeAll.
	message := { Color. Object. #copy. false. #someMethod }.
	refMicroUMLSDForCode ast47BuildPackageMessage: message.
	self assert: messages size equals: 1.
	msg := messages first.
	self assert: (msg fromActor name) equals: Color name.
	self assert: (msg toActor name) equals: Color name.
	self assert: (msg description) equals: #copy.
	self assert: (msg messageType) equals: #internal.
	self assert: (msg clickAction isBlock).
	self assert: (msg clickAction isNotNil).

	"--- Case 4: sender IN scope, selector is ''new'' => should be ignored ---"
	messages removeAll.
	message := { Color. Object. ''new''. false. nil }.
	refMicroUMLSDForCode ast47BuildPackageMessage: message.
	self assert: messages size equals: 0.

	"--- Case 5: sender IN scope, selector is ''new:'' => should be ignored ---"
	messages removeAll.
	message := { Color. Object. ''new:''. false. nil }.
	refMicroUMLSDForCode ast47BuildPackageMessage: message.
	self assert: messages size equals: 0.

	"--- Case 6: sender IN scope, return=true => no message generated (ifTrue branch does nothing) ---"
	messages removeAll.
	message := { Color. Object. #copy. true. nil }.
	refMicroUMLSDForCode ast47BuildPackageMessage: message.
	self assert: messages size equals: 0.'.

fix value: #'MicroUMLSequenceDiagram' value: #initialize
    value: [ :source |  (source includesSubstring: 'uiTitle :=') and: [ (source includesSubstring: 'actors :=') not ] ]
    value: 'initialize
    super initialize.
    actors := OrderedCollection new.
    messages := OrderedCollection new.
    uiTitle := ''Sequence Diagram'''.

fix value: #'MicroUMLSequenceDiagramAITest' value: #testComputeActorPositions
    value: [ :source | source includesSubstring: 'MicroUMLSDActor actorGap' ]
    value: 'testComputeActorPositions
    | first second gap pair |
    gap := MicroUMLSDrsActor actorGap.
    pair := { MicroUMLSDActor new name: ''Alice''. MicroUMLSDActor new name: ''Bob'' }.
    refMicroUMLSequenceDiagram := MicroUMLSequenceDiagram fromActorsAndMessages: { pair. #() }.
    refMicroUMLSequenceDiagram computeActorPositions.
    first := (refMicroUMLSequenceDiagram instVarNamed: #actors) first.
    second := (refMicroUMLSequenceDiagram instVarNamed: #actors) second.
    self assert: first x equals: gap.
    self assert: second x equals: gap + (first width / 2) + (second width / 2) + (2 * gap)'.

fix value: #'MicroUMLSequenceDiagramAITest' value: #testRenderDiagram
    value: [ :source | source includesSubstring: 'actors := refMicroUMLSequenceDiagram' ]
    value: 'testRenderDiagram
    | a b message canvas |
    a := MicroUMLSDActor new name: ''A''.
    b := MicroUMLSDActor new name: ''B''.
    message := MicroUMLSDMessages new description: ''hello''; fromActor: a; toActor: b; messageType: #call; yourself.
    refMicroUMLSequenceDiagram := MicroUMLSequenceDiagram fromActorsAndMessages: { { a. b }. { message } }.
    refMicroUMLSequenceDiagram renderDiagram.
    canvas := refMicroUMLSequenceDiagram instVarNamed: #canvas.
    self assert: (canvas isKindOf: RSCanvas).
    self assert: canvas shapes size equals: 6.
    self assert: (refMicroUMLSequenceDiagram instVarNamed: #actors) first x isNumber.
    self assert: (refMicroUMLSequenceDiagram instVarNamed: #messages) first y isNumber'.

fix value: #'AIASourceCodeBuilderAITest_G1' value: #testClassList
    value: [ :source | source includesSubstring: 'classList: testValue' ]
    value: 'testClassList
    | classes |
    classes := refAIASourceCodeBuilder instVarNamed: #classList.
    self assert: classes isEmpty.
    refAIASourceCodeBuilder forClass: self class.
    self assert: (classes includes: self class).
    self assert: (classes includes: self class class)'.

fix value: #'AilienApiClassTest' value: #setUp
    value: [ :source | source includesSubstring: 'refAilienApiClass initialize.' ]
    value: 'setUp
    super setUp.
    refAilienApiClass := AilienApi'.

fix value: #'AilienApiClassTest' value: #testDefaultModel
    value: [ :source | source includesSubstring: 'equals: ''''' ]
    value: 'testDefaultModel
    self should: [ refAilienApiClass defaultModel ] raise: Error withExceptionDo: [ :e |
        self assert: e messageText equals: ''Requires a concrete Api'' ]'.

fix value: #'AilienApiClassTest' value: #testDefaultModelSet
    value: [ :source | source includesSubstring: 'SubclassResponsibility' ]
    value: 'testDefaultModelSet
    | provider original |
    provider := refAilienApiClass provider.
    original := provider modelNames indexOf: provider defaultModel.
    [ provider defaultModel: provider modelNames size.
      self assert: provider defaultModel equals: provider modelNames last.
      provider defaultModel: 0.
      self assert: provider defaultModel equals: provider modelNames first ]
        ensure: [ provider defaultModel: original ]'.

fix value: #'AilienApiClassTest' value: #testModelNames
    value: [ :source | source includesSubstring: 'SubclassResponsibility' ]
    value: 'testModelNames
    self deny: refAilienApiClass modelNames isEmpty.
    self assert: refAilienApiClass modelNames equals: refAilienApiClass provider modelNames'.

fix value: #'AilienApiClassTest' value: #testNoOfModels
    value: [ :source | source includesSubstring: 'SubclassResponsibility' ]
    value: 'testNoOfModels
    self assert: refAilienApiClass noOfModels equals: refAilienApiClass modelNames size'.

fix value: #'AilienApiTest' value: #setUp
    value: [ :source | source includesSubstring: 'refAilienApi := Ailien0Api new.' ]
    value: 'setUp
	super setUp.

	"Put here a common initialization logic for tests"

	refAilienApi := AIAHistory new.'.

fix value: #'AilienApiTest' value: #testAssistant
    value: [ :source | source includesSubstring: 'refAilienApi history' ]
    value: 'testAssistant
	refAilienApi assistant: ''Killroy'' .
	self
		assert: refAilienApi apiMessageList first
		equals: ''assistant'' -> ''Killroy'''.

fix value: #'AilienApiTest' value: #testHistory
    value: [ :source | source includesSubstring: 'refAilienApi history' ]
    value: 'testHistory
	self
		assert: refAilienApi messages class
		equals: OrderedCollection'.

fix value: #'AilienApiTest' value: #testHistorySet
    value: [ :source | source includesSubstring: 'refAilienApi history' ]
    value: 'testHistorySet
	refAilienApi messages add: ''joke'' -> ''ohh no''.
	self
		assert: refAilienApi messages first key
		equals: ''joke''.
	self
		assert: refAilienApi messages first value
		equals: ''ohh no''.'.

fix value: #'AilienApiTest' value: #testUser
    value: [ :source | source includesSubstring: 'refAilienApi history' ]
    value: 'testUser

	refAilienApi user: ''Bogus''.
	self
		assert: refAilienApi messages first
		equals: ''user'' -> ''Bogus'''.

fix value: #'AilienApiTest' value: #testSystem
    value: [ :source | source includesSubstring: 'refAilienApi history first' ]
    value: 'testSystem
	refAilienApi system: ''Joe'' .
	self
		assert: refAilienApi firstRoles last
		equals: ''system'' -> ''Joe'''.

fix value: #'AilienApiTest' value: #testSystemSet
    value: [ :source | source includesSubstring: 'refAilienApi system ' ]
    value: 'testSystemSet

	refAilienApi system: ''Bill''.
	self
		assert: refAilienApi system last
		equals: ''Bill'''.

fix value: #'AilienApiTest' value: #testSystemError
    value: [ :source | source includesSubstring: 'equals: nil' ]
    value: 'testSystemError
    self assert: refAilienApi system isEmpty.
    refAilienApi user: ''Bill''.
    self assert: refAilienApi system isEmpty'.

fix value: #'AilienApiTest' value: #testJsonHistory
    value: [ :source | source includesSubstring: 'res := refAilienApi jsonHistory first.' ]
    value: 'testJsonHistory
	| res |
	refAilienApi user: ''Jim''.
	refAilienApi api: AilienApi provider new.
    refAilienApi api messageList: refAilienApi apiMessageList.
    res := refAilienApi api jsonHistory first.
	self
		assert: (res at: ''role'')
		equals: ''user''.
	self
		assert: (res at: ''content'')
		equals: ''Jim'''.

fix value: #'AilienApiTest' value: #testUserAndSystem
    value: [ :source | source includesSubstring: '[BACKGROUND]' ]
    value: 'testUserAndSystem
    refAilienApi system: ''What''.
    refAilienApi user: ''Bogus''.
    self assert: refAilienApi apiMessageList asArray
        equals: { ''user'' -> ''[system] What''. ''user'' -> ''Bogus'' }'.

fix value: #'AilienApiTest' value: #testLoadResonse
    value: [ :source | source includesSubstring: 'refAilienApi loadResponse' ]
    value: 'testLoadResonse
    self assert: AilienApi basicNew innerCallClass equals: AilienInnerCall.
    self should: [ AilienApi new ] raise: Error withExceptionDo: [ :error |
        self assert: error messageText equals: ''Requires a concrete Api'' ]'.

"Feed the wire format to the provider response parser. Keep live
availability checks separate from these protocol tests."

fix value: #'GeminiApiTest' value: #setUp
    value: [ :source | source includesSubstring: 'Gemini0Api new' ]
    value: 'setUp
	super setUp.

	"Put here a common initialization logic for tests"

	refGeminiApi := GeminiApi new.'.

fix value: #'ClaudeApiTest' value: #testLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testLoadResponse
    | history call |
    history := AIAHistory new api: refClaudeApi; yourself.
    history user: ''Code is good''.
    refClaudeApi instVarNamed: #history put: history.
    call := refClaudeApi innerCallClass on: refClaudeApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"content":[{"type":"text","text":"Example response"}]}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''Example response'''.

fix value: #'ClaudeApiTest' value: #testFakeLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testFakeLoadResponse
    | history call |
    history := AIAHistory new api: refClaudeApi; yourself.
    history user: ''Code is good''.
    refClaudeApi instVarNamed: #history put: history.
    call := refClaudeApi innerCallClass on: refClaudeApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"error":{"type":"invalid_request","message":"Unknown role"}}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''API Error: invalid_request - Unknown role'''.

fix value: #'MistralApiTest' value: #testLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testLoadResponse
    | history call |
    history := AIAHistory new api: refMistralApi; yourself.
    history user: ''Code is good''.
    refMistralApi instVarNamed: #history put: history.
    call := refMistralApi innerCallClass on: refMistralApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"choices":[{"message":{"role":"assistant","content":"Example response"}}]}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''Example response'''.

fix value: #'MistralApiTest' value: #testFakeLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testFakeLoadResponse
    | history call |
    history := AIAHistory new api: refMistralApi; yourself.
    history user: ''Code is good''.
    refMistralApi instVarNamed: #history put: history.
    call := refMistralApi innerCallClass on: refMistralApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"error":{"type":"invalid_request","message":"Unknown role"}}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''API Error: invalid_request - Unknown role'''.

fix value: #'GeminiApiTest' value: #testLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testLoadResponse
    | history call |
    history := AIAHistory new api: refGeminiApi; yourself.
    history user: ''Code is good''.
    refGeminiApi instVarNamed: #history put: history.
    call := refGeminiApi innerCallClass on: refGeminiApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"choices":[{"message":{"role":"assistant","content":"Example response"}}]}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''Example response'''.

fix value: #'GeminiApiTest' value: #testFakeLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testFakeLoadResponse
    | history call |
    history := AIAHistory new api: refGeminiApi; yourself.
    history user: ''Code is good''.
    refGeminiApi instVarNamed: #history put: history.
    call := refGeminiApi innerCallClass on: refGeminiApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"error":{"type":"invalid_request","message":"Unknown role"}}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''API Error: invalid_request - Unknown role'''.

fix value: #'OllamaApiTest' value: #testLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testLoadResponse
    | history call |
    history := AIAHistory new api: refOllamaApi; yourself.
    history user: ''Code is good''.
    refOllamaApi instVarNamed: #history put: history.
    call := refOllamaApi innerCallClass on: refOllamaApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"message":{"role":"assistant","content":"Example response"}}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''Example response'''.

fix value: #'OllamaApiTest' value: #testFakeLoadResponse
    value: [ :source | source includesSubstring: 'loadResponse.' ]
    value: 'testFakeLoadResponse
    | history call |
    history := AIAHistory new api: refOllamaApi; yourself.
    history user: ''Code is good''.
    refOllamaApi instVarNamed: #history put: history.
    call := refOllamaApi innerCallClass on: refOllamaApi turn: 1.
    call instVarNamed: #llmReply put: (STONJSON fromString: ''{"error":{"type":"invalid_request","message":"Unknown role"}}'').
    self assert: call check equals: ''*notool*''.
    self assert: history response equals: ''API Error: invalid_request - Unknown role'''.

"Use the package test API for the comment writer. Check the prompt
and the text the writer returns or installs. The availability tests
still require a provider."
(Smalltalk globals includesKey: #AIACommentTestApi) ifFalse: [
    (AIAHistorySuccessfulTestApi << #AIACommentTestApi)
        slots: { #reply. #subject };
        package: 'AIActions-Tests';
        install ].

add value: #'AIACommentTestApi' value: #subject:reply: value: 'private' value:
'subject: name reply: text
    subject := name.
    reply := text'.

add value: #'AIACommentTestApi' value: #loadResponse: value: 'private' value:
'loadResponse: aHistory
    (messageList anySatisfy: [ :pair |
        pair key = ''user'' and: [ pair value includesSubstring: subject ] ]) ifFalse: [
            self error: ''The prompt did not identify the subject'' ].
    aHistory assistant: reply'.

fix value: #'AIAClassCommentTest' value: #setUp
    value: [ :source | (source includesSubstring: 'classCommenter :=') and: [ (source includesSubstring: 'AIACommentTestApi') not ] ]
    value: 'setUp
	super setUp.



	classCommenter := AIAClassComment new.
    (classCommenter instVarNamed: #history) api: ((Smalltalk globals at: #AIACommentTestApi) new
        subject: ''class comment for AIAClassCommentTest'' reply: ''AIAClassCommentTest checks class comments. Example usage is in the tests.'';
        yourself)'.

fix value: #'AIAMethodCommentTest' value: #setUp
    value: [ :source | (source includesSubstring: 'methodCommenter :=') and: [ (source includesSubstring: 'AIACommentTestApi') not ] ]
    value: 'setUp
	super setUp.


	methodCommenter := AIAMethodComment new.
	testMethod := self class >> #methodExample.
	self methodExampleSetComment.
    (methodCommenter instVarNamed: #history) api: ((Smalltalk globals at: #AIACommentTestApi) new
        subject: ''methodExample'' reply: ''This method demonstrates addition and returns one hundred'';
        yourself)'.

fix value: #'AIAPackageCommentTest' value: #setUp
    value: [ :source | (source includesSubstring: 'packageCommenter :=') and: [ (source includesSubstring: 'AIACommentTestApi') not ] ]
    value: 'setUp
	super setUp.



	packageCommenter := AIAPackageComment new.
    (packageCommenter instVarNamed: #history) api: ((Smalltalk globals at: #AIACommentTestApi) new
        subject: ''package comment for AIActions-Tests'' reply: ''# Package: AIActions-Tests
## Overview
Tests for provider protocols.'';
        yourself)'.

fix value: #'AIAPackageCommentTest' value: #testAiaComment
    value: [ :source | source includesSubstring: 'AIAgent-Tests' ]
    value: 'testAiaComment
    packageCommenter aiaComment: ''AIActions-Tests''.
    self assert: (packageCommenter response includesSubstring: ''# Package: AIActions-Tests'').
    self assert: (packageCommenter response includesSubstring: ''## Overview'')'.

(OSEnvironment current includesKey: 'PKG_OLLAMA_PORT') ifTrue: [
    fix value: #'OllamaApi class' value: #apiGenerateUrl
        value: [ :source | source includesSubstring: 'localhost:11434/api/chat' ]
        value: 'apiGenerateUrl
    ^ ''http://127.0.0.1:'' , (OSEnvironment current at: ''PKG_OLLAMA_PORT'') , ''/api/chat'''.
    add value: #OllamaApi value: #znClientEntity value: 'accessing'
        value: 'znClientEntity
    ^ super znClientEntity copyWith: ''options'' -> (Dictionary newFrom: { ''temperature'' -> 0. ''num_predict'' -> 64 })' ].

"The archived Ollama experiments still need a model. Use a separate
history for each call so the experiment can check for retained state."
(Smalltalk globals includesKey: #AIAOllamaExperiment) ifFalse: [
    (Object << #AIAOllamaExperiment)
        slots: { #prefix. #instructions };
        package: 'AIAZipArchive';
        install ].

add value: #'AIAOllamaExperiment' value: #promptPrefix: value: 'private' value:
'promptPrefix: aString
    prefix := aString'.

add value: #'AIAOllamaExperiment' value: #system: value: 'private' value:
'system: aString
    instructions := aString'.

add value: #'AIAOllamaExperiment' value: #getResponseForPrompt: value: 'private' value:
'getResponseForPrompt: aString
    | history response prompt |
    ((OSEnvironment current includesKey: ''PKG_READER_PORT'') and: [
        (OSEnvironment current includesKey: ''PKG_OLLAMA_PORT'') not ]) ifTrue: [
        self error: ''Set PKG_OLLAMA_PORT to run the local model experiments'' ].
    history := AIAHistory new api: (OllamaApi new toolsEnabled: false; yourself); yourself.
    prompt := (prefix ifNil: [ '''' ]) , (aString ifEmpty: [
        String lf , ''Complete this statement with the name from the dialogue. An AI is typically named'' ]).
    instructions ifNotNil: [ history messagesAdd: ''system'' -> instructions ].
    history user: prompt.
    history getResponse.
    response := history response.
    (response beginsWith: ''API Error:'') ifTrue: [ self error: ''Ollama did not return an answer'' ].
    ^ response'.

fix value: #'OllamaApiExperimentsTest' value: #setUp
    value: [ :source | source includesSubstring: 'ollamaApi := OllamaApi new' ]
    value: 'setUp
    super setUp.
    ollamaApi := (Smalltalk globals at: #AIAOllamaExperiment) new'.

OllamaApiExperimentsTest methods copy do: [ :each |
    (each sourceCode includesSubstring: 'getResponseForPrompt:') ifTrue: [
        fix value: #OllamaApiExperimentsTest value: each selector
            value: [ :source | source includesSubstring: 'includesAll:' ]
            value: ((each sourceCode copyReplaceAll: 'ollamaApiGenerate' with: 'ollamaApi')
                copyReplaceAll: 'includesAll:' with: 'includesSubstring:') ] ].

"Read the public episode from the local yt-dlp cache in the test directory.
The downloader still selects the language and writes the subtitle file."
(OSEnvironment current includesKey: 'PKG_CAPTIONS_READY') ifTrue: [
    fix value: #AIAYouTubeEpisodeTest value: #testEpisodeDownloadVtt
        value: [ :source | source includesSubstring: 'episode := AIAYouTubeEpisode new.' ]
        value: ((AIAYouTubeEpisodeTest >> #testEpisodeDownloadVtt) sourceCode
            copyReplaceAll: 'episode := AIAYouTubeEpisode new.'
            with: 'AIAYouTubeUI channelDictionary asFileReference ensureCreateDirectory.
    (AIAYouTubeUI channelDictionary asFileReference / ''channels.txt'') writeStreamDo: [ :stream |
        stream nextPutAll: ''# Science''; lf; nextPutAll: ''- SabineHossenfelder''; lf ].
    episode := AIAYouTubeEpisode new.').
    fix value: #AIAYouTubeEpisode value: #episodeTryDownloadVtt:language:automatic:
        value: [ :source | source includesSubstring: 'yt-dlp --skip-download' ]
        value: ((AIAYouTubeEpisode >> #episodeTryDownloadVtt:language:automatic:) sourceCode
            copyReplaceAll: 'LibC runCommand: command.'
            with: 'episodeId = ''jrP7buPo2yA'' ifTrue: [
        command := command copyReplaceAll: ''"https://www.youtube.com/watch?v='', episodeId, ''"''
            with: ''--ignore-config --load-info-json captions.json'' ].
    LibC runCommand: command.') ].

"Keep the current model test on the local provider. Restore the provider
for the tests that name a specific service."
(OSEnvironment current includesKey: 'PKG_OLLAMA_PORT') ifTrue: [
    fix value: #AIALlmAvailabilityTest value: #testCurrentModel
        value: [ :source | source includesSubstring: 'provider := AilienApi provider.' ]
        value: ('testCurrentModel
    | saved |
    saved := AilienApi provider.
    [ AilienApi provider: OllamaApi.
      self assert: AilienApi provider equals: OllamaApi.
      [ ', (((AIALlmAvailabilityTest >> #testCurrentModel) sourceCode allButFirst: #testCurrentModel size)
          copyReplaceAll: 'api := provider new.' with: 'api := provider new toolsEnabled: false; yourself.'),
    ' ] value ] ensure: [ AilienApi provider: saved ]') ].

fix value: #AilienApiTest value: #testModel
    value: [ :source | source includesSubstring: 'refAilienApi model:' ]
    value: 'testModel
    refAilienApi api: AilienApi provider new.
    refAilienApi api model: ''Joe''.
    self assert: refAilienApi api model equals: ''Joe'''.

"An error can report a message before it has two actors."
fix value: #MicroUMLSDMessages value: #printOn:
    value: [ :source | source includesSubstring: '<< fromActor name' ]
    value: 'printOn: stream
    | displayName |
    displayName := [ :item | item
        ifNil: [ ''?'' ]
        ifNotNil: [ ((item respondsTo: #actor) ifTrue: [ item actor ] ifFalse: [ item ]) name asString ] ].
    stream << ''[ '' << (displayName value: fromActor) << '' -> '' << (displayName value: toActor)
        << '' '' << description asString << '' ('' << messageType asString << '') ]'''.

add value: #MicroUMLSDMessagesAITest value: #testIncompleteMessage value: 'tests'
    value: 'testIncompleteMessage
    self assert: (MicroUMLSDMessages new printString beginsWith: ''[ ? -> ? '')'.

"An actor keeps the name. Its drawing keeps the position and width."
#(testX testXArg testY testYArg) do: [ :selector |
    | actor target variable drawing |
    actor := selector beginsWith: 'testX'.
    target := actor ifTrue: [ MicroUMLSDActorAITest ] ifFalse: [ MicroUMLSDMessagesAITest ].
    variable := actor ifTrue: [ 'refMicroUMLSDActor' ] ifFalse: [ 'refMicroUMLSDMessages' ].
    drawing := actor ifTrue: [ 'MicroUMLSDrsActor new' ] ifFalse: [ 'MicroUMLSDrsMessages new' ].
    fix value: target name value: selector
        value: [ :source | source includesSubstring: variable ]
        value: (selector asString, '
    ', variable, ' := ', drawing, '. [ ', ((target >> selector) sourceCode allButFirst: selector size), ' ] value') ].

#(testDraw testWidth testNameArg) do: [ :selector |
    | source |
    source := (MicroUMLSDActorAITest >> selector) sourceCode.
    source := source copyReplaceAll: 'MicroUMLSDActor box' with: 'MicroUMLSDrsActor box'.
    #('x:' 'width' 'draw' 'instVarNamed: #width') do: [ :access |
        source := source copyReplaceAll: 'refMicroUMLSDActor ', access with: 'drawing ', access ].
    fix value: #MicroUMLSDActorAITest value: selector
        value: [ :original | original includesSubstring: 'refMicroUMLSDActor' ]
        value: (selector asString, '
    | drawing |
    drawing := MicroUMLSDrsActor new actor: refMicroUMLSDActor.
    [ ', (source allButFirst: selector size), ' ] value') ].

"The click action now carries the method for navigation."
fix value: #MicroUMLSDAstBuilderAITest value: #testEqualsGreaterThan
    value: [ :source | source includesSubstring: 'lastMethod:' ]
    value: 'testEqualsGreaterThan
    | builder messages first second |
    builder := refMicroUMLSDAstBuilder.
    builder , ''ActorA''. builder , ''ActorB''.
    self assert: (builder & ''ActorA'' -> ''ActorB'' => ''explicit call'') identicalTo: builder.
    builder @ [ #explicitCallMethod ].
    self assert: (builder & ''ActorA'' => ''internal call'') identicalTo: builder.
    builder @ [ #internalCallMethod ].
    messages := builder actorsAndMessages second.
    self assert: messages size equals: 2.
    first := messages first.
    second := messages second.
    self assert: first fromActor name equals: ''ActorA''.
    self assert: first toActor name equals: ''ActorB''.
    self assert: first description equals: ''explicit call''.
    self assert: first messageType equals: #call.
    self assert: first clickAction value equals: #explicitCallMethod.
    self assert: second fromActor identicalTo: first fromActor.
    self assert: second toActor identicalTo: second fromActor.
    self assert: second description equals: ''internal call''.
    self assert: second messageType equals: #internal.
    self assert: second clickAction value equals: #internalCallMethod'.

fix value: #MicroUMLSDAstBuilderAITest value: #testLastMethodArg
    value: [ :source | source includesSubstring: 'lastMethod:' ]
    value: 'testLastMethodArg
    | method |
    method := Object >> #yourself.
    refMicroUMLSDAstBuilder , ''Actor''.
    refMicroUMLSDAstBuilder & ''Actor'' => ''yourself''.
    refMicroUMLSDAstBuilder @ [ method ].
    self assert: refMicroUMLSDAstBuilder actorsAndMessages second last clickAction value identicalTo: method'.

fix value: #MicroUMLSDMessagesAITest value: #testLastMethodArg
    value: [ :source | source includesSubstring: 'lastMethod:' ]
    value: 'testLastMethodArg
    | method |
    method := Object >> #yourself.
    self assert: refMicroUMLSDMessages clickAction isNil.
    refMicroUMLSDMessages clickAction: [ method ].
    self assert: refMicroUMLSDMessages clickAction value identicalTo: method'.

add value: #MicroUMLSDMessagesAITest value: #draw:from:to:at: value: 'tests - support'
    value: 'draw: kind from: x1 to: x2 at: y
    | first second drawing levels |
    first := MicroUMLSDrsActor new actor: (MicroUMLSDActor new name: ''A''; index: 1); x: x1.
    second := kind = #internal
        ifTrue: [ first ]
        ifFalse: [ MicroUMLSDrsActor new actor: (MicroUMLSDActor new name: ''B''; index: 2); x: x2 ].
    refMicroUMLSDMessages fromActor: first; toActor: second; index: 1;
        description: ''test message''; messageType: kind.
    levels := Dictionary newFrom: { #(1 1) -> 0. #(2 1) -> 0 }.
    drawing := MicroUMLSDrsMessages new message: refMicroUMLSDMessages; y: y.
    ^ drawing draw: levels'.

fix value: #MicroUMLSDMessagesAITest value: #testDraw
    value: [ :source | source includesSubstring: 'refMicroUMLSDMessages draw' ]
    value: 'testDraw
    | shapes line label |
    shapes := self draw: #call from: 50 to: 150 at: 100.
    self assert: (shapes isKindOf: Array).
    self assert: shapes size equals: 2.
    line := shapes first.
    label := shapes last.
    self assert: (line isKindOf: RSPolyline).
    self assert: line color equals: Color black.
    self assert: line markerEnd isNotNil.
    self assert: line controlPoints equals: { 50@100. 145@100 }.
    self assert: (label isKindOf: RSLabel).
    self assert: label text equals: ''test message''.
    self assert: label position equals: (65 + (label textWidth / 2)) @ 90.
    refMicroUMLSDMessages clickAction: [ 42 ].
    label := (self draw: #call from: 50 to: 150 at: 100) last.
    self assert: label color equals: Color red.
    self assert: label font isItalic'.

fix value: #MicroUMLSDMessagesAITest value: #testDrawCallArg
    value: [ :source | source includesSubstring: 'drawCall:' ]
    value: 'testDrawCallArg
    self assert: (self draw: #call from: 50 to: 150 at: 100) first controlPoints equals: { 50@100. 145@100 }.
    self assert: (self draw: #call from: 150 to: 50 at: 100) first controlPoints equals: { 150@100. 55@100 }'.

fix value: #MicroUMLSDMessagesAITest value: #testDrawReturnArg
    value: [ :source | source includesSubstring: 'drawReturn:' ]
    value: 'testDrawReturnArg
    | line |
    line := (self draw: #return from: 200 to: 100 at: 50) first.
    self assert: line controlPoints equals: { 200@50. 105@50 }.
    self assert: line border dashArray equals: #(5 5).
    line := (self draw: #return from: 50 to: 200 at: 50) first.
    self assert: line controlPoints equals: { 50@50. 195@50 }.
    self assert: line border dashArray equals: #(5 5)'.

fix value: #MicroUMLSDMessagesAITest value: #testDrawInternalArg
    value: [ :source | source includesSubstring: 'drawInternal:' ]
    value: 'testDrawInternalArg
    self assert: (self draw: #internal from: 100 to: 100 at: 50) first controlPoints
        equals: { 100@50. 125@50. 125@65. 105@65 }'.

fix value: #MicroUMLSDMessagesAITest value: #testDrawLabelArgAtArg
    value: [ :source | source includesSubstring: 'refMicroUMLSDMessages drawLabel:' ]
    value: 'testDrawLabelArgAtArg
    | drawing |
    drawing := MicroUMLSDrsMessages new message: refMicroUMLSDMessages.
    { ''Hello''. ''First'', String cr, ''Second'' } do: [ :text |
        | labels |
        labels := drawing drawLabel: text at: 100@100.
        self assert: labels size equals: text lines size.
        labels doWithIndex: [ :label :index |
            self assert: (label isKindOf: RSLabel).
            self assert: label text equals: (text lines at: index).
            self assert: label position equals: (110 + (label textWidth / 2)) @
                (100 + ((index - 1) * MicroUMLSDrsMessages labelLineHeight)) ] ]'.

#(testComputeMessagePositions testLifelineHeight) do: [ :selector |
    fix value: #MicroUMLSequenceDiagramAITest value: selector
        value: [ :source | source includesSubstring: 'MicroUMLSDMessages ' ]
        value: ((MicroUMLSequenceDiagramAITest >> selector) sourceCode
            copyReplaceAll: 'MicroUMLSDMessages ' with: 'MicroUMLSDrsMessages ') ].

#(testDrawActors testDrawLifelines) do: [ :selector |
    | source |
    source := (MicroUMLSequenceDiagramAITest >> selector) sourceCode.
    source := source copyReplaceAll: 'MicroUMLSDActor boxHeight' with: 'MicroUMLSDrsActor boxHeight'.
    source := source copyReplaceAll: 'MicroUMLSDMessages ' with: 'MicroUMLSDrsMessages '.
    source := source copyReplaceAll: 'MicroUMLSDActor new'
        with: 'MicroUMLSDrsActor new actor: (MicroUMLSDActor new'.
    #('Actor1' 'Actor2' 'ActorA' 'ActorB') do: [ :name |
        source := source copyReplaceAll: name, ''';' with: name, ''');' ].
    fix value: #MicroUMLSequenceDiagramAITest value: selector
        value: [ :original | original includesSubstring: 'MicroUMLSDActor new' ]
        value: source ].

fix value: #MicroUMLSequenceDiagramAITest value: #testDrawMessages
    value: [ :source | source includesSubstring: 'refMicroUMLSequenceDiagram drawMessages' ]
    value: 'testDrawMessages
    | builder canvas |
    builder := MicroUMLSDAstBuilder new.
    builder , ''A''. builder , ''B''.
    builder & ''A'' -> ''B'' => ''call''.
    refMicroUMLSequenceDiagram := MicroUMLSequenceDiagram fromActorsAndMessages: builder actorsAndMessages.
    canvas := RSCanvas new.
    refMicroUMLSequenceDiagram instVarNamed: #canvas put: canvas.
    refMicroUMLSequenceDiagram setActivationLevels; computeActorPositions; computeMessagePositions.
    self assert: canvas shapes isEmpty.
    refMicroUMLSequenceDiagram drawMessages.
    self assert: canvas shapes size equals: 2.
    self assert: (canvas shapes anySatisfy: [ :shape | shape isKindOf: RSPolyline ]).
    self assert: (canvas shapes anySatisfy: [ :shape | shape isKindOf: RSLabel ])'.
