idf_component_register(
    SRCS
        "app_main.c"
        "hub_core.c"
        "hub_ui.c"
        "zh_font.c"
        "kw_kaishiyaohao.c"
        "applets/monopoly_core.c"
        "applets/monopoly_app.c"
        "applets/order_app.c"
        "applets/board_diag_app.c"
        "hw_display.c"
        "hw_i2c_batt.c"
        "hw_audio.c"
        "hw_button.c"
    INCLUDE_DIRS "." "applets"
    REQUIRES
        fixed_synth
        acoustic_trigger
        wake_word
        retro_ui
        phys_core
        esp_lcd
        esp_driver_spi
        esp_driver_gpio
        esp_driver_ledc
        esp_driver_i2c
        esp_driver_i2s
        esp_adc
        esp_timer
        nvs_flash
        bootloader_support
        freertos
        log
)

if(DEFINED PHYSLAB_PCM_DUMP AND PHYSLAB_PCM_DUMP)
    message(WARNING "PHYSLAB_PCM_DUMP=1 enabled: serial PCM dump build (NOT for production)")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE PHYSLAB_PCM_DUMP=1)
endif()
