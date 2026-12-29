fix value: #'C2CoverageCollector' value: #install
    value: [ :source | source includesSubstring: 'RBLiteralValueNode' ]
    value: (((resolve value: #'C2CoverageCollector') >> #install) sourceCode
        copyReplaceAll: 'RBLiteralValueNode' with: 'OCLiteralValueNode').

"The collector now installs one link for each node. Keep the links
during the test and check that the collector detaches all of them."
add value: #C2CoverageCollector value: #installedLinks value: 'accessing'
    value: 'installedLinks
    ^ links asArray'.
#(testBasicCoverage testNodeCoverage testNodeCoverage2) do: [ :selector |
    | original replacement |
    original := (C2CoverageCollectorTest >> selector) sourceCode.
    replacement := original copyReplaceAll: '| cov res |' with: '| cov res installed |'.
    replacement := replacement copyReplaceAll: 'cov runOn: ['
        with: 'cov runOn: [ installed := cov installedLinks.'.
    replacement := replacement copyReplaceAll: 'self deny: cov metalink hasNodes. "metaliks where removed"'
        with: 'self assert: installed size equals: cov nodes size.
    self denyEmpty: installed.
    installed do: [ :link | self deny: link hasNodes ].
    self assertEmpty: cov installedLinks.'.
    fix value: #C2CoverageCollectorTest value: selector
        value: [ :source | source includesSubstring: 'cov metalink hasNodes' ]
        value: replacement ].

"An empty method has no statements that can trigger a sequence link.
Install the link on method entry and record the same sequence path."

fix value: #'C2CoverageCollector' value: #install
    value: [ :source | source includesSubstring: 'node link: metalink.' ]
    value: (((resolve value: #'C2CoverageCollector') >> #install) sourceCode
        copyReplaceAll: 'node link: metalink.' with: '((node statements isEmpty and: [ node parent isMethod ]) ifTrue: [ node parent ] ifFalse: [ node ]) link: metalink.').

"Two methods can have identical syntax. Keep their nodes separate."

fix value: #'C2IncrementalResult' value: #collectResult:
    value: [ :source | source includesSubstring: 'inject: Dictionary new' ]
    value: (((resolve value: #'C2IncrementalResult') >> #collectResult:) sourceCode
        copyReplaceAll: 'inject: Dictionary new' with: 'inject: IdentityDictionary new').
