"The SQLite baseline loads these extensions only up to Pharo 13."
add value: #SQLite3Library value: #stringFrom:at: value: 'fetching' value:
'stringFrom: aStatement at: aColumn
    ^ self apiColumnText: aStatement atColumn: aColumn'.

add value: #Random value: #nextInt: value: 'accessing' value:
'nextInt: aLimit
    ^ self nextInteger: aLimit'.
