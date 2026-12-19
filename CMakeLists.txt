cmake_minimum_required(VERSION 3.22)

project(Room99 VERSION 0.1.0 LANGUAGES C CXX)

# Static MSVC runtime, as Tracktion's own examples do.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# JUCE looks for the WebView2 SDK here instead of the global NuGet folder on C:.
set(JUCE_WEBVIEW2_PACKAGE_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/third_party" CACHE PATH "Folder holding Microsoft.Web.WebView2.*")

add_subdirectory(third_party/tracktion_engine/modules/juce juce)
add_subdirectory(third_party/tracktion_engine/modules tracktion)

juce_add_gui_app(Room99
    PRODUCT_NAME "Room 99"
    COMPANY_NAME "Room 99"
    BUNDLE_ID "com.room99.app"
    VERSION 0.1.0
    NEEDS_WEBVIEW2 TRUE
    NEEDS_CURL FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/resources/icono-256.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/resources/icono-16.png")

target_compile_features(Room99 PRIVATE cxx_std_20)

# Paths baked in for development: the UI is served straight from ui/ so it can be
# edited without recompiling, and sessions live in sesiones/ on this drive.
configure_file(source/BuildPaths.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/BuildPaths.h" @ONLY)
target_include_directories(Room99 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

file(GLOB ROOM99_SOURCES CONFIGURE_DEPENDS source/*.cpp source/*.h source/assistant/*.cpp source/assistant/*.h source/master/*.cpp source/master/*.h source/voice/*.cpp source/voice/*.h source/drums/*.cpp source/drums/*.h
     source/tuner/*.cpp source/tuner/*.h source/keydetect/*.cpp source/keydetect/*.h)
target_sources(Room99 PRIVATE ${ROOM99_SOURCES})

target_compile_definitions(Room99 PRIVATE
    JUCE_WEB_BROWSER=1
    JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1
    JUCE_USE_CURL=0
    JUCE_PLUGINHOST_VST3=1
    TRACKTION_ENABLE_TIMESTRETCH_SIGNALSMITH=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_STRICT_REFCOUNTEDPOINTER=1
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:Room99,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:Room99,JUCE_VERSION>")

target_link_libraries(Room99
    PRIVATE
        tracktion::tracktion_core
        tracktion::tracktion_engine
        tracktion::tracktion_graph
        juce::juce_audio_devices
        juce::juce_audio_processors
        juce::juce_audio_utils
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

if (MSVC)
    target_compile_options(Room99 PRIVATE /bigobj /utf-8)
endif()
