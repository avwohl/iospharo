"Prevent token requests in the offline test image. The runner restricts
network access to local test services."
#(MistralApi Mistral0Api Mistral2Api OpenAIApi OpenAI0Api OpenAI2Api
  GeminiApi ClaudeApi Claude0Api GrokApi Grok0Api Grok2Api Together0Api Together2Api) do: [ :name |
    Smalltalk globals at: name ifPresent: [ :provider |
        #(esug token openAI01 geminiKey claudeKey grokKey togetherKey) do: [ :selector |
            (provider class includesSelector: selector) ifTrue: [
                provider class compile: selector asString, '
    self error: ''No test account is configured'''.
                ((provider class >> selector) sourceCode includesSubstring: 'No test account is configured')
                    ifFalse: [ self error: 'Cannot disable credential lookup' ] ] ] ] ].

"Only the test image sends these requests to the local server.
Keep the episode, request body and Gemini response parser unchanged."
[ | root endpoint header original local |
    root := 'http://127.0.0.1:', (Smalltalk os environment at: 'PKG_READER_PORT').
    endpoint := 'https://generativelanguage.googleapis.com/v1beta/models/'.
    header := 'headerAt: ''x-goog-api-key'' put: self geminiKey;'.
    original := GeminiApi class >> #transcribeYouTube:.
    ((original sourceCode includesSubstring: endpoint) and: [
        original sourceCode includesSubstring: header ]) ifFalse: [
            self error: 'Check the Gemini URL and header before the offline test' ].
    local := original sourceCode copyReplaceAll: endpoint with: root, '/gemini/'.
    GeminiApi class compile: (local copyReplaceAll: header with: '') classified: original protocolName.
    AilienApiToolsTest methods copy do: [ :method |
        | source updated |
        source := method sourceCode.
        updated := source copyReplaceAll: 'https://example.com' with: root, '/example'.
        updated := updated copyReplaceAll: 'https://www.wikipedia.org' with: root, '/reference'.
        updated = source ifFalse: [
            AilienApiToolsTest compile: updated classified: method protocolName ] ] ] value.
