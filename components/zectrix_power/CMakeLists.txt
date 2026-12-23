idf_component_register(
    SRCS
        "i2c_bus_lock.cc"
        "i2c_device.cc"
        "rtc_pcf8563.cc"
        "zectrix_power.cc"
    INCLUDE_DIRS "include"
    REQUIRES driver esp_adc esp_timer
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
