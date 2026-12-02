set(BOARD_SRCS
    "src/board.cpp"
    "src/i2c_bus.cpp"
    "src/display_qspi_amoled.cpp"
    "src/imu_qmi8658.cpp"
    "src/input_button.cpp"
)

if(CONFIG_BOARD_WAVESHARE_AMOLED_1_43)
    list(APPEND BOARD_SRCS
        "src/touch_ft3168.cpp"
        "src/power_adc.cpp"
    )
elseif(CONFIG_BOARD_WAVESHARE_AMOLED_1_75)
    list(APPEND BOARD_SRCS
        "src/touch_cst9217_stub.cpp"
        "src/power_axp2101_stub.cpp"
    )
endif()

idf_component_register(
    SRCS ${BOARD_SRCS}
    INCLUDE_DIRS "include"
    REQUIRES
        driver
        esp_driver_gpio
        esp_driver_spi
        esp_driver_i2c
        esp_adc
        esp_lcd
        esp_timer
        freertos
        esp_lcd_sh8601
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
