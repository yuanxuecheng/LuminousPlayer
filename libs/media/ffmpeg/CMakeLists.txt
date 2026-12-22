add_library(lp-media-ffmpeg STATIC
  src/ffmpeg_cli_decoder.cpp
  src/lpjoc_cache_decoder.cpp
  src/openjoc_cli_decoder.cpp
  src/openjoc_stream_decoder.cpp
)
add_library(lp::media-ffmpeg ALIAS lp-media-ffmpeg)
target_include_directories(lp-media-ffmpeg PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(lp-media-ffmpeg PUBLIC lp::core ImmersiveCore::immersive-core lpjoc)
target_compile_features(lp-media-ffmpeg PUBLIC cxx_std_20)
# 开发构建自动发现仓库内 OpenJOC（构建目录可能在仓库外，如 D:/LPBuild）
get_filename_component(_lp_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
target_compile_definitions(lp-media-ffmpeg PRIVATE LP_DEV_REPO_ROOT="${_lp_repo_root}")

# ---- M19：OpenJOC 0.22.x 框架无关 C ABI 流式库（openjoc_capi） ----
# 优先使用 -DLP_OPENJOC_CAPI_ROOT=<发布包根目录>（含 include/openjoc.h 与 lib/）。
# 未指定时在仓库 libs/third_party/_deps/openjoc/bin/*/ 下自动查找。
set(LP_OPENJOC_CAPI_ROOT "" CACHE PATH "OpenJOC release root containing include/openjoc.h and lib/openjoc_capi.*")
if(NOT LP_OPENJOC_CAPI_ROOT)
  file(GLOB _lp_oj_candidates LIST_DIRECTORIES true
    "${_lp_repo_root}/libs/third_party/_deps/openjoc/bin/*")
  list(SORT _lp_oj_candidates)
  list(REVERSE _lp_oj_candidates)
  foreach(_cand IN LISTS _lp_oj_candidates)
    if(EXISTS "${_cand}/include/openjoc.h")
      set(LP_OPENJOC_CAPI_ROOT "${_cand}")
      break()
    endif()
  endforeach()
endif()
if(LP_OPENJOC_CAPI_ROOT AND EXISTS "${LP_OPENJOC_CAPI_ROOT}/include/openjoc.h")
  set(_lp_oj_implib "")
  set(_lp_oj_runtime "")
  if(WIN32)
    foreach(_f openjoc_capi.dll.lib openjoc_capi.lib)
      if(EXISTS "${LP_OPENJOC_CAPI_ROOT}/lib/${_f}")
        set(_lp_oj_implib "${LP_OPENJOC_CAPI_ROOT}/lib/${_f}")
        break()
      endif()
    endforeach()
    if(EXISTS "${LP_OPENJOC_CAPI_ROOT}/lib/openjoc_capi.dll")
      set(_lp_oj_runtime "${LP_OPENJOC_CAPI_ROOT}/lib/openjoc_capi.dll")
    endif()
  elseif(APPLE)
    file(GLOB _libs "${LP_OPENJOC_CAPI_ROOT}/lib/*openjoc_capi*.dylib")
    if(_libs)
      list(GET _libs 0 _lp_oj_implib)
      # Rust 构建的 dylib 默认 LC_ID_DYLIB 是构建机临时绝对路径（/var/folders/...），
      # 直接链接会让所有可执行文件在运行时去不存在的临时路径找库。这里改为 @rpath，
      # 构建期由 CMake 的构建 rpath 找到原目录，打包期由 finalize_bundle.sh 放入 Frameworks。
      get_filename_component(_lp_oj_dylib_name "${_lp_oj_implib}" NAME)
      execute_process(
        COMMAND /usr/bin/install_name_tool -id "@rpath/${_lp_oj_dylib_name}" "${_lp_oj_implib}"
        RESULT_VARIABLE _lp_oj_fix_rc
        ERROR_QUIET)
      if(NOT _lp_oj_fix_rc EQUAL 0)
        message(WARNING "Failed to normalize OpenJOC dylib install name: ${_lp_oj_implib}")
      endif()
      set(_lp_oj_runtime "${_lp_oj_implib}")
    endif()
  else()
    file(GLOB _libs "${LP_OPENJOC_CAPI_ROOT}/lib/*openjoc_capi*.so*")
    if(_libs)
      list(GET _libs 0 _lp_oj_implib)
      set(_lp_oj_runtime "${_lp_oj_implib}")
    endif()
  endif()
  if(_lp_oj_implib)
    add_library(lp-openjoc-capi SHARED IMPORTED)
    if(WIN32)
      set_target_properties(lp-openjoc-capi PROPERTIES
        IMPORTED_IMPLIB "${_lp_oj_implib}"
        IMPORTED_LOCATION "${_lp_oj_runtime}")
    else()
      set_target_properties(lp-openjoc-capi PROPERTIES IMPORTED_LOCATION "${_lp_oj_implib}")
    endif()
    target_include_directories(lp-media-ffmpeg PRIVATE "${LP_OPENJOC_CAPI_ROOT}/include")
    target_compile_definitions(lp-media-ffmpeg PRIVATE LP_HAVE_OPENJOC_CAPI=1)
    target_link_libraries(lp-media-ffmpeg PUBLIC lp-openjoc-capi)
    set(LP_OPENJOC_CAPI_RUNTIME "${_lp_oj_runtime}" CACHE INTERNAL "OpenJOC C ABI runtime library to deploy beside executables")
    if(_lp_oj_runtime)
      get_filename_component(LP_OPENJOC_CAPI_RUNTIME_NAME "${_lp_oj_runtime}" NAME)
      set(LP_OPENJOC_CAPI_RUNTIME_NAME "${LP_OPENJOC_CAPI_RUNTIME_NAME}" CACHE INTERNAL "")
    endif()
    message(STATUS "OpenJOC C ABI streaming library: ${LP_OPENJOC_CAPI_ROOT} (runtime: ${_lp_oj_runtime})")
  else()
    message(WARNING "OpenJOC C ABI headers found at ${LP_OPENJOC_CAPI_ROOT} but no openjoc_capi import/runtime library in lib/; realtime JOC disabled")
  endif()
else()
  message(STATUS "OpenJOC C ABI streaming library not found (JOC realtime decode disabled; FFmpeg bed fallback will be used)")
endif()

if(MSVC)
  target_compile_options(lp-media-ffmpeg PRIVATE /utf-8 /W4)
  target_compile_definitions(lp-media-ffmpeg PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()