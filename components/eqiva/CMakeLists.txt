idf_component_register(SRCS "src/types.cpp"
                    "src/crypto.cpp"
                    "src/framing.cpp"
                    "src/message.cpp"
                    "src/key_card.cpp"
                    "src/session.cpp"
                    INCLUDE_DIRS "include"
                    PRIV_REQUIRES mbedtls esp_hw_support)
