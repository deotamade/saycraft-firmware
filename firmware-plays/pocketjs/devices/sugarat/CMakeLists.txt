idf_component_register(SRCS animation.c display.c font.c surface.c qrcodegen.c montserrat_14.c montserrat_20.c montserrat_32.c
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_timer heap freertos)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
