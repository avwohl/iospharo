{ #testExitStatusOfSuccessfulCommand -> 'true'.
  #testExitStatusOfFailedCommand -> 'false' } do: [ :pair |
    | old new selector |
    selector := pair key.
    old := '/bin/' , pair value.
    new := '/usr/bin/' , pair value.
    (old asFileReference exists not and: [ new asFileReference isFile ]) ifTrue: [
        fix value: #ACPProcessLauncherTest value: selector
            value: [ :source | source includesSubstring: '''/bin/' ]
            value: ((ACPProcessLauncherTest >> selector) sourceCode
                copyReplaceAll: old with: new) ] ].

OSEnvironment current at: 'PKG_ACP_AGENT' ifPresent: [ :path |
    path asFileReference isFile ifFalse: [ self error: 'Missing ACP example agent' ].
    ACPSmokeTest agentPath: path ].
