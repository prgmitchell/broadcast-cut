cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)
project(${_name} VERSION ${_version})

include(compilerconfig)
include(defaults)
include(helpers)

find_package(libobs REQUIRED)
find_package(obs-frontend-api REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets)
find_package(CURL REQUIRED)
find_package(nlohmann_json REQUIRED)

add_library(${CMAKE_PROJECT_NAME} MODULE)
target_compile_definitions(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    QT_NO_KEYWORDS
    $<$<CONFIG:Debug>:BROADCAST_CUT_ALLOW_LOCAL_CONFIG>
    PLUGIN_NAME="${_name}"
    PLUGIN_TITLE="${PLUGIN_DISPLAY_NAME}"
    PLUGIN_AUTHOR_NAME="${PLUGIN_AUTHOR}"
)
target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.c
    src/broadcast-panel.cpp
    src/broadcast-session.cpp
    src/protected-feed.cpp
    src/cover-audio.cpp
    src/cable-monitor.cpp
    src/enhanced-broadcast.cpp
)
target_link_libraries(
  ${CMAKE_PROJECT_NAME}
  PRIVATE OBS::libobs OBS::obs-frontend-api Qt6::Widgets CURL::libcurl nlohmann_json::nlohmann_json
)
if(WIN32)
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/golive/system-info-windows.cpp)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE dxgi advapi32)
elseif(APPLE)
  enable_language(OBJCXX)
  set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/golive/system-info-macos.mm)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE "-framework Foundation")
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(PCI REQUIRED IMPORTED_TARGET libpci)
  target_sources(${CMAKE_PROJECT_NAME} PRIVATE src/golive/system-info-posix.cpp)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE PkgConfig::PCI)
endif()
set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
