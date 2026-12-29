"Standalone GLib can run without the GTK package."
(Smalltalk globals includesKey: #GtkSameThreadRunner) ifFalse: [
    add value: #GlibStandaloneRunLoop value: #naturalRunner value: 'accessing' value:
'naturalRunner
    ^ TFSameThreadRunner uniqueInstance' ].
