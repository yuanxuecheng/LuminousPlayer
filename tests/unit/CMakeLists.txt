add_executable(lp_unit_tests
  main.cpp
  test_core_probe.cpp
  test_eac3_bitstream.cpp
  test_m2.cpp
)
target_include_directories(lp_unit_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/immersive-core/tests
)
target_link_libraries(lp_unit_tests PRIVATE
  lp::media-probe
  lp::media-ffmpeg
  lp::platform-mock
  lp::core
  ImmersiveCore::immersive-core
)
target_compile_features(lp_unit_tests PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(lp_unit_tests PRIVATE /utf-8 /W4 /wd4100)
endif()
add_test(NAME lp_unit_tests COMMAND lp_unit_tests)