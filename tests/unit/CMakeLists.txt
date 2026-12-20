add_executable(lp_unit_tests
  main.cpp
  test_core_probe.cpp
  test_eac3_bitstream.cpp
  test_m2.cpp
  test_m5_viz.cpp
  test_m6_video.cpp
  test_m8_accessibility.cpp
  test_m9_project.cpp
  test_m15_volume.cpp
  test_m16_calibration.cpp
  test_m19_realtime.cpp
  test_m21_viz.cpp
)
target_include_directories(lp_unit_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/immersive-core/tests
  ${CMAKE_CURRENT_SOURCE_DIR}/../../apps/LuminousPlayer/Source
  ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/luminous-viz/core/include
  ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/luminous-viz/render/src
)
target_link_libraries(lp_unit_tests PRIVATE
  lp::media-probe
  lp::media-ffmpeg
  lp::platform-mock
  lp::core
  ImmersiveCore::immersive-core
)
target_compile_features(lp_unit_tests PRIVATE cxx_std_20)
get_filename_component(_lp_test_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
target_compile_definitions(lp_unit_tests PRIVATE LP_TEST_REPO_ROOT="${_lp_test_repo_root}")
if(MSVC)
  target_compile_options(lp_unit_tests PRIVATE /utf-8 /W4 /wd4100)
endif()
add_test(NAME lp_unit_tests COMMAND lp_unit_tests)
lp_deploy_openjoc_runtime(lp_unit_tests)