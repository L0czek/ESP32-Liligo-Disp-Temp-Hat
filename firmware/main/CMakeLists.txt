idf_component_register(SRCS "main.cpp" "state.cpp" "power_task.cpp" "measure_task.cpp"
                            "ui_task.cpp" "console.cpp" "web.cpp" "settings_access.cpp"
                       INCLUDE_DIRS "."
                       EMBED_TXTFILES "web/index.html"
                       EMBED_FILES "web/font.woff2"
                       REQUIRES board core drivers gfx console nvs_flash esp_timer
                                esp_driver_gpio esp_wifi esp_netif esp_event esp_http_server esp_timer mdns)
# Display lines are 21 characters: truncating snprintf is intended.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
