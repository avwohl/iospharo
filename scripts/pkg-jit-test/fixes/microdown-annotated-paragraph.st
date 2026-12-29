"The block checks isClosed before accepting a line. Set the flag after
a successful parse. The label can be absent in a programmatic block."
[ | block |
    block := resolve value: #MicAnnotatedParagraphBlock.
    (block notNil and: [ block allInstVarNames includes: #isClosed ]) ifTrue: [
        fix value: #MicAnnotatedParagraphBlock value: #closeMe
            value: [ :source | (source includesSubstring: 'body := self inlineParse: body')
                and: [ (source includesSubstring: 'isClosed') not ] ]
            value: 'closeMe
    isClosed ifTrue: [ ^ self ].
    super closeMe.
    label ifNil: [ label := self defaultLabel ].
    self verifyLabel.
    body := self inlineParse: body.
    isClosed := true' ] ] value.
