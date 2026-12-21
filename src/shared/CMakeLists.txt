cmake_minimum_required(VERSION 3.16)

# --- Shared Validation Library ---
add_library(rdws_shared_validation
    validator/schema_validator.cpp
    validator/schema_validator.h
)

target_include_directories(rdws_shared_validation PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/validator
)

target_link_libraries(rdws_shared_validation PUBLIC
    valijson_wrapper
    rapidjson_wrapper
    rdws_shared_json_utils
)

# jsoncpp is provided via valijson_wrapper (bundled)


add_library(rdws_shared_config
    config/config.cpp
    config/config.h
)

target_include_directories(rdws_shared_config PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(rdws_shared_config PUBLIC
    dotenv_wrapper
)

add_library(rdws_shared_types
    types/lambda_event.cpp
    types/lambda_event.h
    types/lambda_context.cpp
    types/lambda_context.h
    types/service_result.h
)

target_include_directories(rdws_shared_types PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/types
)

target_link_libraries(rdws_shared_types PUBLIC
    rapidjson_wrapper
)

add_library(rdws_shared_json_utils
    utils/json_helper.cpp
    utils/json_helper.h
    utils/json_merge.cpp
    utils/json_merge.h
)

target_include_directories(rdws_shared_json_utils PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/utils
)

target_link_libraries(rdws_shared_json_utils PUBLIC
    rapidjson_wrapper
)

add_library(rdws_shared_utils
    utils/authorization.cpp
    utils/authorization.h
    utils/farm_access.cpp
    utils/farm_access.h
    utils/lambda_params_helper.cpp
    utils/lambda_params_helper.h
    utils/metrics.cpp
    utils/metrics.h
    utils/response_helper.cpp
    utils/response_helper.h
)

target_include_directories(rdws_shared_utils PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/utils
)

target_link_libraries(rdws_shared_utils PUBLIC
    rdws_version
    expected_wrapper
    rapidjson_wrapper
    rdws_shared_json_utils
)

add_library(rdws_shared_logger
    utils/logger.cpp
    utils/logger.h
)

target_include_directories(rdws_shared_logger PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/utils
)

target_link_libraries(rdws_shared_logger PUBLIC
    spdlog_wrapper
)

add_library(rdws_shared_crypto
    crypto/credential_cipher.cpp
    crypto/credential_cipher.h
    crypto/credential_rekey.cpp
    crypto/credential_rekey.h
)

target_include_directories(rdws_shared_crypto PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/crypto
)

target_link_libraries(rdws_shared_crypto PUBLIC
    OpenSSL::Crypto
)

# --- Signed firmware images (OTA registry) ---
add_library(rdws_shared_firmware
    firmware/file_image_store.cpp
    firmware/file_image_store.h
    firmware/image_delivery.cpp
    firmware/image_delivery.h
    firmware/mcuboot_image.cpp
    firmware/mcuboot_image.h
)

target_include_directories(rdws_shared_firmware PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(rdws_shared_firmware PUBLIC
    OpenSSL::Crypto
)

add_library(rdws_shared_coap
    coap/coap_dtls_client.cpp
    coap/coap_dtls_client.h
    coap/psk_cache.cpp
    coap/psk_cache.h
)

target_include_directories(rdws_shared_coap PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/coap
)

target_link_libraries(rdws_shared_coap PUBLIC
    coap-3
)
target_link_libraries(rdws_shared_coap PRIVATE
    rapidjson_wrapper
    rdws_shared_crypto
    rdws_shared_utils
)

add_library(rdws_shared_senml
    senml/conversion.cpp
    senml/conversion.h
    senml/trigger_config.cpp
    senml/trigger_config.h
    senml/sensor_limits.h
    senml/senml.cpp
    senml/senml.h
)

target_include_directories(rdws_shared_senml PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/senml
)

target_link_libraries(rdws_shared_senml PUBLIC
    rapidjson_wrapper
    expected_wrapper
    rdws_shared_json_utils
)

add_library(rdws_shared_geo
    geo/area.cpp
    geo/area.h
    geo/outline.cpp
    geo/outline.h
)

target_include_directories(rdws_shared_geo PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(rdws_shared_geo PUBLIC
    rapidjson_wrapper
)

add_library(rdws_shared_amqp
    amqp/amqp_client.cpp
    amqp/amqp_client.h
)

target_include_directories(rdws_shared_amqp PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/amqp
)

target_link_libraries(rdws_shared_amqp PUBLIC
    rabbitmq::rabbitmq-static
)

add_library(rdws_shared_database
    database/postgresql_database.cpp
    database/postgresql_database.h
    database/idatabase.h
    database/deletion.cpp
    database/deletion.h
)

target_include_directories(rdws_shared_database PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/database
    ${PQXX_INCLUDE_DIRS}
)

target_link_libraries(rdws_shared_database
    PRIVATE
    PQXX_DEP
    pq
    rdws_shared_config # connection string (PostgreSQLDatabase reads rdws::Config)
)

# Falhar cedo se usarmos API deprecated do libpqxx (ex.: exec_prepared em favor de
# exec(prepped, params) em versões mais novas) — evita divergência silenciosa entre
# a versão do libpqxx local e a do container CI/CD.
target_compile_options(rdws_shared_database PRIVATE -Werror=deprecated-declarations)

# Linux Mint Debian Edition
# target_link_libraries(rdws_shared_database PUBLIC
#     rdws_shared_config
#     libpqxx::pqxx
# )

# Linux Mint
# target_link_libraries(rdws_shared_database PUBLIC
#     rdws_shared_config
#     ${PQXX_LIBRARIES}
# )

# Client of the service broker (Apache-2.0, like the rest of src/shared): what a service needs to
# register its capabilities and invoke others through the gateway, without the gateway itself
# (AGPL, src/service_broker). A service outside this repository links only this and rdws_shared_*.
add_library(rdws_broker_client
    broker/ServiceClient.cpp
    broker/ServiceClient.h
    broker/ServiceIdentity.cpp
    broker/ServiceIdentity.h
    broker/send_all.h
)

target_include_directories(rdws_broker_client PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/broker
)

target_link_libraries(rdws_broker_client PUBLIC
    rdws_shared_json_utils
    rdws_shared_logger
    rdws_shared_utils
    rapidjson_wrapper
)

# --- Testes para shared components ---
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
