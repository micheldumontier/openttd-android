add_files(
    cocoa_keys.h
    cocoa_v.h
    cocoa_v.mm
    cocoa_wnd.h
    cocoa_wnd.mm
    CONDITION APPLE
)

add_files(
    diorama.cpp
    diorama.h
    diorama_audio.cpp
    diorama_audio.h
    cocoa_ogl.h
    cocoa_ogl.mm
    CONDITION APPLE AND OPENGL_FOUND
)

add_files(
    diorama.cpp
    diorama_audio.cpp
    CONDITION ANDROID AND OPENGL_FOUND
)
