"These tests create local changes on purpose. Answer the prompt only
 for the operation under test. All checks on the new state still run."

#(
    (IceMergeTest testMergeKeepsAnAddedPackage 'self workingCopy mergeCommit: mergeCommit.')
    (IceGitRepositoryWithSingleRemoteTest testPullKeepsAnAddedPackage 'self repository pullFrom: self remote.')
    (IcePackageRenameTest testMergeAfterARenameListsTheOldPackage '(repository branchNamed: ''other'') merge.')
    (IcePackageRenameTest testCheckoutAllPackagesUndoesTheRename 'repository checkoutAllPackages.')
) do: [ :each |
    | name selector call |
    name := each first.
    selector := each second.
    call := each third.
    (resolve value: name) ifNotNil: [ :cls |
        (cls includesSelector: selector) ifTrue: [
            | source index replacement |
            source := (cls >> selector) sourceCode.
            index := source findString: call startingAt: 1.
            (selector = #testPullKeepsAnAddedPackage and: [ index > 0 ]) ifTrue: [
                index := source findString: call startingAt: index + call size ].
            replacement := '[ ', call allButLast, ' ]', String cr,
                (selector = #testCheckoutAllPackagesUndoesTheRename
                    ifTrue: [ '        on: MCMergeOrLoadWarning
        do: [ :warning |
            (warning versions size = 1 and: [
                warning versions first package name asSymbol = self oldName asSymbol ])
                ifFalse: [ warning pass ].
            warning load ].' ]
                    ifFalse: [ '        on: IceExperimentalFeature
        do: [ :warning |
            (warning messageText includesSubstring: ''merge when there is a dirty working copy'')
                ifFalse: [ warning pass ].
            warning resume ].' ]).
            (index > 0 and: [ (source includesSubstring: 'on: IceExperimentalFeature') not and: [
                (source includesSubstring: 'on: MCMergeOrLoadWarning') not ] ]) ifTrue: [
                fix value: name value: selector value: [ :current | current = source ]
                    value: (source copyReplaceFrom: index to: index + call size - 1 with: replacement) ] ] ] ].
