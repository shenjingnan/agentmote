if(CONFIG_AGENTMOTE_BOARD_M5STACK_STICKS3)
    set(AGENTMOTE_SOURCES
        "stick_s3_main.cpp"
        "stick_s3_board.cpp"
        "stick_s3_audio.cpp"
        "stick_s3_ui.cpp"
    )
else()
    set(AGENTMOTE_SOURCES
        "agentmote_main.c"
        "microphone_input.c"
        "button_input.c"
    )
endif()

# Board selection is a project Kconfig choice and is resolved after ESP-IDF's
# first component-discovery pass. Keep board-only dependencies visible here so
# minimal builds can discover their Kconfig symbols before selecting sources.
idf_component_register(
    SRCS ${AGENTMOTE_SOURCES}
    INCLUDE_DIRS "."
    REQUIRES
        codex_control
        codex_transport_ble_espidf
        two_button_input
        esp_driver_gpio
        esp_driver_i2s
        esp_driver_i2c
        esp_driver_spi
        esp_timer
        esp_psram
        esp_lcd
        esp_codec_dev
        m5pm1
        usb_device_uac
        nvs_flash
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
