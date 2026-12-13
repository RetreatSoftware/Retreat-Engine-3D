# The game server's link to the website (task N6; CLAUDE.md "C++ website link"): the platform adapter (libcurl), the
# identity check against it and the WebRTC setup relay (one outbound WebSocket). Native only: a browser is never
# linked (the contract's NoPlatform stays).
if(EMSCRIPTEN)
    return()
endif()
find_package(CURL CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
retreat_add_library(retreat_engine_site
    src/platform_api.cpp src/http.cpp src/http_platform.cpp src/identity.cpp src/relay_messages.cpp src/relay.cpp)
target_link_libraries(retreat_engine_site
    PUBLIC retreat_engine_api PRIVATE CURL::libcurl nlohmann_json::nlohmann_json ws2_32)
if(RETREAT_ENGINE_BUILD_TESTS)
    find_package(httplib CONFIG REQUIRED)
    find_package(LibDataChannel CONFIG REQUIRED)
    retreat_add_test(retreat_engine_site
        tests/platform_api_test.cpp tests/identity_test.cpp tests/http_platform_test.cpp tests/relay_test.cpp)
    target_link_libraries(retreat_engine_site_test
        PRIVATE httplib::httplib LibDataChannel::LibDataChannel nlohmann_json::nlohmann_json)
endif()
