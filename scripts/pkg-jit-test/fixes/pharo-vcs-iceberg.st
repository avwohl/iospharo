"Use the same test repositories for both transports. Only the transfer
uses a local mirror. Iceberg selects the URL, handles an authentication
failure, sets the origin and checks out the requested revision."

(OSPlatform current environment at: 'PKG_ICE_FIXTURES' ifAbsent: [ nil ]) ifNotNil: [ :directory |
    (Smalltalk globals includesKey: #IceLocalTestClone) ifFalse: [
        (IceGitLibGitClone << #IceLocalTestClone)
            sharedVariables: { #AllowSSH. #Requests };
            package: 'Iceberg-Tests-MetacelloIntegration';
            install ].

add value: #'IceLocalTestClone class' value: #allowSSH: value: 'private' value:
'allowSSH: enabled
    AllowSSH := enabled.
    Requests := OrderedCollection new'.

add value: #'IceLocalTestClone class' value: #requests value: 'private' value:
'requests
    ^ Requests asArray'.

add value: #'IceLocalTestClone' value: #execute value: 'private' value:
'execute
    Requests add: url.
    ((url beginsWith: ''git@'') and: [ AllowSSH not ]) ifTrue: [
        IceAuthenticationError signal: ''No test identity'' ].
    ^ super execute'.

add value: #'IceLocalTestClone' value: #cloneRepo:cloneOptions:remainingRetries: value: 'private' value:
'cloneRepo: repo cloneOptions: options remainingRetries: retries
    | directory name mirror |
    directory := OSPlatform current environment at: ''PKG_ICE_FIXTURES''.
    name := (url copyAfterLast: $/) withoutSuffix: ''.git''.
    (name beginsWith: ''test-'') ifFalse: [ self error: ''Unexpected test repository'' ].
    mirror := directory asFileReference / (name , ''.git'').
    mirror isDirectory ifFalse: [ self error: ''Missing local Git mirror for '' , name ].
    repo clone: mirror fullName options: options'.

add value: #'IceMetacelloIntegrationTest' value: #checkCloneWithSSH: value: 'private' value:
'checkCloneWithSSH: available
    | settings previous transport ssh https wanted |
    settings := IceGitOperationSettings uniqueInstance.
    previous := settings cloneOperationClass.
    transport := Smalltalk globals at: #IceLocalTestClone.
    transport allowSSH: available.
    ssh := ''git@github.com:pharo-vcs/'' , self repositoryName , ''.git''.
    https := ''https://github.com/pharo-vcs/'' , self repositoryName , ''.git''.
    wanted := self isTestingSSH
        ifTrue: [ available ifTrue: [ { ssh } ] ifFalse: [ { ssh. https } ] ]
        ifFalse: [ { https } ].
    [ settings cloneOperationClass: transport.
      self installBaseline.
      repository := self repositoryForTest.
      self assert: transport requests equals: wanted.
      self assert: repository origin url equals: wanted last ]
        ensure: [ settings cloneOperationClass: previous ]'.

fix value: #'IceMetacelloIntegrationTest' value: #testInstallBaselineWhenNoSSHIsAvailableUsesHTTPS
    value: [ :source | source includesSubstring: 'self isTestingSSH' ]
    value: 'testInstallBaselineWhenNoSSHIsAvailableUsesHTTPS
    self checkCloneWithSSH: false'.

fix value: #'IceMetacelloIntegrationTest' value: #testInstallBaselineWhenSSHIsAvailableUsesSSH
    value: [ :source | source includesSubstring: 'self isTestingSSH' ]
    value: 'testInstallBaselineWhenSSHIsAvailableUsesSSH
    self checkCloneWithSSH: true'.

].

"A new Git repository needs its first commit before branch and tag operations."
#(    testRepositoryHasProjectFile
    testAccessingNonExistingTagRaisesException
    testBranchAlreadyExistsErrorInformsExistingBranchName
    testCreateExistingBranchRaisesError
    testCreateExistingTagRaisesError
    testDeleteTagDoesNotListListsDeletedTag
    testListBranchesListsNewBranch
    testListBranchesListsNewBranchWithSlashes
    testListTagsListsNewTag
    testListTagsOfACommitWithNoTagsReturnsEmptyCollection
    testListTagsOfACommitWithTagsReturnsTagCollection
    testSwitchToExistingBranchNameChangesRepositoryHead
    testSwitchToExistingBranchNameWithSlashesChangesRepositoryHead
    testTagAlreadyExistsErrorInformsExistingTagName
) do: [ :selector |
    (IceBornRepositoryTest includesSelector: selector) ifTrue: [
        fix value: #IceBornRepositoryTest value: selector
            value: [ :src | src includesSubstring: 'head isUnbornBranch ifTrue: [ ^ self skip ].' ]
            value: ((IceBornRepositoryTest >> selector) sourceCode
                copyReplaceAll: 'head isUnbornBranch ifTrue: [ ^ self skip ].'
                with: 'head isUnbornBranch ifTrue: [
        self repository workingCopy addPackageNamed: self packageName1.
        self repository commitWithMessage: ''Initial commit'' ].') ] ].

fix value: #'IceBornRepositoryTest' value: #testDeleteRepositoryDeletesLocation
    value: [ :source | source includesSubstring: 'fixture isGit ifFalse: [ ^ self skip ].' ]
    value: 'testDeleteRepositoryDeletesLocation

	"Test valid only for git backend. Other backends may not have location"
	fixture isGit ifFalse: [
        self repository register.
        self assert: (IceRepository registry includes: self repository).
        self repository delete.
        ^ self deny: (IceRepository registry includes: self repository) ].

	self assert: self repository location exists.

	self repository delete.
	self deny: self repository location exists.'.

fix value: #'IceBornRepositoryTest' value: #testRepositoryHasProjectFile
    value: [ :source | source includesSubstring: 'fixture factory isGit ifFalse: [ ^ self skip ].' ]
    value: 'testRepositoryHasProjectFile

	fixture factory isGit ifFalse: [
        self assert: self repository workingCopy project isNotNil.
        ^ self assert: (self repository workingCopy project packageNames includes: self packageName1) ].
	self repository head isUnbornBranch ifTrue: [
        self repository workingCopy addPackageNamed: self packageName1.
        self repository commitWithMessage: ''Initial commit'' ].

	self assert: (self repository location / ''.project'') exists'.

fix value: #'IceRepositoryWithSingleRemoteTest' value: #testPushPushesTags
    value: [ :source | source includesSubstring: 'self skip' ]
    value: 'testPushPushesTags

	self repository pull.
	self repository createTag: ''exampleTag''.
	self repository pushTo: self remote.

	self assert: (self remoteRepository tagNames includes: ''exampleTag'')'.

fix value: #'IceCherryPickBrowserTest' value: #testWindowOnMethodConflict
    value: [ :source | source includesSubstring: 'self skip.' ]
    value: 'testWindowOnMethodConflict

	| commitToCherryPick presenter |
	self flag: #todo. "Tt''s a feature that''s not available in menus yet, and it randomly fails on CI."


	self repository workingCopy addPackageNamed: self packageName1.
	self repository workingCopy
		createClass: ''TestClass2''
		inPackage: self packageName1 asSymbol.
	self repository commitWithMessage: ''Adding test class''.
	self repository createBranch: ''b2''.
	self repository workingCopy addPackageNamed: self packageName1.
	self repository workingCopy
		createMethod: ''m1 ^42''
		inClass: ''TestClass2''.
	self repository commitWithMessage: ''Adding Method''.
	commitToCherryPick := fixture repository head.
	self repository checkoutBranch: ''master''.
	self repository workingCopy addPackageNamed: self packageName1.
	self repository workingCopy
		createMethod: ''m1 ^36''
		inClass: ''TestClass2''.
	self repository commitWithMessage: ''Adding the same method in master''.
	presenter := IceTipCherrypickPreviewBrowser
		onCommitish: commitToCherryPick.
	presenter open.
	presenter doCherryPick.
	self assert: 	(self repository workingCopy environment ask classNamed: ''TestClass2'')
		methods first sourceCode equals: ''m1 ^42'''.

add value: #'IceMemoryLocalBranch' value: #pushTo: value: 'API - remotes' value:
'pushTo: remote
    | destination versions tags receiver |
    destination := remote remoteRepository.
    versions := self commits collect: [ :each | each mcCommit info ].
    destination branchNamed: self name ifPresent: [ :upstream |
        (versions includes: upstream commit mcCommit info) ifFalse: [
            self error: ''The remote branch has diverged'' ] ] ifAbsent: [ ].
    tags := repository tags select: [ :tag | versions includes: tag commit mcCommit info ].
    tags do: [ :tag |
        (destination hasTagNamed: tag name) ifTrue: [
            (destination tagNamed: tag name) commit id = tag commit id ifFalse: [
                IceTagAlreadyExists signal: tag name ] ] ].
    receiver := IceMemoryRemote name: remote name remoteRepository: repository
        branchRepository: destination branchRepository.
    receiver localRepository: destination.
    receiver fetchCommitsThat: [ :version | versions includes: version ].
    tags do: [ :tag |
        destination tagsAt: tag name put: (IceMemoryCommit new
            repository: destination; mcCommit: tag commit mcCommit; yourself) ].
    remote fetch'.
