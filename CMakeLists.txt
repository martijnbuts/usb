# Doom (PrBoom 2.5, GPL v2 or later) as an ESP-IDF component
file(GLOB sources "prboom/*.c")
list(FILTER sources EXCLUDE REGEX "/(d_server|i_main|z_bmalloc)\\.c$")
idf_component_register(
    SRCS ${sources} "port/doom_port.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "port" "prboom"
    LDFRAGMENTS "doom_engine.lf")
target_compile_definitions(${COMPONENT_LIB} PRIVATE HAVE_CONFIG_H RETRO_GO)
target_compile_options(${COMPONENT_LIB} PRIVATE
    # One section per variable and no separate sections for small ones, see doom_engine.lf
    -std=gnu17 -O2 -w -fno-common -fdata-sections -msmall-data-limit=0
    "SHELL:-include ${CMAKE_CURRENT_LIST_DIR}/port/doom_redirect.h")
