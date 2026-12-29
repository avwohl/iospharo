"A directory for one solution can be the root of a memory file system.
The root has no package name. Read the name from the first class.
Tonel still checks every class against that package."
add value: #ExercismTonelReader value: #ensurePackagesAndTagsOfDefinitions:
    value: 'private' value: 'ensurePackagesAndTagsOfDefinitions: definitions
    self packageDirectory isRoot ifTrue: [
        definitions detect: #isClassDefinition ifFound: [ :definition |
            package := MCPackage named: definition packageName ] ].
    super ensurePackagesAndTagsOfDefinitions: definitions'.

fix value: #'ExercismTestRunner' value: #loadSourceDefinitionsFrom:
    value: [ :source | source includesSubstring: 'tonelReader := TonelReader fromExerciseDirectory:' ]
    value: (((resolve value: #'ExercismTestRunner') >> #loadSourceDefinitionsFrom:) sourceCode
        copyReplaceAll: 'tonelReader := TonelReader fromExerciseDirectory:' with: 'tonelReader := ExercismTonelReader fromExerciseDirectory:').
