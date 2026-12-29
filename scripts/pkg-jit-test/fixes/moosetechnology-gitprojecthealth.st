"Keep the previous row and the current row. Include both empty prefixes."
fix value: #String value: #levenshteinDistanceWith:
    value: [ :source | source includesSubstring: 'Array2D' ]
    value: 'levenshteinDistanceWith: aString
    | previous current |
    previous := (0 to: aString size) asArray.
    self withIndexDo: [ :left :i |
        current := Array new: previous size.
        current at: 1 put: i.
        aString withIndexDo: [ :right :j |
            | cost |
            cost := left = right ifTrue: [ 0 ] ifFalse: [ 1 ].
            current at: j + 1 put: ((((previous at: j + 1) + 1)
                min: (current at: j) + 1) min: (previous at: j) + cost) ].
        previous := current ].
    ^ previous last'.

fix value: #'GitAnalyzerTest' value: #testAnalyseCommitFrequencySinceUntil
    value: [ :source | source includesSubstring: '13 May 2024' ]
    value: (((resolve value: #'GitAnalyzerTest') >> #testAnalyseCommitFrequencySinceUntil) sourceCode
        copyReplaceAll: '13 May 2024' with: '2024-05-13').

fix value: #'GitAnalyzerTest' value: #testAnalyseCommitFrequencySinceUntil
    value: [ :source | source includesSubstring: '16 May 2024' ]
    value: (((resolve value: #'GitAnalyzerTest') >> #testAnalyseCommitFrequencySinceUntil) sourceCode
        copyReplaceAll: '16 May 2024' with: '2024-05-16').

"Use a temporary copy of each public test response for equal GET
requests in this run. Stop new requests if GitLab sets a rate limit.
Do not put credentials or response bodies in the log."
fix value: #GitlabResource value: #getRaw:withParams:
    value: [ :source | source includesSubstring: '^ gitlabAPI client get' ]
    value: 'getRaw: endpoint withParams: paramsDict
    | client result root file limited |
    client := gitlabAPI client.
    client path: gitlabAPI hostUrl , endpoint.
    paramsDict keysAndValuesDo: [ :key :value | client queryAt: key put: value ].
    root := OSPlatform current environment at: ''PKG_GITLAB_FIXTURES'' ifAbsent: [ nil ].
    (root isNotNil and: [ gitlabAPI hostUrl = ''https://gitlab.com/api/v4'' ]) ifTrue: [
        limited := root asFileReference / ''rate-limit''.
        ((#(''/projects/57841283'' ''/groups/87194534'') anySatisfy: [ :prefix |
            endpoint = prefix or: [ endpoint beginsWith: prefix, ''/'' ] ]) and: [
            (#(''Authorization'' ''Private-Token'' ''Job-Token'' ''Cookie'') noneSatisfy: [ :key |
                client request headers includesKey: key ]) and: [
                paramsDict keys noneSatisfy: [ :key | key asString asLowercase includesSubstring: ''token'' ] ] ])
            ifTrue: [
                file := root asFileReference /
                    ((SHA256 hashMessage: client request url asString utf8Encoded) hex, ''.json'').
                file exists ifTrue: [ ^ file contents ] ].
        limited exists ifTrue: [ self error: ''GitLab HTTP 429 earlier in this run'' ] ].
    result := client get.
    client response isSuccess ifFalse: [
        (client response code = 429 and: [ limited notNil ]) ifTrue: [
            limited writeStreamDo: [ :out | out nextPutAll: ''429'' ] ].
        self error: ''GitLab HTTP '', client response code asString ].
    (file notNil and: [ client response code = 200 and: [
        result isString and: [ result isNotEmpty and: [ ''[{'' includes: result first ] ] ] ])
        ifTrue: [ file writeStreamDo: [ :out | out nextPutAll: result ] ].
    ^ result'.

"The public fixtures do not use authentication. An empty private token
can prevent the client from reusing a public response."

fix value: #'GitAnalyzerTest' value: #setUp
    value: [ :source | source includesSubstring: 'privateToken: '''';' ]
    value: (((resolve value: #'GitAnalyzerTest') >> #setUp) sourceCode
        copyReplaceAll: 'privateToken: '''';' with: '').

fix value: #'GLHModelImporterTestResource' value: #importModel
    value: [ :source | source includesSubstring: 'privateToken: '''';' ]
    value: (((resolve value: #'GLHModelImporterTestResource') >> #importModel) sourceCode
        copyReplaceAll: 'privateToken: '''';' with: '').

"Use a local copy of the public example project in the importer tests.
The data includes the commit history and file changes from May 2024.
Reject unknown routes so a missing fixture cannot start a live request."

[ | target |
    target := 'https://churn.invalid/api/v4'.
    { GitAnalyzerTest -> #setUp. GLHModelImporterTestResource -> #importModel } do: [ :each |
        fix value: each key name value: each value
            value: [ :s | s includesSubstring: 'https://gitlab.com/api/v4' ]
            value: ((each key >> each value) sourceCode copyReplaceAll: 'https://gitlab.com/api/v4' with: target) ] ] value.

add value: #'GitlabResource' value: #churnFixture:params: value: 'private' value:
'churnFixture: endpoint params: params
    | file routes commits start end |
    file := (OSEnvironment current at: ''PKG_CHURN_DATA'') asFileReference.
    (params at: ''page'' ifAbsent: [ 1 ]) asInteger > 1 ifTrue: [ ^ ''[]'' ].
    routes := STONJSON fromString: file contents.
    (endpoint beginsWith: ''/projects/57841283/repository/commits/'') ifTrue: [
        (endpoint endsWith: ''/diff'') ifFalse: [
            commits := STONJSON fromString: (routes at: ''/projects/57841283/repository/commits'').
            ^ STONJSON toString: (commits detect: [ :each | (each at: ''id'') = (endpoint copyAfterLast: $/) ]) ] ].
    endpoint = ''/projects/57841283/repository/commits'' ifTrue: [
        commits := STONJSON fromString: (routes at: endpoint).
        start := params at: ''since'' ifAbsent: [ nil ].
        end := params at: ''until'' ifAbsent: [ nil ].
        start ifNotNil: [ commits := commits select: [ :each | (each at: ''committed_date'') >= start asString ] ].
        end ifNotNil: [ commits := commits select: [ :each | (each at: ''committed_date'') <= end asString ] ].
        ^ STONJSON toString: commits ].
    ^ routes at: endpoint ifAbsent: [ self error: ''No GitLab fixture for '' , endpoint ]'.

[ | original |
    original := (GitlabResource >> #getRaw:withParams:) sourceCode.
    fix value: #GitlabResource value: #getRaw:withParams:
        value: [ :s | (s includesSubstring: 'client := gitlabAPI client.') and: [ (s includesSubstring: 'churnFixture:') not ] ]
        value: (original copyReplaceAll: 'client := gitlabAPI client.' with: 'gitlabAPI hostUrl = ''https://churn.invalid/api/v4'' ifTrue: [
        ^ self churnFixture: endpoint params: paramsDict ].
    client := gitlabAPI client.') ] value.

"GitLab can omit the creator of a public project."
[ | source |
    source := (GitlabModelImporter >> #completeImportedProject:) sourceCode.
    fix value: #GitlabModelImporter value: #completeImportedProject:
        value: [ :s | (s includesSubstring: 'importUser: importedProject creator_id') and: [
            (s includesSubstring: 'creator_id ifNotNil:') not ] ]
        value: ((source copyReplaceAll: '(self factoryImporter importUser: importedProject creator_id)' with:
            'importedProject creator_id ifNotNil: [ :id |
        (self factoryImporter importUser: id)') copyReplaceAll: 'addCreatedProject: importedProject.' with: 'addCreatedProject: importedProject ].') ] value.
