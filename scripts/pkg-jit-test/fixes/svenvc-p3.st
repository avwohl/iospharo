"svenvc/P3: P3Client>>retryDelay: ignored its argument.  The method stored the
constant 5 (settings at: #retryDelay put: 5), so a caller that sets another
delay still waits 5 seconds between reconnection tries.  P3ClientTest>>testTimeout
calls retryDelay: 0 to have no wait, and a pool query on an unreachable host
(P3ConnectionPoolTest, 10 tries of 5 seconds) cannot be shortened either.  The
repair stores the argument."

fix value: #P3Client value: #retryDelay:
	value: [ :source | source includesSubstring: 'put: 5' ]
	value:
'retryDelay: seconds
	"Set the delay after which a reconnection will be tried on a failed connection, the default being 5 seconds.
	See also #retryCount:"

	settings at: #retryDelay put: seconds'.

"Use a separate PostgreSQL database for the tests."
OSEnvironment current at: 'PKG_P3_TEST_URL' ifPresent: [ :url |
    P3ClientTest url: url ].

fix value: #P3Client value: #writeMessage:
    value: [ :source | source includesSubstring: 'payload notEmpty' ]
    value: ((P3Client >> #writeMessage:) sourceCode
        copyReplaceAll: 'payload notEmpty' with: 'payload isNotEmpty').

"Make the time valid before the constructor checks the range. Keep fractional seconds."
fix value: #P3Converter value: #convertTimeWithTimezoneFrom:length:description:
    value: [ :source | source includesSubstring: 'translatedTime := time subtractTime:' ]
    value: 'convertTimeWithTimezoneFrom: bytes length: length description: description
    | parser time offset connectionOffset seconds |
    parser := P3ISO8601Parser on: (self asciiStreamFor: bytes length: length).
    time := parser parseTime.
    offset := parser parseOptionalTimezoneOffset.
    connectionOffset := self timezone offsetForTimestamp: (ZTimestamp today + time).
    seconds := time asSeconds - offset + connectionOffset asSeconds.
    ^ Time seconds: seconds \\ 86400 nanoSeconds: time nanoSecond'.

"The test writes the sign separately. Use a date for the reference calculation."
fix value: #P3ClientTest value: #testTimeConversion
    value: [ :source | source includesSubstring: 'offset hours printOn:' ]
    value: ((((P3ClientTest >> #testTimeConversion) sourceCode
        copyReplaceAll: 'offset hours printOn:' with: 'offset hours abs printOn:')
        copyReplaceAll: 'offset minutes printOn:' with: 'offset minutes abs printOn:')
        copyReplaceAll: '((Time hour: 1 minute: 2 second: 3) addTime: offset)'
        with: '(ZTimestamp today + 3723 seconds + offset) asTime').

add value: #P3ClientTest value: #testTimeAcrossMidnight value: 'tests' value:
'testTimeAcrossMidnight
    | offset result |
    offset := client converter timezone offsetForTimestamp: ZTimestamp today.
    result := client query: ''SELECT TIMETZ ''''00:30:00+14:00''''''.
    self assert: result firstFieldOfFirstRecord
        equals: (ZTimestamp today - 810 minutes + offset) asTime.
    result := client query: ''SELECT TIMETZ ''''23:30:00-12:00''''''.
    self assert: result firstFieldOfFirstRecord
        equals: (ZTimestamp today + 2130 minutes + offset) asTime'.
