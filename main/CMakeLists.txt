idf_component_register(
    SRCS
        "agentmote_main.c"
        "microphone_input.c"
        "button_input.c"
        "codex_micro.c"
        "codex_protocol.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_driver_gpio
        esp_driver_i2s
        esp_hid
        usb_device_uac
        json
        nvs_flash
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
