"Prevent token requests in the offline test image. The runner also
permits only the local web reader server."
#(MistralApi Mistral0Api Mistral2Api OpenAIApi OpenAI0Api OpenAI2Api
  GeminiApi ClaudeApi Claude0Api GrokApi Grok0Api Grok2Api Together0Api Together2Api) do: [ :name |
    Smalltalk globals at: name ifPresent: [ :provider |
        #(esug token openAI01 geminiKey claudeKey grokKey togetherKey) do: [ :selector |
            (provider class includesSelector: selector) ifTrue: [
                provider class compile: selector asString, '
    self error: ''No test account is configured'''.
                ((provider class >> selector) sourceCode includesSubstring: 'No test account is configured')
                    ifFalse: [ self error: 'Cannot disable credential lookup' ] ] ] ] ].

"Keep the raw HTML, text, error and multiple URL checks. Use the local
server for both pages. Only the test image has these URLs."
[ | root |
    root := 'http://127.0.0.1:', (Smalltalk os environment at: 'PKG_READER_PORT').
    AilienApiToolsTest methods copy do: [ :method |
        | source updated |
        source := method sourceCode.
        updated := source copyReplaceAll: 'https://example.com' with: root, '/example'.
        updated := updated copyReplaceAll: 'https://www.wikipedia.org' with: root, '/reference'.
        updated = source ifFalse: [
            AilienApiToolsTest compile: updated classified: method protocolName ] ] ] value.
