"On macOS an enabled SO_BROADCAST still cannot supply a missing route.
 Check the kernel option as well as the exception on the disabled path.
 Only accept EHOSTUNREACH for the enabled send. Other send errors and
 NoBroadcastAllowed must still fail the test. Release both sockets."

Smalltalk os isMacOS ifTrue: [
	fix value: #UDPSocketTest value: #testUDPBroadcastError
		value: [ :source | (source includesSubstring: 'Socket newUDP')
			and: [ source includesSubstring: 'shouldnt:' ] ]
		value:
'testUDPBroadcastError
	| socket address |
	address := #[255 255 255 255].
	socket := Socket newUDP.
	[ socket setOption: ''SO_BROADCAST'' value: false.
	  self assert: (socket getOption: ''SO_BROADCAST'') last equals: 0.
	  self should: [ socket sendUDPData: #[] toHost: address port: 1950 ]
		raise: NoBroadcastAllowed ]
		ensure: [ socket destroy ].

	socket := Socket newUDP.
	[ socket setOption: ''SO_BROADCAST'' value: true.
	  self deny: (socket getOption: ''SO_BROADCAST'') last equals: 0.
	  [ socket sendUDPData: #[] toHost: address port: 1 ]
		on: SocketError do: [ :error |
			"Darwin EHOSTUNREACH. The interface has no broadcast route."
			socket socketError = 65 ifFalse: [ error pass ] ] ]
		ensure: [ socket destroy ]' ].
