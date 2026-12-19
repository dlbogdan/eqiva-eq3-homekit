idf_component_register(SRCS "src/PanicBox.c"
                    INCLUDE_DIRS "include"
                    PRIV_REQUIRES esp_system heap freertos)

# The box captures at esp_system_abort - the single exit IDF's weak
# vApplicationStackOverflowHook (port.c), its own __assert_func
# (newlib/src/assert.c) and __stack_chk_fail (stack_check.c) all funnel into.
# --wrap redirects every reference to it at link time whatever the archive
# order does, so the wrapper in main/PanicBoxHooks.cpp is always linked and
# always runs. INTERFACE so the flag reaches the final executable link - and
# verify it does: the first panic-box build (124b638) lost its capture hooks to
# plain-archive laziness (see PanicBoxHooks.cpp's header comment).
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_system_abort")
