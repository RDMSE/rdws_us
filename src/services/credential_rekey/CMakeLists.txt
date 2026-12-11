# One-off tool, not a service: re-encrypts device PSKs for a CREDENTIAL_ENCRYPTION_KEY rotation
add_executable(credential_rekey credential_rekey.cpp)

target_link_libraries(credential_rekey PRIVATE
    rdws_shared_database
    rdws_shared_config
    rdws_shared_crypto
)

target_include_directories(credential_rekey PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/shared
)

set_target_properties(credential_rekey PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
)
