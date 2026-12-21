if(NOT TARGET gtest_main)
    message(FATAL_ERROR "GoogleTest target not found. Check FetchContent/find_package setup.")
endif()

include(GoogleTest)

# --- ServiceGateway metrics / health endpoint tests ---
add_executable(service_gateway_metrics_test
        test_gateway_metrics.cpp
)
target_link_libraries(service_gateway_metrics_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_metrics_test)

# --- ServiceGateway integration tests (gateway + ServiceClient full cycle) ---
add_executable(service_gateway_integration_test
        test_gateway_integration.cpp
)
target_link_libraries(service_gateway_integration_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_integration_test
    PROPERTIES TIMEOUT 30  # each test has network I/O — allow 30s
)

# --- ServiceRegistry unit tests ---
add_executable(service_gateway_registry_test
        test_service_registry.cpp
)
target_link_libraries(service_gateway_registry_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_registry_test
    PROPERTIES TIMEOUT 30  # a deadlock fails in 2 s; this only bounds a run gone wrong
)

# --- EventRouter unit tests ---
add_executable(service_gateway_router_test
        test_event_router.cpp
)
target_link_libraries(service_gateway_router_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_router_test)


# --- EventBus unit tests ---
add_executable(service_gateway_bus_test
        test_event_bus.cpp
)
target_link_libraries(service_gateway_bus_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_bus_test)

# --- AuthMiddleware unit tests ---
add_executable(service_gateway_auth_test
        test_auth_middleware.cpp
)
target_link_libraries(service_gateway_auth_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_auth_test)

# --- GatewayConfig unit tests ---
add_executable(service_gateway_config_test
        test_gateway_config.cpp
)
target_link_libraries(service_gateway_config_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_config_test)

# --- HTTP end-to-end tests (real HTTP client + gateway + mock service) ---
add_executable(service_gateway_http_e2e_test
        test_http_e2e.cpp
        ../HttpGateway.cpp
)
target_link_libraries(service_gateway_http_e2e_test PRIVATE
    service_gateway_core
    rdws_shared_types
    rdws_shared_logger
    httplib_wrapper
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_http_e2e_test
    PROPERTIES TIMEOUT 60
)

# --- Request schemas: accepted and refused bodies ---
add_executable(service_gateway_capability_schemas_test
        test_capability_schemas.cpp
)
target_link_libraries(service_gateway_capability_schemas_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_capability_schemas_test)

# --- schemas/*.json are up to date with the schemas in the code ---
add_executable(service_gateway_schema_export_test
        test_schema_export.cpp
)
target_compile_definitions(service_gateway_schema_export_test PRIVATE
    RDWS_SCHEMAS_DIR="${CMAKE_SOURCE_DIR}/schemas"
)
target_link_libraries(service_gateway_schema_export_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_schema_export_test)

# --- every route of routes.json has an access class (docs/Plano_Acesso_Fazendas.md) ---
add_executable(service_gateway_route_access_test
        test_route_access.cpp
)
target_compile_definitions(service_gateway_route_access_test PRIVATE
    RDWS_ROUTES_FILE="${CMAKE_SOURCE_DIR}/routes.json"
)
target_link_libraries(service_gateway_route_access_test PRIVATE
    service_gateway_core
    gtest_main
    gtest
)
gtest_discover_tests(service_gateway_route_access_test)
