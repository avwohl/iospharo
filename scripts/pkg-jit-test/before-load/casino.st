Metacello new baseline: 'Famix'; repository: 'github://moosetechnology/Famix:development/src';
    onConflict: [:e | e useIncoming]; load: #('Core' 'Basic' 'ModelJava' 'Famix-Deprecated').
Metacello new baseline: 'Famix2Java'; repository: 'github://moosetechnology/FAMIX2Java:v6/src';
    onConflict: [:e | e useIncoming]; load.
Metacello new baseline: 'Famix2Java'; repository: 'github://moosetechnology/FAMIX2Java:v6/src'; lock.
