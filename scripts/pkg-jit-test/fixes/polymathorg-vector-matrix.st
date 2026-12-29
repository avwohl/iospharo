"A matrix copy must have its own rows. Recompute the decomposition on demand."
add value: #PMMatrix value: #postCopy value: 'copying' value:
'postCopy
    super postCopy.
    rows := rows collect: [ :row | row copy ].
    lupDecomposition := nil'.

"Copy each row before QR changes it. A vector copy can still share its elements."
fix value: #PMMatrix value: #qrFactorizationWithPivoting
    value: [ :source | source includesSubstring: 'PMMatrix rows: rows deepCopy' ]
    value: ((PMMatrix >> #qrFactorizationWithPivoting) sourceCode
        copyReplaceAll: 'PMMatrix rows: rows deepCopy' with: 'PMMatrix rows: (rows collect: #copy)').

(Smalltalk globals at: #PMQRDecomposition ifAbsent: [ nil ]) ifNotNil: [ :cls |
    (cls includesSelector: #initialRMatrix) ifTrue: [
        fix value: #PMQRDecomposition value: #initialRMatrix
            value: [ :source | source includesSubstring: 'matrixToDecompose rows deepCopy' ]
            value: 'initialRMatrix
    ^ PMMatrix rows: (matrixToDecompose rows collect: #copy)' ] ].
