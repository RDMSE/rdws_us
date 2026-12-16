add_executable(farm_service AppFarmService.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/repository/FarmRepository.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/repository/outline_sql.cpp
    ${CMAKE_SOURCE_DIR}/src/shared/service/FarmService.cpp
)

target_link_libraries(farm_service PRIVATE
    rdws_broker_client
    rdws_shared_config
    rdws_shared_database
    rdws_shared_geo
)

target_include_directories(farm_service PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/service_broker
    ${CMAKE_SOURCE_DIR}/src/shared
)

set_target_properties(farm_service PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
)
