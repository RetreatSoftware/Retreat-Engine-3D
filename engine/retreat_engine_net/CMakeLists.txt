# The network transport: interfaces, the wire format, the in-process loopback over simulated links, and WebRTC data
# channels (task N1; CLAUDE.md "C++ network transport"). Natively libdatachannel with a plain HTTP signaling
# endpoint, on the web the browser's own RTCPeerConnection (src/web_client.cpp, the only Emscripten file).
retreat_add_library(retreat_engine_net src/transport.cpp src/wire.cpp src/loopback.cpp)
target_link_libraries(retreat_engine_net PUBLIC retreat_coresdk_rng retreat_engine_api)
if(EMSCRIPTEN)
    target_sources(retreat_engine_net PRIVATE src/web_client.cpp)
else()
    find_package(LibDataChannel CONFIG REQUIRED)
    find_package(httplib CONFIG REQUIRED)
    target_sources(retreat_engine_net PRIVATE
        src/peer.cpp src/webrtc_server.cpp src/webrtc_client.cpp src/signaling_http.cpp
        src/web_files.cpp)
    target_link_libraries(retreat_engine_net PRIVATE LibDataChannel::LibDataChannel httplib::httplib ws2_32)
endif()

# The transport's measuring tool, driven by scripts/verify/cpp_net.mjs: an echo server and a load client natively,
# the same load client as a web page.
if(EMSCRIPTEN)
    add_executable(retreat_engine_net_probe probe/load.cpp probe/web_main.cpp)
    target_link_options(retreat_engine_net_probe PRIVATE -sENVIRONMENT=web)
else()
    add_executable(retreat_engine_net_probe probe/load.cpp probe/native_main.cpp)
    target_link_libraries(retreat_engine_net_probe PRIVATE winmm)
endif()
target_link_libraries(retreat_engine_net_probe PRIVATE retreat_engine_net)
retreat_apply_options(retreat_engine_net_probe)

if(RETREAT_ENGINE_BUILD_TESTS)
    retreat_add_test(retreat_engine_net tests/wire_test.cpp tests/loopback_test.cpp tests/liveness_test.cpp)
    if(NOT EMSCRIPTEN)
        target_sources(retreat_engine_net_test PRIVATE tests/webrtc_test.cpp tests/web_files_test.cpp)
        target_link_libraries(retreat_engine_net_test PRIVATE httplib::httplib LibDataChannel::LibDataChannel)
        # The receive queue's limits are tested directly.
        target_include_directories(retreat_engine_net_test PRIVATE src)
    endif()
endif()
