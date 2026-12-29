{ #instrumentImplementorsActions -> ClyShowMessageImplementorCommand.
  #instrumentSendersActions -> ClyShowMessageSenderCommand } do: [ :association |
    | command selector |
    command := association value.
    selector := association key.
    (command includesSelector: #executeRefactoring) ifTrue: [
        | old |
        old := command name , ' >> #execute)'.
        fix value: #DSSpyInstrumenter value: selector
            value: [ :source | source includesSubstring: old ]
            value: ((DSSpyInstrumenter >> selector) sourceCode
                copyReplaceAll: old with: command name , ' >> #executeRefactoring)') ] ].

"The Pharo 15 browser creates three tabs. Check each event in order."
(SystemVersion current major = 15) ifTrue: [
    fix value: #DSSpyInstrumenterTest value: #testInstrumentSpCodeBrowse
        value: [ :source | source includesSubstring: 'self registry size equals: 4' ]
        value: ((DSSpyInstrumenterTest >> #testInstrumentSpCodeBrowse) sourceCode
            copyReplaceAll: 'self assert: self registry size equals: 4.'
            with: 'self assert: (self registry collect: [ :each | each class name ]) asArray
        equals: #(DSBrowseRecord DSMorphTabRecord DSMorphTabRecord DSMorphTabRecord DSWindowOpenedRecord).') ].

"The clock can tick while the test reads the label. Check the whole capture interval."
fix value: #DSTimerWindowTest value: #setUp
    value: [ :source | source includesSubstring: 'timerWindow := DSTimerWindow new.' ]
    value: 'setUp
    | start |
    super setUp.
    start := Time now asSeconds.
    timerWindow := DSTimerWindow new.
    timerWindow setProperty: #testStartSeconds toValue: start'.

add value: #DSTimerWindowTest value: #assertClockLabel: value: 'asserting' value:
'assertClockLabel: text
    | start stop time |
    start := timerWindow valueOfProperty: #testStartSeconds.
    stop := Time now asSeconds.
    time := Time readFrom: text readStream.
    self assert: text equals: time print24.
    self assert: (time asSeconds - start \\ 86400) <= (stop - start \\ 86400)'.

fix value: #DSTimerWindowTest value: #testBuildLayout
    value: [ :source | source includesSubstring: 'submorphs second contents = Time current print24' ]
    value: ((DSTimerWindowTest >> #testBuildLayout) sourceCode
        copyReplaceAll: 'self assert: (submorphs second class = StringMorph and: submorphs second contents = Time current print24).'
        with: 'self assert: submorphs second class equals: StringMorph.
    self assertClockLabel: submorphs second contents.').

fix value: #DSTimerWindowTest value: #testCurrentTimeMorph
    value: [ :source | source includesSubstring: 'Time now asSeconds' ]
    value: 'testCurrentTimeMorph
    self assertClockLabel: self currentTimeMorph contents'.
