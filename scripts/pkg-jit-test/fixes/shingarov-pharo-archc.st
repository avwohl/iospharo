add value: #AcInstrDecodeTest value: #testSparcNopAndSethi
    value: 'sparc' value: 'testSparcNopAndSethi
    | description |
    description := AcProcessorDescriptions sparcv8.
    self assert: (description decode: 16r01000000) name equals: ''nop''.
    self assert: (description decode: 16r01000001) name equals: ''sethi''.
    self assert: (description decode: 16r03000000) name equals: ''sethi''.'.
