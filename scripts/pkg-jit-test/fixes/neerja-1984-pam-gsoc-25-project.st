"Load the same tables as the interactive reciter before the first case."
AlphabetUtility initializeDictionary.
PunctuationUtility initializeDictionary.
PhonemeToIPAConvertor initializeDictionary.

"Use the samples in the test directory. Keep the user documents unchanged."

fix value: #'PAMDspUtility class' value: #initializeWithLabel:folderName:
    value: [ :source | source includesSubstring: 'FileLocator documents / aFolderName' ]
    value: (((resolve value: #'PAMDspUtility class') >> #initializeWithLabel:folderName:) sourceCode
        copyReplaceAll: 'FileLocator documents / aFolderName' with: 'FileLocator imageDirectory / aFolderName').

"A translated Intel VM reports the CPU of the host Mac. The Intel
library only supports PortAudio. It aborts if asked for CoreAudio."
(DSP class includesSelector: #rendererType) ifTrue: [
    fix value: #'DSP class' value: #rendererType
        value: [ :source | source includesSubstring: 'OSPlatform current processorArchitecture = ''arm64''' ]
        value: ((DSP class >> #rendererType) sourceCode
            copyReplaceAll: 'OSPlatform current processorArchitecture = ''arm64'''
            with: '(OSPlatform current processorArchitecture = ''arm64'' and: [
                (OSPlatform current respondsTo: #isTranslated) not or: [
                    OSPlatform current isTranslated not ] ])') ].
