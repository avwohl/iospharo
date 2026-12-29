"Use the OpenSSL library for this VM. The system library can have a different ABI."
#(macLibraryName macModuleName) do: [ :selector |
    fix value: #LcLibCrypto value: selector
        value: [ :source | source includesSubstring: 'libcrypto.1.1.dylib' ]
        value: selector asString , '
    | finder |
    finder := FFIMacLibraryFinder new.
    finder userPaths: { Smalltalk vm binary parent fullName }.
    ^ finder findAnyLibrary: #(''libcrypto.3.dylib'' ''libcrypto.1.1.dylib'')' ].
