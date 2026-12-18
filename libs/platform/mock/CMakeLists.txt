add_library(lp-platform-mock STATIC
  src/mock_audio_output.cpp
  src/mock_signal_decoder.cpp
)
add_library(lp::platform-mock ALIAS lp-platform-mock)
target_include_directories(lp-platform-mock PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(lp-platform-mock PUBLIC lp::core ImmersiveCore::immersive-core)
target_compile_features(lp-platform-mock PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(lp-platform-mock PRIVATE /utf-8 /W4)
endif()