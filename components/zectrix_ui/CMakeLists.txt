idf_component_register(
    SRCS "zectrix_ui.cc"
    INCLUDE_DIRS "include" "generated"
    REQUIRES zectrix_protocol
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
