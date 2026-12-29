"The Node server sends __jsclass__. Map that key for the shared registry."
add value: #JSLinkDeserializer value: #privateDeserialize: value: 'private protocol'
    value: 'privateDeserialize: object
    (object isDictionary and: [ (object includesKey: ''__jsclass__'') and: [
        object includesKey: ''__registryid__'' ] ]) ifTrue: [
        | encoded |
        encoded := object copy.
        encoded at: ''__class__'' put: (encoded removeKey: ''__jsclass__'').
        ^ super privateDeserialize: encoded ].
    ^ super privateDeserialize: object'.
add value: #JSLinkProxyObject value: #proxyObjectId value: 'accessing'
    value: 'proxyObjectId
    ^ self id'.

fix value: #'JSLinkDeserializer' value: #buildProxyFor:
    value: [ :source | source includesSubstring: 'rawObject at: ''__jsclass__''' ]
    value: (((resolve value: #'JSLinkDeserializer') >> #buildProxyFor:) sourceCode
        copyReplaceAll: 'rawObject at: ''__jsclass__''' with: 'rawObject at: ''__class__''').

"The runner provides a private copy of the server. Start Node directly.
The test server does not run any shell scripts."
fix value: #JSLinkPharoPlatform value: #ensureApplicationDirectory:
    value: [ :source | source includesSubstring: 'self setExecutableFor: application' ]
    value: 'ensureApplicationDirectory: application
    | folder |
    folder := application settings workingDirectory.
    (folder / ''src'' / ''app.js'') isFile ifFalse: [ self error: ''Missing JSLink runtime'' ].
    JSLinkPharoNodejsProcess nodejsPath: (OSEnvironment current at: ''PKG_NODE'') asFileReference'.

"The broker owns its listener until stop. Pharo 15 removed lock:
from ProcessMonitorTestService. Keep all other processes under SUnit."
(ProcessMonitorTestService canUnderstand: #lock:) ifFalse: [
    fix value: #LanguageLinkHttpMessageBroker value: #preventTestForkedPDestroyServer
        value: [ :source | source includesSubstring: 'env processMonitor lock:' ]
        value: 'preventTestForkedPDestroyServer
    | environment |
    environment := CurrentExecutionEnvironment value.
    (environment isKindOf: TestExecutionEnvironment) ifTrue: [
        environment processMonitor forkedProcesses remove: server process ifAbsent: [ ] ]' ].

fix value: #'LanguageLinkHttpMessageBroker' value: #start
    value: [ :source | source includesSubstring: 'server := ZnServer on: self port.' ]
    value: (((resolve value: #'LanguageLinkHttpMessageBroker') >> #start) sourceCode
        copyReplaceAll: 'server := ZnServer on: self port.' with: 'server := ZnServer on: self port.
    server bindingAddress: #[127 0 0 1].').

fix value: #'JSLinkPharoNodejsProcess' value: #start
    value: [ :source | source includesSubstring: 'process run.' ]
    value: (((resolve value: #'JSLinkPharoNodejsProcess') >> #start) sourceCode
        copyReplaceAll: 'process run.' with: 'process run.
    process pollException ifNotNil: [ :error | error signal ].').

fix value: #'LanguageLinkPlatform class' value: #subProcessEnvironmentDictionary
    value: [ :source | source includesSubstring: 'Smalltalk os environment asDictionary' ]
    value: (((resolve value: #'LanguageLinkPlatform class') >> #subProcessEnvironmentDictionary) sourceCode
        copyReplaceAll: 'Smalltalk os environment asDictionary' with: 'OSEnvironment current asDictionary').

fix value: #'PharoLinkAbstractMessageBroker' value: #resolveMessageFromType:
    value: [ :source | source includesSubstring: 'cls type sameContentAs: aType' ]
    value: (((resolve value: #'PharoLinkAbstractMessageBroker') >> #resolveMessageFromType:) sourceCode
        copyReplaceAll: 'cls type sameContentAs: aType' with: 'cls type = aType').
