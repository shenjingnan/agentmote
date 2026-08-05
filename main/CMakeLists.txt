if(CONFIG_AGENTMOTE_BOARD_M5STACK_STICKS3)
    set(AGENTMOTE_BOARD_DIR "boards/m5stack_sticks3")
else()
    # Kconfig is not resolved during ESP-IDF's first component-discovery pass.
    # Match the Kconfig default until the selected board is available.
    set(AGENTMOTE_BOARD_DIR "boards/breadboard")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/${AGENTMOTE_BOARD_DIR}/board.cmake")

# Board selection is a project Kconfig choice and is resolved after ESP-IDF's
# first component-discovery pass. Keep board-only dependencies visible here so
# minimal builds can discover their Kconfig symbols before selecting sources.
idf_component_register(
    SRCS ${AGENTMOTE_BOARD_SOURCES}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "${AGENTMOTE_BOARD_DIR}"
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
