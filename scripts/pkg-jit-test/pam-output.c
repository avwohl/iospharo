/*
 * PAM plays audio. It does not need a microphone. The Intel version
 * of Faust asks for all input channels, even for a synthesizer.
 * Report that there is no default input device. The linker exports
 * all other functions from the PortAudio library that Phausto supplies.
 */
int Pa_GetDefaultInputDevice(void) {
    return -1; /* paNoDevice */
}
