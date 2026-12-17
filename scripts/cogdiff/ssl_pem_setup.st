"Prepare a disposable Pharo 15 image for ssl_pem_server.st and the focused
 Teapot check. Keep the image's Zinc and Zodiac classes. Loading all of
 Zinc over this image leaves an obsolete ZnConstants. See docs/ssl-pem-identity.md."
| loader zinc server |
zinc := (OSEnvironment current at: 'SSL_ZINC') asFileReference /
    'repository' / 'Zinc-Zodiac-Core.package' / 'ZnSecureServer.class'.
server := (ZnMultiThreadedServer << #ZnSecureServer)
    slots: { #certificate };
    package: 'Zinc-Zodiac-Core';
    install.
(zinc / 'instance') files do: [ :file |
    | lines |
    lines := file contents lines.
    server compile: (String cr join: lines allButFirst) classified: lines first ].
loader := MCPackageLoader new.
#('Teapot-Core' 'Teapot-Tests') do: [ :package |
    | folder |
    folder := (OSEnvironment current at: 'SSL_TEAPOT') asFileReference / 'source' / package.
    folder files do: [ :file |
        (file extension = 'st' and: [ file basename ~= 'package.st' ]) ifTrue: [
            (TonelParser parseString: file contents) do: [ :d |
                d ifNotNil: [ loader addDefinition: d ] ] ] ] ].
[ loader load ] on: Warning do: [ :w | w resume ]!

"Teapot skips this method and comments out its GET. ZnEasy returns a response.
 Keep the PEM in the run directory and restrict the server to loopback."
TeapotSslTest compile: 'testHttpsGet
    | result |
    result := ZnEasy get: ''https://127.0.0.1:1443/ssl''.
    self assert: result contents equals: ''secure''.' classified: 'tests'!
TeapotSslTest compile: 'pemFile
    ^ FileSystem workingDirectory / ''test-teapot-ssl.pem''' classified: 'private'!
TeapotSslTest compile: ((TeapotSslTest >> #setUp) sourceCode
    copyReplaceAll: '(ZnSecureServer on: 1443)'
    with: '(ZnSecureServer on: 1443) bindingAddress: #[127 0 0 1];')
    classified: 'initialization'!
