idf_component_register(SRCS "io10_power_test.c"
                    INCLUDE_DIRS ".")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    OUTPUT_GPIO=${OUTPUT_GPIO}
    INPUT_GPIO=${INPUT_GPIO}
    INPUT_PULL_MODE=${INPUT_PULL_MODE}
    INPUT_SAMPLE_MS=${INPUT_SAMPLE_MS})
