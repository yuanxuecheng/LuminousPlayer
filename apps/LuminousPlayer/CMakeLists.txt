cmake_minimum_required(VERSION 3.22)
project(LuminousPlayerApp VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../libs/third_party/JUCE
                 ${CMAKE_CURRENT_BINARY_DIR}/JUCE EXCLUDE_FROM_ALL)

juce_add_gui_app(LuminousPlayer
  PRODUCT_NAME "Luminous Player"
  COMPANY_NAME "Luminous"
  VERSION 0.1.0
  BUNDLE_ID "com.luminous.player"
)

target_sources(LuminousPlayer PRIVATE
  Source/Main.cpp
  Source/MainComponent.cpp
  Source/MainComponent.h
  Source/Theme.h
)

target_include_directories(LuminousPlayer PRIVATE Source)
target_link_libraries(LuminousPlayer PRIVATE
  juce::juce_gui_basics
  juce::juce_gui_extra
  lp::core
  ImmersiveCore::immersive-core
)

target_compile_definitions(LuminousPlayer PRIVATE
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_STANDALONE_APPLICATION=1
  JUCE_DISPLAY_SPLASH_SCREEN=0
  JUCE_APPLICATION_NAME_STRING="Luminous Player"
  JUCE_APPLICATION_VERSION_STRING="0.1.0"
)

if(MSVC)
  target_compile_options(LuminousPlayer PRIVATE /utf-8)
endif()