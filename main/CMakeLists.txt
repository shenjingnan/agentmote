idf_component_register(
    SRCS
        "agentmote_main.c"
        "microphone_input.c"
        "button_input.c"
    INCLUDE_DIRS "."
    REQUIRES
        codex_control
        codex_transport_ble_espidf
        esp_driver_gpio
        esp_driver_i2s
        esp_timer
        usb_device_uac
        nvs_flash
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
