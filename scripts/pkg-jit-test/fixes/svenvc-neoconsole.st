"Bind the listener before start returns. Let the system select an unused port."
fix value: #NeoConsoleTelnetServerTests value: #setUp
    value: [ :source | source includesSubstring: 'NeoConsoleTelnetServer new start' ]
    value: 'setUp
    super setUp.
    server := NeoConsoleTelnetServer new port: 0; start; yourself'.

fix value: #NeoConsoleTelnetServer value: #start
    value: [ :source | source includesSubstring: 'self listenLoop' ]
    value: 'start
    self stop.
    self initializeServerSocket.
    port := serverSocket localPort.
    self class register: self.
    process := [ self listenLoop ]
        forkAt: Processor highIOPriority
        named: self serverProcessName'.

fix value: #NeoConsoleTelnetServer value: #listenLoop
    value: [ :source | source includesSubstring: 'self initializeServerSocket' ]
    value: 'listenLoop
    [ [ serverSocket isValid ifFalse: [
            self releaseServerSocket.
            self initializeServerSocket ].
        self serveConnectionsOn: serverSocket ] repeat ]
        ensure: [ self releaseServerSocket ]'.
