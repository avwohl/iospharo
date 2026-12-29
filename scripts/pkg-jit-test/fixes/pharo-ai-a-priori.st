"A candidate needs its own counts when the algorithm joins itemsets."
add value: #APrioriItemset value: #postCopy value: 'copying' value:
'postCopy
    super postCopy.
    metricsValues := metricsValues copy'.
