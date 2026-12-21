add_executable(device_service AppDeviceService.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/service/client/FarmServiceClient.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/service/client/FieldServiceClient.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/repository/DeviceRepository.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/repository/DeviceTelemetryRepository.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/repository/DeviceCredentialRepository.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/service/DeviceService.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/service/DeviceCredentialService.cpp
)

target_link_libraries(device_service PRIVATE
    rdws_broker_client
    rdws_shared_database
    rdws_shared_config
    rdws_shared_crypto
    rdws_shared_geo
    rdws_shared_utils
)

target_include_directories(device_service PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/service_broker
    ${CMAKE_SOURCE_DIR}/src/shared
)

set_target_properties(device_service PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
)
