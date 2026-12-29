"Use only the local test service. Keep credentials outside the image.
Omit the organization and project from the example in the package."
OpenAIApi class compile: 'apiGenerateUrl
    ^ OSEnvironment current at: ''PKG_RESPONSES_URL'''.

OpenAIApi class compile: 'znClientHeaders: client
    client headerAt: ''Content-Type'' put: ''application/json'''.

"Limit this temporary image to the arithmetic operation in the tool test."
AilienApiTool class compile: 'toolList
    ^ { ApiToolExpression }'.

OpenAIResponsesInnerCall compile: 'executeToolNamed: name withArgs: arguments
    | expression |
    expression := (arguments at: ''expression'') copyWithout: Character space.
    (name = ''executePharoExpression'' and: [
        #(''2+3*4'' ''(2+3)*4'') includes: expression ]) ifFalse: [
            self error: ''Unexpected operation in the arithmetic test'' ].
    ^ super executeToolNamed: name withArgs: arguments'.
