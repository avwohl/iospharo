"SDL can create a window directly even when the image uses the null driver."
fix value: #SDL_Window value: #destroy
    value: [ :source | source includesSubstring: 'OSSDL2Driver current unregisterWindowWithId:' ]
    value: 'destroy
    | driver |
    driver := OSSDL2Driver current.
    (driver respondsTo: #unregisterWindowWithId:) ifTrue: [
        driver unregisterWindowWithId: self windowID ].
    self primDestroy.
    handle beNull'.
