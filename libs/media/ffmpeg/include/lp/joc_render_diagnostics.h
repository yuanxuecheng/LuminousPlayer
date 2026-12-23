#pragma once

#include <mutex>
#include <string>

namespace lp {

// 自研 LP-JOC 渲染诊断（线程安全，供 UI 如实标注与隐藏诊断导出）。
// renderMode: "lpjoc"（逐声道独立渲染）/ "lpjoc-failed"。
struct JocRenderDiagnostics {
  mutable std::mutex m;
  std::string renderer = "LP-JOC (built-in)";
  std::string ffmpegExe;
  std::string renderMode = "lpjoc";
  std::string summary;
  std::string log;
  std::string cachePath;
  bool fromCache = false;
};

}  // namespace lp