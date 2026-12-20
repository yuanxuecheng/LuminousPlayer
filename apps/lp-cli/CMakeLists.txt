add_executable(lp-cli src/main.cpp)
target_link_libraries(lp-cli PRIVATE
  lp::media-probe
  lp::media-ffmpeg
  lp::platform-mock
  lp::core
  ImmersiveCore::immersive-core
)
target_compile_features(lp-cli PRIVATE cxx_std_20)
if(MSVC)
  target_compile_options(lp-cli PRIVATE /utf-8 /W4)
endif()
lp_deploy_openjoc_runtime(lp-cli)