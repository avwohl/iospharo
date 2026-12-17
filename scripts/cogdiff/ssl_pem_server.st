"Compare server-side PEM handling in fresh copies of the image prepared by
 ssl_pem_setup.st. Use the public Teapot fixture for this historical comparison.
 The test subclass closes a socket on failed accept so the headless runner can
 observe the client error and continue. See docs/ssl-pem-identity.md."
| log dir port probe pemText certOnly write check serve get serverClass |
log := OrderedCollection new.
dir := FileSystem workingDirectory / ('ssl-pem-' , Time millisecondClockValue printString).
dir ensureCreateDirectory.
serverClass := (ZnSecureServer << #SslPemCheckServer)
	package: 'SslPemCheck';
	install.
serverClass compile: 'serveConnectionsOn: listeningSocket
	| stream socket |
	socket := listeningSocket waitForAcceptFor: self acceptWaitTimeout.
	socket ifNil: [ ^ self noteAcceptWaitTimedOut ].
	stream := [ self socketStreamOn: socket ] on: Error do: [ :e | socket destroy. ^ nil ].
	[ [ [ self executeRequestResponseLoopOn: stream ]
		ensure: [ self logConnectionClosed: stream. self closeSocketStream: stream ] ]
			ifCurtailed: [ socket destroy ] ]
				forkAt: Processor lowIOPriority
				named: self workerProcessName' classified: 'request handling'.
probe := Socket newTCP.
probe listenOn: 0 backlogSize: 1 interface: #[ 127 0 0 1 ].
port := probe localPort.
probe destroy.
pemText := (TeapotSslTest selector: #testHttpsGet) pemContent.
certOnly := pemText copyUpToSubstring: '-----BEGIN RSA PRIVATE KEY-----'.
write := [ :name :text | (dir / name) ensureDelete. (dir / name) writeStreamDo: [ :s | s nextPutAll: text ]. (dir / name) fullName ].
check := [ :name :aBlock | | line |
	line := name , ': ' , ([ aBlock value printString ]
		on: Error
		do: [ :e | 'ERROR ' , e class name , ((e isKindOf: MessageNotUnderstood) ifTrue: [ ' ' , e message selector printString ] ifFalse: [ '' ]) ]).
	log add: line ].
serve := [ :certPath | | server |
	server := serverClass on: port.
	server certificate: certPath.
	server bindingAddress: #[ 127 0 0 1 ].
	server delegate: (ZnDefaultServerDelegate new
		map: 'ssl' to: [ :request | ZnResponse ok: (ZnEntity text: 'secure') ];
		yourself).
	server start.
	server ].
get := [ :server | ZnClient new timeout: 8; get: 'https://127.0.0.1:' , port printString , '/ssl' ].

check value: 'S1 server with a good PEM file, GET' value: [ | server |
	server := serve value: (write value: 'good.pem' value: pemText).
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S2 path to a file that is not there' value: [ | server |
	server := serve value: (dir / 'absent.pem') fullName.
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S3 file with a certificate and no key' value: [ | server |
	server := serve value: (write value: 'nokey.pem' value: certOnly).
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S4 file with garbage' value: [ | server |
	server := serve value: (write value: 'garbage.pem' value: 'this is not a PEM file').
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S5 two connections one after the other' value: [ | server |
	server := serve value: (write value: 'good.pem' value: pemText).
	[ { get value: server. get value: server } ] ensure: [ server stop ] ].
check value: 'S6 stop and start the same server' value: [ | server first |
	server := serve value: (write value: 'good.pem' value: pemText).
	[ first := get value: server.
	server stop.
	server start.
	{ first. get value: server } ] ensure: [ server stop ] ].
dir ensureDeleteAll.
serverClass removeFromSystem.

String streamContents: [ :s | log do: [ :each | s nextPutAll: each ] separatedBy: [ s lf ] ]
