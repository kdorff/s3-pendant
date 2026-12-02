idf_component_register(
    SRCS
        "main.cpp"
        "core/effect_manager.cpp"
        "effects/fluid_effect.cpp"
        "effects/eye_effect.cpp"
        "effects/fire_effect.cpp"
        "effects/shader_flame_effect.cpp"
        "effects/stats_effect.cpp"
    INCLUDE_DIRS
        "."
    REQUIRES
        board
        esp_timer
        freertos
)

target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wall
    -Wextra
    -Wno-missing-field-initializers
)
