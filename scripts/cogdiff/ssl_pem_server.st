"ssl_pem_server.st -- a ZnSecureServer whose certificate name is the path of a
 PEM file, one line for each check, to compare our VM with stock Cog.

   VMRUN_IMAGE=<image with Zinc and Zodiac> scripts/vmrun.sh eval cog  scripts/cogdiff/ssl_pem_server.st
   VMRUN_IMAGE=<the same image>             scripts/vmrun.sh eval ours scripts/cogdiff/ssl_pem_server.st

 Zodiac says (ZdcPluginSSLSession>>certificateName:): 'OpenSSL: The name is
 the full path to a .pem file'.  The macOS plugin of stock Cog uses the name
 only as a keychain query, so a path finds no identity.  Our macOS plugin reads
 the file (one certificate and one private key), builds a PKCS#12 blob in
 memory and imports it with kSecImportToMemoryOnly: no keychain is touched.
 The PEM text is the public test key of the package zeroflag/Teapot (1024 bit
 RSA).  The server listens on a free port of 127.0.0.1 (found with a probe socket).  The subclass SslPemCheckServer only catches the Error of a failed accept
 (an unhandled Error in the listen process ends the VM in eval mode, on both
 VMs).  The client is a ZnClient
 that goes to the same port with a timeout of 8 seconds.

 Measured 2026-11-17 (stock Cog v12.0.6 and our VM before the change: the same
 six lines; our VM with the change: the lines marked ours+):
   S1 good PEM file      Cog: ERROR ConnectionClosed   ours+: 'secure'
   S2 file not there     both: ERROR ConnectionClosed
   S3 certificate, no key  both: ERROR ConnectionClosed
   S4 garbage            both: ERROR ConnectionClosed
   S5 two connections    Cog: ERROR ConnectionClosed   ours+: #('secure' 'secure')
   S6 stop and start     Cog: ERROR ConnectionClosed   ours+: #('secure' 'secure')"
| log dir port probe pemText write check serve get serverClass |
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
pemText := [ :withCert :withKey :garbage | String streamContents: [ :s |
	garbage ifTrue: [ s nextPutAll: 'this is not a PEM file'; crlf ].
	withCert ifTrue: [ {
		'-----BEGIN CERTIFICATE-----'.
		'MIICAzCCAWwCCQDqdNQzO71rWzANBgkqhkiG9w0BAQUFADBFMQswCQYDVQQGEwJB'.
		'VTETMBEGA1UECBMKU29tZS1TdGF0ZTEhMB8GA1UEChMYSW50ZXJuZXQgV2lkZ2l0'.
		'cyBQdHkgTHRkMCAXDTE3MDYyNDA4MDM1OVoYDzIxMTcwNTMxMDgwMzU5WjBFMQsw'.
		'CQYDVQQGEwJBVTETMBEGA1UECBMKU29tZS1TdGF0ZTEhMB8GA1UEChMYSW50ZXJu'.
		'ZXQgV2lkZ2l0cyBQdHkgTHRkMIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDk'.
		'ysKeTfdTjx0l573Ag4ITy80env0TfKGdyjlHkehuzQBQsg+DiyQs2Ckr9GaaZIOe'.
		'BW/6btvHG51aGG+Fz2WtHY4MetyLJ/zy5PlzjOeGvRwAUwla0JZX8fB8poKgNXkm'.
		'gVeuCA3PKPnE6Ba1ucofvdtIsDMqpbABLMxdjhvagQIDAQABMA0GCSqGSIb3DQEB'.
		'BQUAA4GBAEf6vsOCHtWJT760Wdm606TWpY+EbxKdXViEtWaDT0K91HBrGqBnSvgC'.
		'1ByDRKz1L3UyfUjgaP04Iuy3aAUtUZ188A4YfC1XLcYln3K/3NNP4+S272R09Nne'.
		'kV7vvJt4I8vubjEo3Ihassy4PVTwcf6JnUBIdK7p4k+yAupHjzof'.
		'-----END CERTIFICATE-----'.
	} do: [ :line | s nextPutAll: line; crlf ] ].
	withKey ifTrue: [ {
		'-----BEGIN RSA PRIVATE KEY-----'.
		'MIICXQIBAAKBgQDkysKeTfdTjx0l573Ag4ITy80env0TfKGdyjlHkehuzQBQsg+D'.
		'iyQs2Ckr9GaaZIOeBW/6btvHG51aGG+Fz2WtHY4MetyLJ/zy5PlzjOeGvRwAUwla'.
		'0JZX8fB8poKgNXkmgVeuCA3PKPnE6Ba1ucofvdtIsDMqpbABLMxdjhvagQIDAQAB'.
		'AoGAG501XDIA1f8B/5820dONkaIZgcaiuQVj5E2SGEdODIGFtjenk7LpjNgSMBHx'.
		'iFT1Zc82Mr3KnP+CQGuOmlHr7XylvmFM29x/cLd4HSvZNdg6pMrzuv/ILC27GLfU'.
		'gDGAVmyeBiyMTOLk6TJ/LElIrt+HABaHaa43XH/mF3VjAoECQQDzc3aDXCOOBvlA'.
		'mV3TgMEIuP9vEq5dgdz7bYZSVutc605AYo/1c9TkmlMy722/abQm0IpT1XRNjTmc'.
		'HT+Y5gb5AkEA8JXcGS9T0L5Vl2cel9wiad5oNbLGfG17nQQUl3LXikfPrcBGDmD4'.
		'aoEZkScPx3gKfawwKw8wsUwus30aWZapyQJBAJ5IqftKQsuq+Q/pJznGcrsrHNio'.
		'urmNH5JRaY3LeYeWbfAqpRKfVwGy3Pk29pIHNdwupmFPXSi284fu9FSC6nECQQDV'.
		'w+IPwpyPcj7syuRE/ITbWpFvfQydjE30YqbFNnZLWKkv8hKNPh4by9/iuDlt+7we'.
		'k/ssl0+liVJJixP5nEP5AkB8dFXPvAsxeTHCPMwAsJlPnxRodktuY7SlEUqqEpex'.
		'yxwciD3/Fyai686sj5iYiOuy2xcxaFZvJ1K1J/aCvwhK'.
		'-----END RSA PRIVATE KEY-----'.
	} do: [ :line | s nextPutAll: line; crlf ] ] ] ].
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
	server := serve value: (write value: 'good.pem' value: (pemText value: true value: true value: false)).
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S2 path to a file that is not there' value: [ | server |
	server := serve value: (dir / 'absent.pem') fullName.
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S3 file with a certificate and no key' value: [ | server |
	server := serve value: (write value: 'nokey.pem' value: (pemText value: true value: false value: false)).
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S4 file with garbage' value: [ | server |
	server := serve value: (write value: 'garbage.pem' value: (pemText value: false value: false value: true)).
	[ get value: server ] ensure: [ server stop ] ].
check value: 'S5 two connections one after the other' value: [ | server |
	server := serve value: (write value: 'good.pem' value: (pemText value: true value: true value: false)).
	[ { get value: server. get value: server } ] ensure: [ server stop ] ].
check value: 'S6 stop and start the same server' value: [ | server first |
	server := serve value: (write value: 'good.pem' value: (pemText value: true value: true value: false)).
	[ first := get value: server.
	server stop.
	server start.
	{ first. get value: server } ] ensure: [ server stop ] ].
dir ensureDeleteAll.
serverClass removeFromSystem.

String streamContents: [ :s | log do: [ :each | s nextPutAll: each ] separatedBy: [ s lf ] ]
