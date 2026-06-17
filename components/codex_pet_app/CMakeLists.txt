idf_component_register(
    SRCS "codex_pet_app.cpp" "tesla_can.cpp"
    INCLUDE_DIRS "."
    REQUIRES brookesia_core driver esp_timer
    WHOLE_ARCHIVE
)

target_compile_options(${COMPONENT_LIB} PUBLIC -Wno-missing-field-initializers)
