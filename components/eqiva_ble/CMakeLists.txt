idf_component_register(SRCS "src/runner.cpp"
                    INCLUDE_DIRS "include"
                    REQUIRES eqiva bt
                    PRIV_REQUIRES esp_wifi esp_timer log panic_box)

# The base builds with CONFIG_LOG_DEFAULT_LEVEL_WARN, which compiles ESP_LOGI
# out of this component; the one-line-per-session timing record is the primary
# bench artefact, so the local level is raised here as main/ does.
target_compile_definitions(${COMPONENT_LIB} PRIVATE "-DLOG_LOCAL_LEVEL=ESP_LOG_DEBUG")
