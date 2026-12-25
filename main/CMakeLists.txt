idf_component_register(
    SRCS "app_main.c" "board.c" "health.c" "recovery.c" "remote.c" "thread_net.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        app_update esp_app_format esp_driver_gpio esp_event esp_netif esp_system esp_timer
        nvs_flash openthread vfs console espcoredump
)

if(REPEATER_RELEASE)
    # Public build: ignore thread_dataset.h even if it exists, so no credentials are compiled in.
    target_compile_definitions(${COMPONENT_LIB} PRIVATE REPEATER_NO_EMBEDDED_DATASET=1)
elseif(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/thread_dataset.h")
    message(WARNING "main/thread_dataset.h not found: the firmware will wait for credentials over the CLI. "
                    "Copy main/thread_dataset.h.example to main/thread_dataset.h to bake them in.")
endif()
