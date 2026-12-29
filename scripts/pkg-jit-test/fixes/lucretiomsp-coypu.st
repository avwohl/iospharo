"The local performer uses the sample indices as notes."
#(PerformerLocal 'PerformerLocal class') do: [ :name |
    add value: name value: #sounds:indexes:to: value: 'playing' value:
    'sounds: names indexes: indices to: sequencer
    names do: [ :name |
        sequencer phaustoGateDestinations: name , ''Trigger'';
            phaustoNoteDestinations: name , ''Freq'' ].
    sequencer notes: indices' ].

fix value: #Sequencer value: #durations:
    value: [ :source | source includesSubstring: 'durations := anArray asDirtPureNotes' ]
    value: 'durations: anArray
    durations := anArray asDirtPureNotes ifEmpty: [ #(1) ]'.

"Test the full print representation, including the gate count."
fix value: #SequencerTest value: #testPrinting
    value: [ :source | source includesSubstring: 'a SequencerMono with gates:' ]
    value: ((SequencerTest >> #testPrinting) sourceCode
        copyReplaceAll: 'a SequencerMono with gates:' with: 'a SequencerMono - 4 gates -  with gates:').

OSPlatform current isMacOS ifTrue: [
    | library |
    library := OSEnvironment current at: 'PKG_PORTMIDI_LIBRARY' ifAbsent: [
        (FileLocator imageDirectory / PortMidiLibrary uniqueInstance macLibraryName) fullName ].
    library asFileReference isFile ifFalse: [ self error: 'Cannot find the PortMidi library' ].
    fix value: #PortMidiLibrary value: #macLibraryName
        value: [ :source | source includesSubstring: 'libportmidi' ]
        value: 'macLibraryName
    ^ ' , library printString ].

OSEnvironment current at: 'PKG_MIDI_LOOPBACK' ifPresent: [ :port |
    #(MIDIReceiverTest MIDISenderTest) do: [ :name |
        | test |
        test := resolve value: name.
        #(setUp setup) do: [ :sel |
            (test includesSelector: sel) ifTrue: [
                fix value: name value: sel
                    value: [ :source | source includesSubstring: 'IAC Driver Bus 1' ]
                    value: ((test >> sel) sourceCode
                        copyReplaceAll: 'IAC Driver Bus 1' printString with: port printString) ] ] ] ].
