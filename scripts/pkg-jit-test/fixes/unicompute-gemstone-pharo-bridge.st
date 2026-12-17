"MockGbsSession answers itself as its server interface. The login report
 asks that interface for both native traversal reports. The inherited
 methods delegate straight back to the mock until the VM runs out of memory.
 Model a server with no native transport and allow explicit stub reports."

((MockGbsSession >> #serverInterface) sourceCode includesSubstring: '^ self') ifTrue: [
	#(nativeStoreTraversalCapabilityReport nativeMaterializationTraversalCapabilityReport)
		do: [ :selector |
			add value: #MockGbsSession value: selector value: 'mocking'
				value: selector asString, '
	^ self stubs at: #', selector asString, ' ifAbsent: [
		Dictionary new at: #nativeGciTransportsEnabled put: false; yourself ]' ] ].
