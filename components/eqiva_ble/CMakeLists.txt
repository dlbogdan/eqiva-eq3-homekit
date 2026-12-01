idf_component_register(SRCS "src/runner.cpp"
                    INCLUDE_DIRS "include"
                    REQUIRES eqiva bt
                    PRIV_REQUIRES esp_wifi esp_timer log)
