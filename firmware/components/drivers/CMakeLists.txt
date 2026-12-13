idf_component_register(SRCS "src/i2c_bus.cpp" "src/relays.cpp" "src/pcf8574.cpp"
                            "src/max31856.cpp" "src/ina226.cpp" "src/sh1106.cpp"
                            "src/encoder.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES board core esp_driver_i2c esp_driver_spi esp_driver_pcnt
                                esp_driver_gpio freertos log)
