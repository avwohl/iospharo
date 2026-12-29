"Heap keeps the live elements in the first tally slots. It rejects public
indexed access. Use its array to merge and check those elements."

fix value: #Heap value: #growTo:
	value: [ :source | source includesSubstring: 'replaceFrom: 1 to: array size with: array' ]
	value:
'growTo: newSize
	| newArray |
	newArray := Array new: (newSize max: tally).
	newArray replaceFrom: 1 to: tally with: array startingAt: 1.
	array := newArray'.

fix value: #Heap value: #mergeFirst:middle:last:into:by:
	value: [ :source | source includesSubstring: 'val1 := self at: i1' ]
	value:
'mergeFirst: first middle: middle last: last into: dst by: aBlock
	| target |
	target := (dst isKindOf: Heap) ifTrue: [ dst array ] ifFalse: [ dst ].
	array mergeFirst: first middle: middle last: last into: target by: aBlock'.

fix value: #Heap value: #sort:
	value: [ :source | (source includesSubstring: 'mergeSortFrom: 1') and: [
		(source includesSubstring: 'sortBlock :=') not ] ]
	value:
'sort: aSortBlock
	| order |
	order := aSortBlock ifNil: [ self defaultSortBlock ].
	self mergeSortFrom: 1 to: tally by: order.
	sortBlock := order.
	indexUpdateBlock ifNotNil: [
		1 to: tally do: [ :index | self updateObjectIndex: index ] ]'.

fix value: #Heap value: #sorted:
	value: [ :source | source includesSubstring: 'self copy sort: aSortBlockOrNil' ]
	value:
'sorted: aSortBlockOrNil
	"Do not report positions in the copy to the owner of the original heap."
	^ self copy
		indexUpdateBlock: nil;
		sort: aSortBlockOrNil'.

fix value: #Heap value: #isSorted
	value: [ :source | source includesSubstring: 'elm := self at: index' ]
	value:
'isSorted
	^ self isSortedBy: self defaultSortBlock'.

fix value: #Heap value: #isSortedBy:
	value: [ :source | source includesSubstring: 'elm := self at: index' ]
	value:
'isSortedBy: aBlock
	2 to: tally do: [ :index |
		(aBlock value: (array at: index - 1) value: (array at: index))
			ifFalse: [ ^ false ] ].
	^ true'.

add value: #HeapTest value: #testTrimSpareCapacityAndGrow value: 'tests' value:
'testTrimSpareCapacityAndGrow
	| heap |
	heap := Heap new: 12.
	heap trim.
	self assert: heap array isEmpty.
	heap addAll: #(5 3 7).
	heap trim.
	self assert: heap array size equals: 3.
	heap add: 2.
	self assert: ((1 to: 4) collect: [ :i | heap removeFirst ]) asArray equals: #(2 3 5 7)'.

add value: #HeapTest value: #testSortPreservesHeapOrder value: 'tests' value:
'testSortPreservesHeapOrder
	| heap order |
	heap := Heap new: 12.
	heap addAll: #(1 5 2 5 4).
	self deny: heap isSorted.
	order := [ :a :b | a >= b ].
	heap sort: order.
	self assert: (heap isSortedBy: order).
	self assert: heap asArray equals: #(5 5 4 2 1).
	heap add: 6.
	self assert: ((1 to: 6) collect: [ :i | heap removeFirst ]) asArray equals: #(6 5 5 4 2 1)'.

add value: #HeapTest value: #testSortedCopyDoesNotChangeIndexes value: 'tests' value:
'testSortedCopyDoesNotChangeIndexes
	| heap indexes sorted |
	heap := Heap withAll: #(1 4 2).
	indexes := Dictionary new.
	heap indexUpdateBlock: [ :item :index | indexes at: item put: index ].
	sorted := heap sorted: [ :a :b | a >= b ].
	self assert: sorted asArray equals: #(4 2 1).
	self assert: heap first equals: 1.
	self assert: indexes isEmpty.
	heap sort.
	self assert: heap isSorted.
	self assert: (indexes at: 4) equals: 3.
	self assert: (indexes at: 2) equals: 2.
	self assert: (indexes at: 1) equals: 1'.

add value: #HeapTest value: #testMergeHeapRangesIntoArray value: 'tests' value:
'testMergeHeapRangesIntoArray
	| heap output |
	heap := Heap new: 8.
	heap addAll: #(1 5 2 6).
	output := Array new: 4.
	heap mergeFirst: 1 middle: 2 last: 4 into: output by: [ :a :b | a <= b ].
	self assert: output equals: #(1 2 5 6).
	self should: [ heap at: 1 ] raise: ShouldNotImplement'.
