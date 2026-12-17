cmake_minimum_required(VERSION 3.28)
project(sj-audio-router VERSION 1.0.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(SDK "${CMAKE_CURRENT_SOURCE_DIR}/../../../OBS-Plugin Up/sdk" CACHE PATH "SJ SDK")
set(OBS "${SDK}/obs33-final/obs-studio-33.0.0")
file(STRINGS "${OBS}/libobs/obs-config.h" OBS33_HEADER REGEX "^#define LIBOBS_API_MAJOR_VER +33$")
if(NOT OBS33_HEADER OR NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "SJ-Audio Router requires OBS Studio 33 SDK and Windows x64")
endif()
list(PREPEND CMAKE_PREFIX_PATH "${SDK}/qt6")
find_package(Qt6 6.11 REQUIRED COMPONENTS Widgets Network)
set(OBS_RELEASE_CANDIDATE 0)
set(OBS_BETA 0)
configure_file("${OBS}/libobs/obsconfig.h.in" generated/obsconfig.h)
add_compile_options(/utf-8 /W4 /EHsc)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN SJ_VERSION="${PROJECT_VERSION}")
add_library(router-sdk INTERFACE)
target_include_directories(router-sdk SYSTEM INTERFACE "${OBS}/libobs" "${OBS}/frontend/api" "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(router-sdk INTERFACE Qt6::Widgets Qt6::Network ole32 uuid "${SDK}/lib33-final/obs.lib" "${SDK}/lib33-final/obs-frontend-api.lib")
add_library(sj-audio-router MODULE router.cpp)
target_link_libraries(sj-audio-router PRIVATE router-sdk)
enable_testing()
add_executable(signal-test test.cpp)
add_test(NAME signal COMMAND signal-test)

add_executable(obs-smoke smoke.cpp)
target_link_libraries(obs-smoke PRIVATE router-sdk)
add_test(NAME matrix COMMAND obs-smoke)
set(RUNTIME "${SDK}/../runtime-masks33/bin/64bit" CACHE PATH "Isolated OBS 33")
set_tests_properties(matrix PROPERTIES TIMEOUT 20 ENVIRONMENT "QT_QPA_PLATFORM=minimal;QT_QPA_PLATFORM_PLUGIN_PATH=${RUNTIME}/platforms" ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${RUNTIME}")
add_dependencies(obs-smoke sj-audio-router)

# OBS 33 package layout used by the SJ suite
configure_file(manifest.json.in generated/manifest.json @ONLY)
install(TARGETS sj-audio-router LIBRARY DESTINATION plugins/sj-audio-router)
install(FILES "${CMAKE_BINARY_DIR}/generated/manifest.json" DESTINATION plugins/sj-audio-router/data)
install(FILES README.md INSTALL.md DESTINATION .)





