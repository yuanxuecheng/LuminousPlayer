add_library(lp-core STATIC
  src/json.cpp
  src/log.cpp
  src/project_file.cpp
  src/wav_writer.cpp
)
add_library(lp::core ALIAS lp-core)
target_include_directories(lp-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(lp-core PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(lp-core PRIVATE /utf-8 /W4)
  target_compile_definitions(lp-core PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()