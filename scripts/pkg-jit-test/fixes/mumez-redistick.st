"RediStick clears the selected database after each test. Use a disposable instance."
OSEnvironment current at: 'PKG_REDIS_TEST_URL' ifPresent: [ :url |
    RsRedisTestCase urlString: url ].

(Transcript respondsTo: #newLine) ifTrue: [
    fix value: #SkLocalLogger value: #log:tag:
        value: [ :source | source includesSubstring: 'Transcript cr' ]
        value: ((SkLocalLogger >> #log:tag:) sourceCode
            copyReplaceAll: 'Transcript cr' with: 'Transcript newLine') ].

"The publisher must use the pool that the caller supplied."
fix value: #RsRedisPubsubChannel value: #connectionPool:
    value: [ :source | source includesSubstring: 'RsRedisConnectionPool default' ]
    value: 'connectionPool: aPool
    connectionPool := aPool'.

OSEnvironment current at: 'PKG_REDIS_TEST_URL' ifPresent: [ :url |
    RsRedisConnectionPool primaryUrl: url.
    RsRedisSubscriptionManager default targetUrl: url.
    RsRedisSubscriptionManager subscribeChannelsOnStartup: false ].

"A zero length marks an empty bulk string. A length of -1 marks a null value."
fix value: #RsRedisEndpoint value: #parseBulkReplyRaw
    value: [ :source | source includesSubstring: 'reply := self socketStream next: length.' ]
    value: ((RsRedisEndpoint >> #parseBulkReplyRaw) sourceCode
        copyReplaceAll: 'reply := self socketStream next: length.'
        with: 'reply := length isZero
                ifTrue: [ ByteArray new ]
                ifFalse: [ self socketStream next: length ].').
