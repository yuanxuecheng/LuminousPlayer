add_library(lp-media-ffmpeg STATIC
  src/ffmpeg_cli_decoder.cpp
  src/lpjoc_cache_decoder.cpp
)
add_library(lp::media-ffmpeg ALIAS lp-media-ffmpeg)
target_include_directories(lp-media-ffmpeg PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(lp-media-ffmpeg PUBLIC lp::core ImmersiveCore::immersive-core lpjoc)
target_compile_features(lp-media-ffmpeg PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(lp-media-ffmpeg PRIVATE /utf-8 /W4)
  target_compile_definitions(lp-media-ffmpeg PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()