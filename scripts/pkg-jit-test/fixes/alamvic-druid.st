"Test containment for two strict bounds. A union excludes the closed gap."
add value: #DRMaskedConstraint value: #coversBounds:closed:otherwise: value: 'testing' value:
'coversBounds: bounds closed: closed otherwise: fallback
    | less greater low high |
    (bounds size = 2 and: [ constantValue isInteger and: [ constantValue >= 0 ] ])
        ifFalse: [ ^ fallback value ].
    less := bounds detect: [ :c | c class = DRLessConstraint ] ifNone: [ ^ fallback value ].
    greater := bounds detect: [ :c | c class = DRGreaterConstraint ] ifNone: [ ^ fallback value ].
    low := closed ifTrue: [ less constantValue ] ifFalse: [ greater constantValue ].
    high := closed ifTrue: [ greater constantValue ] ifFalse: [ less constantValue ].
    (low isInteger and: [ high isInteger ]) ifFalse: [ ^ fallback value ].
    closed ifFalse: [ low := low + 1. high := high - 1 ].
    ^ self coversIntegersFrom: low to: high'.

"Advance to the first number where the highest common bit changes."
add value: #DRAnyMaskConstraint value: #coversIntegersFrom:to: value: 'testing' value:
'coversIntegersFrom: low to: high
    | current common |
    current := low.
    [ current <= high ] whileTrue: [
        common := current bitAnd: constantValue.
        common = 0 ifTrue: [ ^ false ].
        current := (current bitOr: ((1 << common highBit) - 1)) + 1 ].
    ^ true'.

"The lowest bit in the mask is the first bit that can change from zero to one."
add value: #DRNoneMaskConstraint value: #coversIntegersFrom:to: value: 'testing' value:
'coversIntegersFrom: low to: high
    (low > high or: [ constantValue = 0 ]) ifTrue: [ ^ true ].
    ^ (self hasValue: low) and: [
        high <= (low bitOr: ((constantValue bitAnd: constantValue negated) - 1)) ]'.

add value: #DRMaskedConstraint value: #includes: value: 'testing' value:
'includes: otherConstraint
    otherConstraint class = DRIntersectionConstraint ifTrue: [
        ^ self coversBounds: otherConstraint constraints closed: false
            otherwise: [ super includes: otherConstraint ] ].
    ^ super includes: otherConstraint'.

fix value: #DRUnionConstraint value: #includes:
    value: [ :source | source includesSubstring: 'otherConstraint isUnion ifTrue:' ]
    value: ((DRUnionConstraint >> #includes:) sourceCode
        copyReplaceAll: 'otherConstraint isUnion ifTrue:' with:
        '(otherConstraint isKindOf: DRMaskedConstraint) ifTrue: [
        ^ otherConstraint negated coversBounds: constraints closed: true
            otherwise: [ constraints anySatisfy: [ :c | c includes: otherConstraint ] ] ].
    otherConstraint isUnion ifTrue:').

fix value: #DRConditionalConstraintTest value: #testNotSupportedCases
    value: [ :source | source includesSubstring: '<expectedFailure>' ]
    value: ((DRConditionalConstraintTest >> #testNotSupportedCases) sourceCode
        copyReplaceAll: '<expectedFailure>' with: '').

add value: #DRConditionalConstraintTest value: #testMaskRangeContainment value: 'tests' value:
'testMaskRangeContainment
    { DRAnyMaskConstraint. DRNoneMaskConstraint } do: [ :class |
        0 to: 7 do: [ :mask |
            | predicate |
            predicate := class withValue: mask.
            -5 to: 4 do: [ :lo |
                lo to: 5 do: [ :hi |
                    self assert: (predicate includes: (DRIntersectionConstraint between: lo and: hi))
                        equals: ((lo + 1 to: hi - 1) allSatisfy: [ :i | predicate hasValue: i ]).
                    self assert: ((DRUnionConstraint less: lo greater: hi) includes: predicate)
                        equals: ((lo to: hi) noneSatisfy: [ :i | predicate hasValue: i ]) ] ] ] ]'.
