#include "MainComponent.h"
#include "LuminousVizView.h"
#include "SpatialSummary.h"
#include "Theme.h"
#include "VideoPreview.h"
#include "VizStyleModel.h"
#include "VolumeModel.h"

#include "ic/layout.h"

#include <algorithm>
#include <cmath>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace lp::theme;

namespace {

constexpr float kPi = 3.14159265358979f;

// A05 布局预设与卡片文案（PRD 画板 A05）
constexpr int kRoomPresetCount = 5;
const char* kRoomPresets[kRoomPresetCount] = {"2.0", "5.1", "7.1", "5.1.4", "7.1.4"};
struct RoomCardInfo { const char* title; const char* sub; };
const RoomCardInfo kRoomCards[6] = {
    {"立体声", "2.0 · 2 只"},
    {"环绕", "5.1 · 6 只"},
    {"环绕", "7.1 · 8 只"},
    {"全景声", "5.1.4 · 10 只"},
    {"全景声", "7.1.4 · 12 只"},
    {"自定义", "按你的摆位"},
};
// M8 首次引导的三个「从哪出声音」场景 → 对应目标布局预设
constexpr int kOnboardCount = 3;
const char* kOnboardPresets[kOnboardCount] = {"2.0", "5.1", "7.1.4"};
const RoomCardInfo kOnboardCards[kOnboardCount] = {
    {"耳机 / 桌面音箱", "2.0 · 两声道，最常用"},
    {"电视 / 回音壁", "5.1 · 客厅环绕"},
    {"多只音箱", "7.1.4 · 全景声 12 只"},
};
int onboardIndexForPreset(const std::string& preset) {
  if (preset == "2.0") return 0;
  if (preset == "5.1" || preset == "7.1") return 1;
  return 2;
}

int roomPresetIndex(const std::string& preset) {
  for (int i = 0; i < kRoomPresetCount; ++i)
    if (preset == kRoomPresets[i]) return i;
  return 4;
}

int canonicalSlotForName(const std::string& n) {
  static const char* names[12] = {"L", "R", "C", "LFE", "Ls", "Rs", "Lb", "Rb", "Ltf", "Rtf", "Ltr", "Rtr"};
  for (int i = 0; i < 12; ++i)
    if (n == names[i]) return i;
  return -1;
}

std::vector<int> roomSpeakerSlots(int choice) {
  std::vector<int> slots;
  if (choice < 0 || choice >= kRoomPresetCount) return slots;
  const ic::LayoutTarget lay = ic::makeBuiltinLayout(kRoomPresets[choice]);
  for (const auto& sp : lay.speakers) {
    const int slot = canonicalSlotForName(sp.name);
    if (slot >= 0 && std::find(slots.begin(), slots.end(), slot) == slots.end()) slots.push_back(slot);
  }
  return slots;
}

juce::String fmtTime(double sec) {
  if (sec < 0.0) sec = 0.0;
  const int s = static_cast<int>(sec + 0.5);
  return juce::String(s / 60).paddedLeft('0', 2) + ":" + juce::String(s % 60).paddedLeft('0', 2);
}

// "ffmpeg:7.1(side)" → "7.1(side)"；"ffmpeg:7.1" → "7.1"；空 → "-"
juce::String viewLayoutName(const std::string& n) {
  std::string s = n;
  const std::string pfx = "ffmpeg:";
  if (s.rfind(pfx, 0) == 0) s = s.substr(pfx.size());
  return s.empty() ? juce::String("-") : juce::String(s);
}

// 7.1.4 通道在球面上的示意角度：azimuth（0=前，正右）、elevation
struct RayDir { float az; float el; };
const RayDir kRay[12] = {
    {-30, 0},   {30, 0},    {0, 0},     {0, -55},    // L R C LFE
    {-110, 0},  {110, 0},   {-150, 0},  {150, 0},    // Ls Rs Lb Rb
    {-45, 45},  {45, 45},   {-135, 45}, {135, 45},   // Ltf Rtf Ltr Rtr
};
// 界面显示采用 Dolby 7.1.4 常用称呼：Lss/Rss（侧环绕）、Lsr/Rsr（后环绕）、Ltf/Rtf/Ltr/Rtr（顶置）
// 注意：内部布局/工程/OpenJOC 掩码仍用规范名 Ls/Rs/Lb/Rb，仅此处集中做显示名映射。
const char* kChName[12] = {"L", "R", "C", "LFE", "Lss", "Rss", "Lsr", "Rsr", "Ltf", "Rtf", "Ltr", "Rtr"};

void drawDashedRoundRect(juce::Graphics& g, juce::Rectangle<float> r, float radius, juce::Colour c) {
  juce::Path p;
  p.addRoundedRectangle(r, radius);
  const float dashes[] = {6.0f, 5.0f};
  juce::Path dashed;
  juce::PathStrokeType(1.0f).createDashedStroke(dashed, p, dashes, 2);
  g.setColour(c);
  g.fillPath(dashed);
}

// 顶栏可见按钮：播放页「打开文件」与全页「关闭」（1280×720 下也保证可见可点）
void drawOpenFileButton(juce::Graphics& g, juce::Rectangle<int> rect, bool compact) {
  const auto r = rect.toFloat();
  juce::ColourGradient grad(hex(0x1D1713), r.getX(), r.getY(), hex(0x120F0C), r.getX(), r.getBottom(), false);
  g.setGradientFill(grad);
  g.fillRoundedRectangle(r, 8.0f);
  g.setColour(gold3.withAlpha(0.78f));
  g.drawRoundedRectangle(r.reduced(0.5f), 8.0f, 1.0f);
  g.setColour(textGold);
  g.setFont(sans(compact ? 13.5f : 14.0f, 0.03f));
  g.drawText(U8("打开文件"), r, juce::Justification::centred, false);
}

void drawTopCloseButton(juce::Graphics& g, juce::Rectangle<int> rect) {
  const auto r = rect.toFloat();
  g.setColour(hex(0x17120F, 0.92f));
  g.fillRoundedRectangle(r, 8.0f);
  g.setColour(gold3.withAlpha(0.55f));
  g.drawRoundedRectangle(r.reduced(0.5f), 8.0f, 1.0f);
  g.setColour(textSecondary);
  g.setFont(sans(13.0f, 0.04f));
  g.drawText(U8("关闭"), r, juce::Justification::centred, false);
}

juce::String vizStyleLabel(int style) {
  switch (style) {
    case 1: return U8("声波池");
    case 2: return U8("金丝声弦");
    case 3: return U8("声幕极光");
    default: return U8("体积多球");
  }
}

juce::String vizStyleHint(int style) {
  switch (style) {
    case 1: return U8("播放中 · 声波池：波前从发声音箱向外传播并相干叠加 · 低频整池起伏 · 拖动环绕/缩放");
    case 2: return U8("播放中 · 金丝声弦：一弦一音箱 · 光脉冲沿弦汇向听音珠 · 拖动环绕/缩放");
    case 3: return U8("播放中 · 声幕极光：按扬声器方向展开的暖金声幕 · 扩散度=包围范围 · 拖动环绕/缩放");
    default: return U8("播放中 · 绿十字=全部输出声道的能量重心 · 光点=各声道→重心连线 · 拖动环绕/缩放");
  }
}

} // namespace

MainComponent::PresentationOverlay::PresentationOverlay(MainComponent& owner) : owner_(owner) {
  setInterceptsMouseClicks(false, false);
  setOpaque(false);
}

void MainComponent::PresentationOverlay::paint(juce::Graphics& g) { owner_.paintPresentationOverlay(g); }

MainComponent::MainComponent(juce::String openFilePath, bool demo, bool classicViz, bool presentation,
                             bool engineering) {
#ifdef _WIN32
  // 给 UI 消息线程起名，便于性能采样区分（只用于诊断，不影响行为）
  using SetThreadDescFn = long(__stdcall*)(void*, const wchar_t*);
  static SetThreadDescFn setThreadDesc = reinterpret_cast<SetThreadDescFn>(reinterpret_cast<void*>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
  if (setThreadDesc) setThreadDesc(GetCurrentThread(), L"lp-ui");
#endif
  setOpaque(true);
  setWantsKeyboardFocus(true);
  for (int i = 0; i < 12; ++i) { rmsDb_[static_cast<size_t>(i)] = -60.0f; peakHold_[static_cast<size_t>(i)] = -60.0f; }
  volumeViz_ = !classicViz;
  // M21：支持用 LP_VIZ_STYLE 选初始可视化（自动化截图/验证方便：volume|wavepool|strings|aurora）；
  // 环境变量只覆盖本次启动的初始视图，不覆盖 settings.json 中已保存的用户选择。
  {
    const auto envStyle = juce::SystemStats::getEnvironmentVariable("LP_VIZ_STYLE", {});
    if (const auto parsed = lp::ui::parseVizStyleToken(envStyle.toStdString())) {
      vizStyle_ = *parsed;
      vizStyleEnvOverride_ = true;
    }
  }
  // 原有 Luminous 体积渲染视图（OpenGL 子组件，覆盖中区；欢迎页隐藏）
  viz_ = std::make_unique<LuminousVizView>(engine_);
  viz_->setVizStyle(static_cast<luminous::render::VizStyle>(vizStyle_));
  addChildComponent(*viz_);
  viz_->setVisible(false);
  videoPreview_ = std::make_unique<VideoPreview>();
  if (viz_) {
    viz_->setVideoMailbox(videoPreview_->mailbox());
    viz_->setVideoWallEnabled(videoWall_);
  }
  // M9 标记备注输入框（仅标记对话框打开时显示；用真实 TextEditor 以支持中文输入法）
  markerEditor_.setMultiLine(false);
  markerEditor_.setReturnKeyStartsNewLine(false);
  markerEditor_.setFont(sans(16.0f, 0.02f));
  markerEditor_.setColour(juce::TextEditor::backgroundColourId, hex(0x151110));
  markerEditor_.setColour(juce::TextEditor::textColourId, textPrimary);
  markerEditor_.setColour(juce::TextEditor::outlineColourId, gold3.withAlpha(0.55f));
  markerEditor_.setColour(juce::TextEditor::focusedOutlineColourId, gold1);
  markerEditor_.setColour(juce::TextEditor::highlightColourId, gold2.withAlpha(0.28f));
  markerEditor_.setColour(juce::CaretComponent::caretColourId, gold1);
  markerEditor_.setTextToShowWhenEmpty(U8("输入标记备注（可留空使用默认备注）"), textMuted);
  markerEditor_.onReturnKey = [this] { confirmMarkerDialog(); };
  markerEditor_.onEscapeKey = [this] { closeMarkerDialog(); };
  addChildComponent(markerEditor_);
  // A03 覆盖层（经典视图路径）：透明子组件浮在自绘球体之上
  overlay_ = std::make_unique<PresentationOverlay>(*this);
  addChildComponent(*overlay_);
  overlay_->setVisible(false);
  // A03 覆盖层（体积渲染路径）：GL 上下文在 Windows 上是独立原生子窗口，会盖住 JUCE 兄弟组件，
  // 所以文字必须由 GL 线程在每帧末尾合成（见 LuminousVizView::renderOverlayGl）。
  viz_->setOverlayPainter([this](juce::Graphics& g, int w, int h) {
    if (glOverlayActive_.load(std::memory_order_relaxed)) paintPresentationOverlayTo(g, static_cast<float>(w), static_cast<float>(h));
  });
  startTimerHz(30);
  loadRecent();
  loadSettings();
  loadRecovery();
  appendLog(U8("应用"), U8("启动 Luminous Player 0.2.0"));
  if (!firstRunDone_ && !demo && openFilePath.isEmpty()) openOnboarding();
  if (demo) {
    // --demo：直接进入 A02，用 MockSignalDecoder(7.1.4) 经真实 Session/ISA/输出驱动界面
    loadDemo();
  } else if (openFilePath.isNotEmpty() && juce::File(openFilePath).existsAsFile()) {
    const juce::File f(openFilePath);
    if (f.getFileExtension().equalsIgnoreCase(".lumenproj")) loadProjectFile(f);
    else loadFile(f);
  }
  if (presentation && view_ == View::Player) {
    // 窗口尚未显示/全屏，等消息循环开始后再进入演示模式
    juce::Component::SafePointer<MainComponent> safe(this);
    juce::MessageManager::callAsync([safe] {
      if (safe) safe->enterPresentation();
    });
  }
  if (engineering && view_ == View::Player) {
    // --engineering：启动后直接进入 A07 工程模式（自动化截图/验证用）
    juce::Component::SafePointer<MainComponent> safe(this);
    juce::MessageManager::callAsync([safe] {
      if (safe) safe->toggleEngineering();
    });
  }
  // M8 无障碍：窗口显示后立即让主组件持有键盘焦点，无需先点一下鼠标即可使用 Tab/快捷键
  juce::Component::SafePointer<MainComponent> safeFocus(this);
  juce::MessageManager::callAsync([safeFocus] {
    if (safeFocus) safeFocus->grabKeyboardFocus();
  });
}

MainComponent::~MainComponent() {
  stopTimer();
  if (videoPreview_) videoPreview_->stop();
  engine_.close();
}

// ---------------- M8 无障碍 / VoiceOver ----------------
class MainComponent::MainAccessibilityHandler final : public juce::AccessibilityHandler {
public:
  explicit MainAccessibilityHandler(MainComponent& owner)
      : juce::AccessibilityHandler(
            owner, juce::AccessibilityRole::group,
            juce::AccessibilityActions()
                .addAction(juce::AccessibilityActionType::press, [&owner] { owner.activateFocusedTarget(); })
                .addAction(juce::AccessibilityActionType::toggle, [&owner] {
                  if (!owner.activateFocusedTarget() && !owner.onboardDlg_ && !owner.roomDlg_ && !owner.engineDlg_)
                    owner.engine_.togglePlay();
                })),
        owner_(owner) {}
  juce::String getTitle() const override { return owner_.accessibleTitle(); }
  juce::String getDescription() const override { return owner_.accessibleDescription(); }
  juce::String getHelp() const override {
    return juce::String::fromUTF8("Tab 切换控件焦点，Enter 或空格激活；Space 播放暂停，左右方向键快退快进 5 秒，F 进入演示全屏。");
  }

private:
  MainComponent& owner_;
};

std::unique_ptr<juce::AccessibilityHandler> MainComponent::createAccessibilityHandler() {
  return std::make_unique<MainAccessibilityHandler>(*this);
}

juce::String MainComponent::accessibleTitle() {
  if (onboardDlg_)
    return U8("Luminous Player 初次引导，第 ") + juce::String(onboardStep_ + 1) + U8(" 步，共 3 步");
  if (licenseDlg_) return U8("Luminous Player 开源许可与第三方组件");
  if (engineDlg_) return U8("Luminous Player 播放方式");
  if (roomDlg_) return U8("Luminous Player 声音从哪里出来");
  if (engineering_) return U8("Luminous Player 工程分析");
  if (presentation_) return U8("Luminous Player 演示全屏");
  if (view_ == View::Welcome) return U8("Luminous Player 欢迎页");
  return U8("Luminous Player 播放器 · ") + trackName_;
}

juce::String MainComponent::channelMeterAccessibleSummary() const {
  juce::StringArray parts;
  for (int i = 0; i < 12; ++i) {
    const float db = rmsDb_[static_cast<size_t>(i)];
    if (db <= -59.5f) {
      parts.add(juce::String(kChName[i]) + U8(" 静音"));
    } else {
      char buf[48];
      std::snprintf(buf, sizeof buf, "%s %.0f dB", kChName[i], static_cast<double>(db));
      parts.add(juce::String::fromUTF8(buf));
    }
  }
  return parts.joinIntoString(U8("，"));
}

juce::String MainComponent::accessibleDescription() {
  juce::StringArray parts;
  if (onboardDlg_) {
    static const char* kStepTitles[3] = {"声音从哪里出来？", "逐只试音：听清每只音箱的位置", "设置完成"};
    parts.add(U8(kStepTitles[onboardStep_]));
    const int choice = std::clamp(onboardChoice_, 0, kOnboardCount - 1);
    const char* preset = kOnboardPresets[choice];
    if (onboardStep_ == 0) {
      parts.add(U8("当前选择：") + U8(kOnboardCards[choice].title) + U8("，目标布局 ") + juce::String(preset) +
                U8("。可选：耳机 / 桌面音箱 2.0、电视 / 回音壁 5.1、多只音箱 7.1.4。"));
    } else if (onboardStep_ == 1) {
      const auto slots = roomSpeakerSlots(roomChoice_);
      int routable = 0;
      for (int slot : slots)
        if (slot >= 0 && slot < 12 && roomSlotRoutable_[slot]) ++routable;
      const PlayerSnapshot s = engine_.snapshot();
      const juce::String dev = s.deviceName.empty() ? U8("未知输出设备") : juce::String::fromUTF8(s.deviceName.c_str());
      parts.add(U8("输出设备：") + dev + U8("，当前设备 ") + juce::String(s.deviceChannels > 0 ? s.deviceChannels : 2) +
                U8(" 声道，本布局可试 ") + juce::String(routable) + U8(" / ") + juce::String(static_cast<int>(slots.size())) +
                U8(" 只音箱。响一只、亮一只；灰色声道表示当前输出设备未覆盖，不会出声。"));
    } else {
      static const char* kEngSummary[3] = {"自动选择（推荐）", "沉浸渲染 Engine A", "系统渲染 Engine B"};
      parts.add(U8("已选场景：") + U8(kOnboardCards[choice].title) + U8("，目标布局 ") + juce::String(preset) + U8("，") +
                juce::String(ic::makeBuiltinLayout(preset).channelCount()) + U8(" 只音箱；默认播放方式：") +
                U8(kEngSummary[std::clamp(onboardEngineChoice_, 0, 2)]) + U8("。按 1 自动、2 沉浸、3 系统切换，按回车开始聆听。"));
    }
  } else if (licenseDlg_) {
    parts.add(U8("开源许可与第三方组件：JUCE 8（AGPLv3 或商业许可）、原 Luminous 可视化内核（AGPLv3）、OpenJOC 0.22.1（Apache 2.0）、FFmpeg/FFprobe（LGPL/GPL，外部调用）、思源黑体与思源宋体（OFL 1.1）、JetBrains Mono（OFL 1.1）。本软件为非 Dolby 认证的本地播放器。按 Escape 关闭。"));
  } else if (engineDlg_) {
    parts.add(U8("选择播放方式：自动选择（推荐）适合大多数情况，也可强制指定引擎 A 或引擎 B。Tab 切换，Enter 激活。"));
  } else if (roomDlg_) {
    parts.add(U8("声音从哪里出来：可切换输出设备并刷新设备列表，选择房间布局预设，逐只试音确认每只音箱的位置，选择回环输入设备并开始声学回环延迟校准，再应用到当前播放。Tab 切换，Enter 激活。"));
    if (outputDeviceMenuOpen_) parts.add(U8("输出设备列表已展开，可按 Tab 选择设备。"));
    if (inputDeviceMenuOpen_) parts.add(U8("回环输入设备列表已展开，可按 Tab 选择设备。"));
  } else if (engineering_) {
    parts.add(U8("工程分析：显示真实探针、响度、声场指标与通道映射。按 Tab 切换页签，Escape 退出工程模式。"));
  } else if (presentation_) {
    parts.add(U8("演示全屏。Escape 或 F 退出，空格键播放暂停，左右方向键前后跳转 5 秒。"));
  } else if (view_ == View::Welcome) {
    juce::String recentText;
    if (!recent_.empty()) {
      recentText = U8("最近播放：");
      const int n = std::min<int>(static_cast<int>(recent_.size()), 3);
      for (int i = 0; i < n; ++i) recentText += (i > 0 ? U8("；") : juce::String()) + recent_[static_cast<size_t>(i)].name;
      recentText += U8("。");
    }
    parts.add(U8("把声音放进房间。") + recentText + U8("按 Tab 选择文件或最近播放，按回车激活。"));
    if (recoveryPosSec_ > 0.0 && recoveryPath_.isNotEmpty())
      parts.add(U8("可继续上次播放：") + recoveryName_ + U8("，") + fmtTime(recoveryPosSec_) + U8("，按 R 继续。"));
  } else {
    parts.add(trackName_ + U8("，") + stateText_ + U8("，目标布局 ") + layoutText_ + U8("，") + engineLabel_ + U8("。"));
    parts.add(muted_ ? U8("当前已静音，音量设置 ") + juce::String(lp::ui::volumePercent(volume_)) + U8("%。")
                     : U8("当前音量 ") + juce::String(lp::ui::volumePercent(volume_)) + U8("%。"));
    parts.add(U8("声场摘要：") + spatialSummary_);
    parts.add(U8("12 通道电平：") + channelMeterAccessibleSummary());
  }
  auto targets = collectFocusTargets();
  if (focusIdx_ >= 0 && focusIdx_ < static_cast<int>(targets.size()))
    parts.add(U8("当前焦点：") + targets[static_cast<size_t>(focusIdx_)].label + U8("。"));
  parts.add(U8("Tab 移动焦点，Enter 或空格激活；Space 播放暂停，左右方向键快退快进 5 秒，上下方向键调节音量，点击喇叭可静音。"));
  return parts.joinIntoString(U8(" "));
}

juce::String MainComponent::buildSpatialSummary(const PlayerSnapshot& s) const {
  lp::ui::SpatialSummaryInput in;
  in.hasSession = s.hasSession;
  in.playing = s.playing;
  in.ended = s.ended;
  in.energy[0] = energy_[0];
  in.energy[1] = energy_[1];
  in.energy[2] = energy_[2];
  in.diffuseness = diffusion_;
  // M19：列出主要贡献声道（与能量重心互相印证）。
  // 例：OpenJOC 兼容渲染 TFL 测试音时同时输出 FL(bed) 与 Ltf，重心落在两者之间；
  // 明确写出「主要来自 L、Ltf 声道」可以解释为什么绿十字不在 Ltf 图标正上方。
  if (s.hasSession && s.playing) {
    static const char* const kSlotForSummary[12] = {"L", "R", "C", "LFE", "Ls", "Rs", "Lb", "Rb", "Ltf", "Rtf", "Ltr", "Rtr"};
    std::array<std::pair<float, const char*>, 12> act{};
    int nAct = 0;
    float topDb = -200.0f;
    for (int i = 0; i < 12; ++i) {
      const float db = s.rmsDb[static_cast<size_t>(i)];
      if (i == 3 || !std::isfinite(db) || db <= -90.0f) continue; // LFE 无方向，不计入重心来源
      act[static_cast<size_t>(nAct++)] = {db, kSlotForSummary[i]};
      if (db > topDb) topDb = db;
    }
    if (nAct > 0 && topDb > -90.0f) {
      std::sort(act.begin(), act.begin() + nAct, [](const auto& a, const auto& b) { return a.first > b.first; });
      std::string src = act[0].second;
      if (nAct > 1 && act[1].first >= topDb - 10.0f) src += std::string("、") + act[1].second;
      in.sourcesUtf8 = src;
    }
  }
  return juce::String::fromUTF8(lp::ui::buildSpatialSummaryUtf8(in).c_str());
}

std::vector<MainComponent::FocusTarget> MainComponent::collectFocusTargets() {
  std::vector<FocusTarget> v;
  auto add = [&](juce::Rectangle<int> r, const juce::String& label, std::function<void()> fn) {
    if (!r.isEmpty()) v.push_back(FocusTarget{r, label, std::move(fn)});
  };
  if (licenseDlg_) {
    const auto cc = licenseCloseRect_;
    add(cc, U8("关闭开源许可"), [this] { closeLicenseDialog(); });
    return v;
  }
  if (onboardDlg_) {
    if (outputDeviceMenuOpen_ && onboardStep_ == 1) {
      for (size_t i = 0; i < outputDeviceItemRects_.size() && i < outputDevices_.size(); ++i) {
        const auto& d = outputDevices_[i];
        const std::string uid = d.uid;
        add(outputDeviceItemRects_[i],
            U8("输出设备：") + juce::String::fromUTF8(d.name.c_str()) + U8("，") +
                juce::String(std::max(1, d.maxOutputChannels)) + U8(" 声道"),
            [this, uid] { chooseOutputDevice(uid); });
      }
    }
    if (onboardStep_ == 0) {
      for (int i = 0; i < kOnboardCount; ++i) {
        const auto rect = onboardOptRect_[static_cast<size_t>(i)];
        add(rect, U8("使用场景：") + U8(kOnboardCards[i].title) + U8("，") + juce::String(kOnboardPresets[i]) + U8("，") +
                      juce::String(ic::makeBuiltinLayout(kOnboardPresets[i]).channelCount()) + U8(" 只音箱"),
            [this, rect] { handleOnboardClick(rect.getCentre()); });
      }
    } else if (onboardStep_ == 1) {
      const auto slots = roomSpeakerSlots(roomChoice_);
      for (int i = 0; i < static_cast<int>(slots.size()) && i < 12; ++i) {
        const auto rect = roomSpeakerRect_[i];
        const int slot = slots[static_cast<size_t>(i)];
        if (rect.isEmpty() || slot < 0 || slot >= 12) continue;
        const bool rout = roomSlotRoutable_[slot];
        add(rect, U8("试音声道 ") + juce::String(kChName[slot]) + (rout ? U8("，可试音") : U8("，设备未覆盖")),
            [this, rect] { handleOnboardClick(rect.getCentre()); });
      }
      const auto tr = onboardToneStartRect_;
      add(tr, roomToneRunning_ ? U8("停止试音") : U8("开始逐只试音"), [this, tr] { handleOnboardClick(tr.getCentre()); });
      const auto dv = onboardDeviceRect_;
      add(dv, U8("选择输出设备"), [this, dv] { handleOnboardClick(dv.getCentre()); });
    } else {
      static const char* kEng[3] = {"自动选择（推荐）", "沉浸渲染 Engine A", "系统渲染 Engine B"};
      for (int i = 0; i < 3; ++i) {
        const auto rect = onboardEngineRect_[static_cast<size_t>(i)];
        add(rect, U8("默认播放方式：") + U8(kEng[i]), [this, rect] { handleOnboardClick(rect.getCentre()); });
      }
    }
    if (onboardStep_ > 0) {
      const auto pr = onboardPrevRect_;
      add(pr, U8("上一步"), [this, pr] { handleOnboardClick(pr.getCentre()); });
    }
    const auto sk = onboardSkipRect_;
    add(sk, U8("跳过引导"), [this, sk] { handleOnboardClick(sk.getCentre()); });
    const auto nx = onboardNextRect_;
    const juce::String nxLabel = onboardStep_ == 0 ? U8("下一步：试音") : (onboardStep_ == 1 ? U8("下一步：完成") : U8("开始聆听"));
    add(nx, nxLabel, [this, nx] { handleOnboardClick(nx.getCentre()); });
    return v;
  }
  if (engineDlg_) {
    static const char* kLabels[3] = {"播放方式：自动选择（推荐）", "播放方式：引擎 A", "播放方式：引擎 B"};
    for (int i = 0; i < 3; ++i) {
      const auto rect = dlgCardRect_[i];
      add(rect, U8(kLabels[i]), [this, rect] { handleEngineDialogClick(rect.getCentre()); });
    }
    const auto ap = dlgApplyRect_, cc = dlgCancelRect_;
    add(ap, U8("应用播放方式"), [this, ap] { handleEngineDialogClick(ap.getCentre()); });
    add(cc, U8("取消"), [this, cc] { handleEngineDialogClick(cc.getCentre()); });
    return v;
  }
  if (roomDlg_) {
    if (inputDeviceMenuOpen_) {
      for (size_t i = 0; i < inputDeviceItemRects_.size() && i < inputDevices_.size(); ++i) {
        const std::string nm = inputDevices_[i].name;
        add(inputDeviceItemRects_[i],
            U8("回环输入设备：") + juce::String::fromUTF8(nm.c_str()) + (inputDevices_[i].isDefault ? U8("，默认输入") : ""),
            [this, nm] { chooseInputDevice(nm); });
      }
    }
    if (outputDeviceMenuOpen_) {
      for (size_t i = 0; i < outputDeviceItemRects_.size() && i < outputDevices_.size(); ++i) {
        const auto& d = outputDevices_[i];
        const std::string uid = d.uid;
        add(outputDeviceItemRects_[i],
            U8("输出设备：") + juce::String::fromUTF8(d.name.c_str()) + U8("，") +
                juce::String(std::max(1, d.maxOutputChannels)) + U8(" 声道"),
            [this, uid] { chooseOutputDevice(uid); });
      }
    }
    const auto dv = roomDeviceRect_, rf = roomDeviceRefreshRect_, ri = roomInputRect_, cs = roomCalibStartRect_;
    add(dv, U8("选择输出设备，当前：") + engine_.snapshot().deviceName, [this, dv] { handleRoomDialogClick(dv.getCentre()); });
    add(rf, U8("刷新输出设备列表"), [this, rf] { handleRoomDialogClick(rf.getCentre()); });
    add(ri, U8("选择回环输入设备，当前：") +
                (roomInputName_.empty() ? juce::String(U8("未检测到输入设备")) : juce::String::fromUTF8(roomInputName_.c_str())),
        [this, ri] { handleRoomDialogClick(ri.getCentre()); });
    add(cs, roomCalibWaiting_ ? U8("取消回环校准") : U8("开始声学回环延迟校准"),
        [this, cs] { handleRoomDialogClick(cs.getCentre()); });
    for (int i = 0; i < 6; ++i) {
      const auto rect = roomCardRect_[i];
      add(rect, U8("房间布局预设：") + U8(kRoomCards[i].title) + U8("，") + (i < 5 ? juce::String(kRoomPresets[i]) : U8("自定义待开放")),
          [this, rect] { handleRoomDialogClick(rect.getCentre()); });
    }
    const auto slots = roomSpeakerSlots(roomChoice_);
    for (int i = 0; i < static_cast<int>(slots.size()) && i < 12; ++i) {
      const auto rect = roomSpeakerRect_[i];
      const int slot = slots[static_cast<size_t>(i)];
      if (rect.isEmpty() || slot < 0 || slot >= 12) continue;
      add(rect, U8("试音声道 ") + juce::String(kChName[slot]), [this, rect] { handleRoomDialogClick(rect.getCentre()); });
    }
    const auto st = roomStartRect_, rc = roomRecalRect_, ap = roomApplyRect_, cc = roomCancelRect_;
    add(st, U8("逐只试音"), [this, st] { handleRoomDialogClick(st.getCentre()); });
    add(rc, U8("重读驱动延迟"), [this, rc] { handleRoomDialogClick(rc.getCentre()); });
    add(ap, U8("应用目标布局"), [this, ap] { handleRoomDialogClick(ap.getCentre()); });
    add(cc, U8("取消"), [this, cc] { handleRoomDialogClick(cc.getCentre()); });
    return v;
  }
  if (engineering_) {
    const auto bk = engBackRect_;
    add(bk, U8("退出工程模式"), [this, bk] { handleEngineeringClick(bk.getCentre()); });
    const auto ta = engTabAnalysisRect_, tm = engTabMapRect_;
    add(ta, U8("分析页签"), [this, ta] { handleEngineeringClick(ta.getCentre()); });
    add(tm, U8("通道映射页签"), [this, tm] { handleEngineeringClick(tm.getCentre()); });
    if (engPage_ == 1) {
      const auto mb = engMapBackRect_, mc = engMapCsvRect_;
      add(mb, U8("返回分析"), [this, mb] { handleEngineeringClick(mb.getCentre()); });
      add(mc, U8("导出通道映射 CSV"), [this, mc] { handleEngineeringClick(mc.getCentre()); });
    }
    return v;
  }
  if (view_ == View::Welcome) {
    if (recoveryPosSec_ > 0.0 && recoveryPath_.isNotEmpty()) {
      const auto rr = resumeRect_;
      add(rr, U8("继续上次播放，") + fmtTime(recoveryPosSec_) + U8("，") + recoveryName_,
          [this] { resumeLastPlayback(); });
    }
    const auto ll = licenseLinkRect_;
    add(ll, U8("开源许可与第三方组件"), [this] { openLicenseDialog(); });
    const auto cb = chooseBtn_;
    add(cb, U8("选择文件"), [this] { openChooser(); });
    const auto cl = topCloseRect_;
    add(cl, U8("关闭程序"), [] {
      if (auto* app = juce::JUCEApplication::getInstance()) app->systemRequestedQuit();
    });
    const int n = std::min<int>(static_cast<int>(recent_.size()), 3);
    for (int i = 0; i < n; ++i) {
      const auto rect = recentRects_[static_cast<size_t>(i)];
      add(rect, U8("最近播放：") + recent_[static_cast<size_t>(i)].name, [this, i] {
        const auto& e = recent_[static_cast<size_t>(i)];
        juce::File f(e.path);
        if (f.existsAsFile()) {
          loadFile(f);
        } else {
          recent_.erase(recent_.begin() + i);
          saveRecent();
          errorText_ = U8("找不到该文件，已从最近列表移除");
          layoutFor(getWidth(), getHeight());
        }
      });
    }
    return v;
  }
  const auto pb = playBtn_;
  add(pb, playing_ ? U8("暂停") : U8("播放"), [this] { engine_.togglePlay(); });
  const auto of = openFileRect_;
  add(of, U8("打开其他文件"), [this] { openChooser(); });
  const auto cl = topCloseRect_;
  add(cl, U8("关闭程序"), [] {
    if (auto* app = juce::JUCEApplication::getInstance()) app->systemRequestedQuit();
  });
  const auto mr = ctrlMuteRect_;
  add(mr, muted_ ? U8("取消静音，当前已静音") : U8("静音，当前音量 ") + juce::String(lp::ui::volumePercent(volume_)) + "%",
      [this] { togglePlayerMute(true); });
  const auto vr = ctrlVolumeRect_.expanded(0, 10);
  add(vr, U8("音量滑杆，当前 ") + juce::String(lp::ui::volumePercent(volume_)) + "%" + (muted_ ? U8("（静音）") : juce::String()) +
              U8("，左右方向键调整，回车静音"),
      [this] { togglePlayerMute(true); });
  const auto vt = vizToggleRect_;
  add(vt, U8("切换可视化：体积多球 / 声波池 / 金丝声弦 / 声幕极光"), [this] { toggleVizMode(); });
  const auto gr = gearRect_;
  add(gr, U8("播放方式"), [this] { openEngineDialog(); });
  const auto rb = roomBtnRect_;
  add(rb, U8("声音从哪里出来"), [this] { openRoomDialog(); });
  const auto lg = logoRect_;
  add(lg, U8("返回首页"), [this] { goWelcome(); });
  const auto tf = topFullRect_;
  add(tf, U8("进入演示全屏"), [this] { enterPresentation(); });
  return v;
}

bool MainComponent::moveKeyboardFocus(bool backwards) {
  auto targets = collectFocusTargets();
  if (targets.empty()) return false;
  const int n = static_cast<int>(targets.size());
  if (focusIdx_ < 0 || focusIdx_ >= n) focusIdx_ = backwards ? n - 1 : 0;
  else focusIdx_ = (focusIdx_ + (backwards ? -1 : 1) + n) % n;
  announceFocusTarget();
  repaint();
  return true;
}

bool MainComponent::activateFocusedTarget() {
  auto targets = collectFocusTargets();
  if (focusIdx_ < 0 || focusIdx_ >= static_cast<int>(targets.size())) return false;
  auto fn = targets[static_cast<size_t>(focusIdx_)].activate;
  if (fn) fn();
  repaint();
  return true;
}

void MainComponent::announceFocusTarget() {
  auto targets = collectFocusTargets();
  if (focusIdx_ < 0 || focusIdx_ >= static_cast<int>(targets.size())) return;
  const juce::String msg = U8("已聚焦：") + targets[static_cast<size_t>(focusIdx_)].label + U8("，按回车或空格激活。");
  juce::AccessibilityHandler::postAnnouncement(msg, juce::AccessibilityHandler::AnnouncementPriority::low);
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
}

void MainComponent::paintFocusRing(juce::Graphics& g) {
  if (presentation_ || focusIdx_ < 0) return;
  auto targets = collectFocusTargets();
  if (focusIdx_ >= static_cast<int>(targets.size())) return;
  const auto r = targets[static_cast<size_t>(focusIdx_)].rect.toFloat().reduced(1.0f);
  if (r.getWidth() < 4.0f || r.getHeight() < 4.0f) return;
  // PRD §7.9：焦点环 1.5 px 金色 + 外侧 3 px 15% 金光，必须可见
  g.setColour(gold1.withAlpha(0.15f));
  g.drawRoundedRectangle(r.expanded(3.0f), 12.0f, 3.0f);
  g.setColour(gold1);
  g.drawRoundedRectangle(r, 10.0f, 1.5f);
}

void MainComponent::timerCallback() {
  phase_ += 0.033 * 2.0;
  // A05 逐只试音推进：每只 880 Hz 响 1.1 s，间隔 0.1 s（12 只约 15 秒）
  if ((roomDlg_ || onboardDlg_) && roomToneRunning_) {
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now >= roomToneUntilMs_) {
      engine_.stopSpeakerTone();
      roomToneActiveSlot_ = -1;
      ++roomToneQueueIdx_;
      if (roomToneQueueIdx_ < roomToneQueue_.size()) {
        if (!beginRoomToneSlot(roomToneQueue_[roomToneQueueIdx_])) roomToneRunning_ = false;
      } else {
        roomToneRunning_ = false;
        roomStatus_ = roomToneQueue_.size() > 1 ? U8("逐只试音完成") : U8("试音完成");
        roomNotice_.clear();
      }
      repaint();
    }
  }
  const PlayerSnapshot s = engine_.snapshot();
  playing_ = s.playing;
  demo_ = s.demo;
  posSec_ = s.posSec;
  durSec_ = s.durationSec;
  // M16 A05 回环校准完成/失败：成功结果写入 settings 并更新面板；失败只显示原因、不覆盖上次成功校准
  if (roomDlg_ && roomCalibWaiting_) {
    if (s.loopbackDone) {
      roomCalibWaiting_ = false;
      roomCalibDelayMs_ = s.loopbackDelayMs;
      roomCalibCorr_ = s.loopbackCorrelation;
      roomCalibError_.clear();
      savedLoopbackDelayMs_ = s.loopbackDelayMs;
      savedLoopbackCorr_ = s.loopbackCorrelation;
      savedLoopbackInput_ = juce::String::fromUTF8(s.loopbackInputName.c_str());
      saveSettings();
      roomNotice_ = U8("回环校准完成：") + juce::String(s.loopbackDelayMs, 1) + U8(" ms（输入 ") +
                    savedLoopbackInput_ + U8("）");
      appendLog(U8("A05"), U8("回环校准完成：实测 ") + juce::String(s.loopbackDelayMs, 2) + U8(" ms，相关 ") +
                               juce::String(s.loopbackCorrelation, 3) + U8("，输入 ") + savedLoopbackInput_ +
                               U8("，输入采样率 ") + juce::String(s.loopbackInputSampleRate, 0) + U8(" Hz"));
      if (auto* ah = getAccessibilityHandler())
        ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
      juce::AccessibilityHandler::postAnnouncement(roomNotice_, juce::AccessibilityHandler::AnnouncementPriority::medium);
      repaint();
    } else if (s.loopbackFailed) {
      roomCalibWaiting_ = false;
      roomCalibError_ = juce::String::fromUTF8(s.loopbackMessage.c_str());
      if (roomCalibError_.isEmpty()) roomCalibError_ = U8("未检测到有效的回环扫频");
      roomNotice_ = U8("回环校准失败：") + roomCalibError_;
      appendLog(U8("A05"), U8("回环校准失败：") + roomCalibError_);
      if (auto* ah = getAccessibilityHandler())
        ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
      juce::AccessibilityHandler::postAnnouncement(U8("回环校准失败：") + roomCalibError_,
                                                   juce::AccessibilityHandler::AnnouncementPriority::medium);
      repaint();
    }
  }
  if (s.hasSession) {
    const juce::String name = juce::String::fromUTF8(s.trackName.c_str());
    if (name.isNotEmpty()) trackName_ = name;
    if (s.demo) {
      const juce::String lay = viewLayoutName(s.renderLayout);
      trackSub_ = U8("Mock 信号 · ") + lay + U8(" · 实时分析");
      containerText_ = "MOCK";
      codecText_ = U8("正弦 ") + juce::String(s.renderChannels) + U8("ch · ") + lay;
      sampleRateText_ = "48 kHz";
    } else {
      containerText_ = juce::String(s.containerText);
      codecText_ = juce::String::fromUTF8(s.codecText.c_str());
      trackSub_ = juce::String::fromUTF8(s.codecText.c_str());
      sampleRateText_ = juce::String(s.deviceSampleRate > 0 ? s.deviceSampleRate : 0) + " Hz · float32";
    }
    layoutText_ = viewLayoutName(s.renderLayout);
    engineLabel_ = (s.engine == "B") ? U8("系统渲染") : U8("沉浸渲染");
    badgeText_ = U8("空间音频 · ") + viewLayoutName(s.renderLayout);
    statusLeft_ = U8("引擎 ") + juce::String(s.engine) + U8(" · 渲染 ") + viewLayoutName(s.renderLayout) + " (" +
                  juce::String(s.renderChannels) + U8("ch) → 设备 ") + viewLayoutName(s.deviceLayout) + " (" +
                  juce::String(s.deviceChannels) + U8("ch) · ") + juce::String::fromUTF8(s.deviceName.c_str());
    statusRight_ = juce::String(s.stateText) + U8(" · 延迟 ") +
                   juce::String(s.latencyFrames * 1000.0 / (s.deviceSampleRate > 0 ? s.deviceSampleRate : 48000), 1) +
                   U8(" ms");
    if (savedLoopbackDelayMs_ >= 0.0 && savedLoopbackCorr_ > 0.0 && savedLoopbackInput_.isNotEmpty())
      statusRight_ += U8(" · 回环 ") + juce::String(savedLoopbackDelayMs_, 1) + U8(" ms");
    else
      statusRight_ += U8(" · 未校准");
    statusRight_ += U8(" · 欠载 ") + juce::String(static_cast<juce::int64>(s.underrunFrames));
    errorText_ = juce::String::fromUTF8(s.error.c_str());
    hintText_ = juce::String::fromUTF8(s.hint.c_str());
    stateText_ = juce::String(s.stateText);
    jocMode_ = juce::String(s.jocMode);
    jocMessage_ = juce::String::fromUTF8(s.jocMessage.c_str());
    jocPreparing_ = s.jocPreparing;
    jocPrepareStatus_ = juce::String::fromUTF8(s.jocPreparingStatus.c_str());
    jocError_ = juce::String::fromUTF8(s.jocError.c_str());
    jocRenderMode_ = juce::String(s.jocRenderMode);
    jocSanitized_ = s.jocSanitized;
    jocRealtime_ = s.jocRealtime;
    jocSkippedAUs_ = s.jocSkippedAccessUnits;
    if (s.jocMode == "openjoc") {
      badgeText_ = jocError_.isNotEmpty() ? U8("Atmos JOC · 渲染失败")
                 : (jocPreparing_ ? U8("Atmos JOC · JOC 渲染准备中")
                                  : (U8("全景声 JOC · ") + layoutText_ + (jocRealtime_ ? U8(" 实时") : U8(""))));
    }
    // 渲染布局变化（打开新文件 / 演示）→ 同步到体积渲染视图的扬声器布局
    const juce::String key = juce::String::fromUTF8(s.renderLayout.c_str());
    if (key != vizLayoutKey_) syncVizLayout();
  }

  // 12 通道电平：真实 MeterFrame（槽位 L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr）；未映射/静音通道落 -60
  for (int i = 0; i < 12; ++i) {
    float base = -60.0f;
    if (playing_) {
      const float raw = s.rmsDb[static_cast<size_t>(i)];
      if (std::isfinite(raw)) base = juce::jlimit(-60.0f, 0.0f, raw);
    }
    auto& cur = rmsDb_[static_cast<size_t>(i)];
    cur += (base - cur) * (base > cur ? 0.55f : 0.16f);
    auto& hold = peakHold_[static_cast<size_t>(i)];
    float pk = -60.0f;
    if (playing_) {
      const float p = s.peakDb[static_cast<size_t>(i)];
      if (std::isfinite(p)) pk = juce::jlimit(-60.0f, 0.0f, p);
    }
    hold = std::max({hold - 0.35f, pk, cur});
    if (hold < -60.0f) hold = -60.0f;
  }
  if (playing_ && std::isfinite(s.lufs) && s.lufs > -100.0f) {
    lufs_ = hasLufs_ ? lufs_ + (s.lufs - lufs_) * 0.25f : s.lufs;
    hasLufs_ = true;
  } else if (!playing_ && !s.hasSession) {
    hasLufs_ = false;
    lufs_ = -60.0f;
  }
  if (playing_) {
    diffusion_ += (juce::jlimit(0.0f, 1.0f, s.diffuseness) - diffusion_) * 0.25f;
    for (int a = 0; a < 3; ++a) {
      const float ev = std::isfinite(s.energy[static_cast<size_t>(a)]) ? s.energy[static_cast<size_t>(a)] : 0.0f;
      energy_[static_cast<size_t>(a)] += (ev - energy_[static_cast<size_t>(a)]) * 0.22f;
    }
  }
  if (!s.hasSession) {
    energy_ = {0.0f, 0.0f, 0.0f};
    diffusion_ = 0.0f;
  }
  spatialSummary_ = buildSpatialSummary(s);
  // M11 崩溃恢复（PRD §6.13）：播放中每 5 s 写一次 recovery.json（位置 + 媒体 + 可选工程路径）；自然播完清除
  if (view_ == View::Player && s.hasSession && !s.demo) {
    if (s.ended) {
      if (recoveryStoreFile().existsAsFile() || recoveryPath_.isNotEmpty()) clearRecoveryFile();
      lastRecoveryWriteMs_ = 0;
    } else if (s.playing && s.durationSec > 2.0 && s.posSec > 1.0 && s.posSec < s.durationSec - 1.0) {
      const juce::uint32 nowMs = juce::Time::getMillisecondCounter();
      if (lastRecoveryWriteMs_ == 0 || nowMs - lastRecoveryWriteMs_ >= 5000) {
        lastRecoveryWriteMs_ = nowMs;
        writeRecovery();
      }
    }
  }
  // VoiceOver：播放时每秒通知一次值变化（含一句话摘要与电平数值），避免 30 Hz 刷屏
  const double nowMsA11y = juce::Time::getMillisecondCounterHiRes();
  if (s.hasSession && nowMsA11y - lastA11yNotifyMs_ >= 1000.0) {
    lastA11yNotifyMs_ = nowMsA11y;
    if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
  }
  publishPresentationModel();
  updatePresentationCursor();
  if (presentation_ && overlay_) overlay_->repaint();
  // M6/M20 视频预览：以音频主时钟推进；有新帧时转成 juce::Image 供左栏封面绘制
  if (videoPreview_ && videoPreview_->active()) {
    videoPreview_->update(posSec_, playing_);
    uint64_t seen = videoSeq_;
    int fw = 0, fh = 0;
    std::vector<uint8_t> rgb;
    if (videoPreview_->copyFrameIfNew(seen, fw, fh, rgb)) {
      videoSeq_ = seen;
      if (fw > 0 && fh > 0 && rgb.size() == static_cast<size_t>(fw) * static_cast<size_t>(fh) * 3) {
        videoFrame_ = juce::Image(juce::Image::RGB, fw, fh, true);
        juce::Image::BitmapData bd(videoFrame_, juce::Image::BitmapData::writeOnly);
        const int rowBytes = fw * 3;
        for (int y = 0; y < fh; ++y) {
          std::memcpy(bd.getLinePointer(y), rgb.data() + static_cast<size_t>(y) * rowBytes, static_cast<size_t>(rowBytes));
        }
      } else {
        // 信箱被清空（Seek 重启中）：立即收起旧帧，等追到新位置再显示，避免把旧位置画面当成当前画面
        videoFrame_ = {};
      }
    }
  }
  // M19：整窗 repaint 节流。1366×768 软件绘制整窗开销很大（实测 30 Hz 时该线程占约 70% 单核），
  // 在 2 核机器上和 OpenJOC 实时解码抢 CPU 导致欠载。实时 JOC 播放期间降到约 10 Hz（时间码按秒、
  // 电平表 10 Hz 足够），其它播放 15 Hz，空闲 8 Hz；交互操作仍各自即时 repaint()。
  const double uiNowMs = juce::Time::getMillisecondCounterHiRes();
  const double uiMinMs = (playing_ && jocRealtime_) ? 100.0 : (playing_ ? 66.0 : 125.0);
  if (lastUiPaintMs_ <= 0.0 || uiNowMs - lastUiPaintMs_ >= uiMinMs) {
    lastUiPaintMs_ = uiNowMs;
    repaint();
  }
}

void MainComponent::publishPresentationModel() {
  const juce::ScopedLock l(presentationModelLock_);
  presentationModel_.posSec = posSec_;
  presentationModel_.durSec = durSec_;
  presentationModel_.trackName = trackName_;
  presentationModel_.trackSub = trackSub_;
  presentationModel_.layoutText = layoutText_;
  presentationModel_.engineLabel = engineLabel_ +
      U8(" · ") + (volumeViz_ ? vizStyleLabel(vizStyle_) : U8("经典金球"));
}

void MainComponent::updatePresentationCursor() {
  if (!presentation_) return;
  const auto p = juce::Desktop::getInstance().getMainMouseSource().getScreenPosition();
  const double now = juce::Time::getMillisecondCounterHiRes();
  if (p.getDistanceFrom(lastMouseScreenPos_) > 0.5f) {
    lastMouseScreenPos_ = p;
    lastMouseActivityMs_ = now;
  }
  const bool shouldHide = (now - lastMouseActivityMs_) > 3000.0;
  if (shouldHide != cursorHidden_) {
    cursorHidden_ = shouldHide;
    const juce::MouseCursor c(shouldHide ? juce::MouseCursor::NoCursor : juce::MouseCursor::NormalCursor);
    setMouseCursor(c);
    if (viz_) viz_->setMouseCursor(c);
  }
}

void MainComponent::resized() { layoutFor(getWidth(), getHeight()); }

void MainComponent::layoutFor(int w, int h) {
  // A03 演示全屏：可视化铺满整窗（覆盖层与 viz 均全屏）
  if (presentation_) {
    vizRect_ = {0, 0, w, h};
    if (viz_) viz_->setBounds(vizRect_);
    if (overlay_) overlay_->setBounds(getLocalBounds());
    return;
  }
  if (engineering_) return; // 工程面板全窗自绘，不依赖 A02 子区域
  // 1280×720 等小窗口：切换紧凑尺寸，保证顶栏（含打开文件/关闭）、左右栏与底部状态条全部可见可点
  compactUi_ = (w < 1400 || h < 860);
  uiTopH_ = compactUi_ ? 54 : 72;
  uiTransportH_ = compactUi_ ? 68 : 92;
  uiStatusH_ = compactUi_ ? 26 : 30;
  uiSideW_ = compactUi_ ? juce::jlimit(220, 248, w / 5) : 272;
  uiCoverSize_ = compactUi_ ? juce::jlimit(150, 176, static_cast<int>(h * 0.27f)) : 232;
  uiLeftPad_ = compactUi_ ? 14 : 20;

  topBar_ = {0, 0, w, uiTopH_};
  statusBar_ = {0, h - uiStatusH_, w, uiStatusH_};
  transport_ = {0, h - uiStatusH_ - uiTransportH_, w, uiTransportH_};
  const int bodyTop = uiTopH_;
  const int bodyH = h - uiTopH_ - uiTransportH_ - uiStatusH_;
  leftBar_ = {0, bodyTop, uiSideW_, bodyH};
  rightBar_ = {w - uiSideW_, bodyTop, uiSideW_, bodyH};
  center_ = {uiSideW_, bodyTop, w - 2 * uiSideW_, bodyH};

  logoRect_ = {compactUi_ ? 16 : 24, (uiTopH_ - 32) / 2, 186, 32};
  openFileRect_ = {logoRect_.getRight() + (compactUi_ ? 4 : 6), (uiTopH_ - 32) / 2, 108, 32};
  // 顶栏右侧：关闭（显式按钮） / 全屏 / 播放方式 ⚙ / 视图切换
  topCloseRect_ = {w - 16 - 64, (uiTopH_ - 32) / 2, 64, 32};
  topFullRect_ = {topCloseRect_.getX() - 8 - 32, 0, 32, uiTopH_};
  gearRect_ = {topFullRect_.getX() - 2 - 32, 0, 32, uiTopH_}; // A04 播放方式入口（顶栏 ⚙）
  const int toggleW = compactUi_ ? 176 : 196;
  const int toggleH = compactUi_ ? 26 : 28;
  vizToggleRect_ = {gearRect_.getX() - 10 - toggleW, (uiTopH_ - toggleH) / 2, toggleW, toggleH};
  // M20：前墙视频开关（位于视图切换左侧）；默认开启，关闭后前墙回到原 FRONT 字样样式
  const int vw = compactUi_ ? 104 : 116;
  videoWallRect_ = {vizToggleRect_.getX() - 8 - vw, (uiTopH_ - toggleH) / 2, vw, toggleH};
  // 中区可视化区域：底部留 40px 给提示文字（GL 子组件不盖住它）
  vizRect_ = center_.withTrimmedBottom(40);
  if (viz_) viz_->setBounds(vizRect_);
  // 欢迎页：拖放区 600×190 居中偏下；按钮 140×38
  const int dzW = juce::jmin(600, w - 40), dzH = compactUi_ ? 180 : 190;
  const int dzY = compactUi_ ? std::max(static_cast<int>(h * 0.40f), 250) : static_cast<int>(h * 0.44f);
  dropZone_ = {(w - dzW) / 2, dzY, dzW, dzH};
  chooseBtn_ = {w / 2 - 70, dropZone_.getBottom() - 56, 140, 38};
  // A01 最近播放三卡（286×116，与设计稿一致；按实际条数居中）
  for (auto& rr : recentRects_) rr = {};
  const int recentCount = static_cast<int>(std::min<size_t>(recent_.size(), 3));
  if (recentCount > 0) {
    constexpr int cardW = 286, cardH = 116, gap = 20;
    const int total = recentCount * cardW + (recentCount - 1) * gap;
    const int x0 = (w - total) / 2;
    const int bottomReserve = compactUi_ ? 58 : 76;
    const int y = juce::jmax(dropZone_.getBottom() + 12,
                             juce::jmin(dropZone_.getBottom() + (compactUi_ ? 24 : 34), h - cardH - bottomReserve));
    for (int i = 0; i < recentCount; ++i) recentRects_[static_cast<size_t>(i)] = {x0 + i * (cardW + gap), y, cardW, cardH};
  }
  // 控制条：播放键居中偏左；进度条贯穿；右侧时间/静音/音量滑杆/百分比/分隔线/全屏
  const int playSize = compactUi_ ? 44 : 52;
  const int ty = transport_.getY() + (uiTransportH_ - playSize) / 2;
  playBtn_ = {leftBar_.getRight() + (compactUi_ ? 22 : 28), ty, playSize, playSize};
  ctrlFullRect_ = {w - 46, transport_.getY(), 30, uiTransportH_};
  const int dividerX = ctrlFullRect_.getX() - 8;
  ctrlVolumePercentRect_ = {dividerX - 10 - 48, transport_.getY(), 48, uiTransportH_};
  const int volW = compactUi_ ? 110 : 120;
  ctrlVolumeRect_ = {ctrlVolumePercentRect_.getX() - 8 - volW, transport_.getY() + uiTransportH_ / 2 - 2, volW, 4};
  ctrlMuteRect_ = {ctrlVolumeRect_.getX() - 6 - 34, transport_.getY(), 34, uiTransportH_};
  const int progX = playBtn_.getRight() + (compactUi_ ? 98 : 110);
  const int progressWidth = juce::jmax(120, ctrlMuteRect_.getX() - 78 - progX);
  progressRect_ = {progX, transport_.getY() + uiTransportH_ / 2 - 3, progressWidth, 6};
  backRect_ = {0, 0, 220, uiTopH_};
  // A05 入口：左栏底部固定按钮「声音从哪里出来」
  const int roomBtnH = compactUi_ ? 36 : 40;
  roomBtnRect_ = {leftBar_.getX() + uiLeftPad_, leftBar_.getBottom() - (compactUi_ ? 44 : 58),
                  leftBar_.getWidth() - 2 * uiLeftPad_, roomBtnH};
  // M11 崩溃恢复：欢迎页右上角「继续上次播放」入口（仅存在有效 recovery.json 时显示）
  const int resumeW = std::min(452, w - 100 - 260);
  resumeRect_ = {w - 88 - resumeW, (uiTopH_ - 44) / 2, resumeW, 44};
  licenseLinkRect_ = {w - 136, h - (compactUi_ ? 42 : 48), 112, 24};
  const int lcw = std::min(900, w - 60), lch = std::min(680, h - 60);
  licenseCloseRect_ = {(w + lcw) / 2 - 172, (h + lch) / 2 - 70, 132, 42};
}

void MainComponent::mouseDown(const juce::MouseEvent& e) {
  if (presentation_) return; // 演示模式无控件（ESC / F 退出，Space 播放暂停）
  focusIdx_ = -1;            // 鼠标操作后收起键盘焦点环，下一次 Tab 重新从首个控件开始
  const auto p = e.getPosition();
  if (licenseDlg_) {
    const int cw = std::min(900, getWidth() - 60), ch = std::min(680, getHeight() - 60);
    const int cx = (getWidth() - cw) / 2, cy = (getHeight() - ch) / 2;
    if (licenseCloseRect_.expanded(6).contains(p) || !juce::Rectangle<int>(cx, cy, cw, ch).contains(p))
      closeLicenseDialog();
    return;
  }
  if (onboardDlg_) { handleOnboardClick(p); return; }
  if (markerDlg_) { handleMarkerDialogClick(p); return; }
  if (engineDlg_) { handleEngineDialogClick(p); return; }
  if (roomDlg_) { handleRoomDialogClick(p); return; }
  if (engineering_) { handleEngineeringClick(p); return; }
  // 顶栏显式「关闭」与播放页「打开文件」：两个主视图都直接可点
  if (topCloseRect_.expanded(4).contains(p)) {
    if (auto* app = juce::JUCEApplication::getInstance()) app->systemRequestedQuit();
    return;
  }
  if (view_ == View::Player && openFileRect_.expanded(4).contains(p)) {
    openChooser();
    return;
  }
  if (view_ == View::Player) {
    if (ctrlMuteRect_.expanded(4).contains(p)) { togglePlayerMute(true); return; }
    if (ctrlVolumeRect_.expanded(6, 16).contains(p)) {
      draggingVolume_ = true;
      applyVolumeFromSliderX(p.x);
      return;
    }
    draggingVolume_ = false;
  }
  if (view_ == View::Welcome) {
    if (licenseLinkRect_.expanded(4).contains(p)) { openLicenseDialog(); return; }
    if (recoveryPosSec_ > 0.0 && recoveryPath_.isNotEmpty() && resumeRect_.expanded(4).contains(p)) {
      resumeLastPlayback();
      return;
    }
    if (chooseBtn_.contains(p) || dropZone_.contains(p)) { openChooser(); return; }
    const int n = static_cast<int>(std::min<size_t>(recent_.size(), 3));
    for (int i = 0; i < n; ++i) {
      if (!recentRects_[static_cast<size_t>(i)].contains(p)) continue;
      const auto& e = recent_[static_cast<size_t>(i)];
      juce::File f(e.path);
      if (f.existsAsFile()) {
        loadFile(f);
      } else {
        recent_.erase(recent_.begin() + i);
        saveRecent();
        errorText_ = U8("找不到该文件，已从最近列表移除");
        layoutFor(getWidth(), getHeight());
        repaint();
      }
      return;
    }
    return;
  }
  if (playBtn_.expanded(8).contains(p)) {
    engine_.togglePlay();
  } else if (progressRect_.expanded(0, 12).contains(p)) {
    const float f = static_cast<float>(p.x - progressRect_.getX()) / static_cast<float>(juce::jmax(1, progressRect_.getWidth()));
    engine_.seekFraction(f);
  } else if (logoRect_.expanded(8).contains(p)) {
    goWelcome();
  } else if (videoWallRect_.expanded(4).contains(p)) {
    toggleVideoWall();
  } else if (vizToggleRect_.expanded(4).contains(p)) {
    toggleVizMode();
  } else if (gearRect_.expanded(2).contains(p)) {
    openEngineDialog();
  } else if (roomBtnRect_.expanded(3).contains(p)) {
    openRoomDialog();
  } else if (topFullRect_.expanded(4).contains(p) || ctrlFullRect_.expanded(4).contains(p)) {
    enterPresentation();
  }
}

void MainComponent::mouseDrag(const juce::MouseEvent& e) {
  if (!draggingVolume_) return;
  if (!e.mods.isLeftButtonDown()) { // 仅按住鼠标左键拖动才改音量，忽略非按压鼠标移动
    draggingVolume_ = false;
    return;
  }
  if (!presentation_ && view_ == View::Player && !roomDlg_ && !engineDlg_ && !onboardDlg_) {
    applyVolumeFromSliderX(e.getPosition().x);
  }
}

void MainComponent::mouseUp(const juce::MouseEvent&) {
  if (!draggingVolume_) return;
  draggingVolume_ = false;
  saveSettings();
  appendLog(U8("播放"), U8("音量 ") + juce::String(lp::ui::volumePercent(volume_)) + U8("%") +
                             (muted_ ? U8("（静音）") : juce::String()));
  showPlayerToast(volumeStatusText());
}

bool MainComponent::isVolumeSliderFocused() {
  auto targets = collectFocusTargets();
  if (focusIdx_ < 0 || focusIdx_ >= static_cast<int>(targets.size())) return false;
  return targets[static_cast<size_t>(focusIdx_)].rect == ctrlVolumeRect_.expanded(0, 10);
}

juce::String MainComponent::volumeStatusText() const {
  if (muted_) return U8("已静音");
  return U8("音量 ") + juce::String(lp::ui::volumePercent(volume_)) + "%";
}

void MainComponent::setPlayerVolume(float volume, bool unmuteIfRaised, bool persist) {
  const float nv = lp::ui::clampVolume(volume);
  const bool wasMuted = muted_;
  if (unmuteIfRaised && nv > 0.0f && muted_) muted_ = false;
  if (std::abs(nv - volume_) < 1e-6f && muted_ == wasMuted) {
    if (persist) saveSettings();
    return;
  }
  volume_ = nv;
  engine_.setVolume(volume_);
  engine_.setMuted(muted_);
  if (persist) {
    saveSettings();
    appendLog(U8("播放"), volumeStatusText());
  }
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
  repaint();
}

void MainComponent::adjustPlayerVolume(float delta) {
  const float next = lp::ui::stepVolume(volume_, delta);
  const bool wasMuted = muted_;
  if (std::abs(next - volume_) < 1e-6f && !(delta > 0.0f && wasMuted)) return;
  volume_ = next;
  if (delta > 0.0f && muted_) muted_ = false; // 调高音量时自然取消静音
  engine_.setVolume(volume_);
  engine_.setMuted(muted_);
  saveSettings();
  appendLog(U8("播放"), volumeStatusText());
  showPlayerToast(volumeStatusText());
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
  repaint();
}

void MainComponent::togglePlayerMute(bool persist) {
  muted_ = !muted_;
  engine_.setMuted(muted_);
  if (persist) {
    saveSettings();
    appendLog(U8("播放"), muted_ ? U8("已静音") : U8("已取消静音"));
  }
  showPlayerToast(muted_ ? U8("已静音") : U8("已取消静音"));
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
  repaint();
}

void MainComponent::applyVolumeFromSliderX(int x) {
  const float trackW = static_cast<float>(juce::jmax(1, ctrlVolumeRect_.getWidth()));
  const float offset = static_cast<float>(x - ctrlVolumeRect_.getX());
  setPlayerVolume(lp::ui::sliderOffsetToVolume(offset, trackW), true, false);
}

void MainComponent::seekBy(double deltaSec) {
  if (durSec_ <= 0.0) return;
  const double target = juce::jlimit(0.0, durSec_, posSec_ + deltaSec);
  posSec_ = target;
  engine_.seekFraction(static_cast<float>(target / durSec_));
  repaint();
}

bool MainComponent::keyPressed(const juce::KeyPress& key) {
  // M8 无障碍：Tab / Shift+Tab 轮转可见焦点环；有焦点时 Enter/Space 激活当前控件
  if (!presentation_ && key == juce::KeyPress::tabKey)
    return moveKeyboardFocus(key.getModifiers().isShiftDown());
  if (!presentation_ && focusIdx_ >= 0 &&
      (key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey)) {
    if (activateFocusedTarget()) return true;
  }
  if (!presentation_ && focusIdx_ >= 0 && key == juce::KeyPress::escapeKey && !onboardDlg_ && !roomDlg_ &&
      !engineDlg_ && !engineering_) {
    focusIdx_ = -1;
    repaint();
    return true;
  }
  if (licenseDlg_) {
    if (key == juce::KeyPress::escapeKey || key == juce::KeyPress::returnKey || key == juce::KeyPress::spaceKey) {
      closeLicenseDialog();
      return true;
    }
    return false;
  }
  // M9 标记对话框（TextEditor 通常消费 Enter/Esc；此处兜底）
  if (markerDlg_) {
    if (key == juce::KeyPress::escapeKey) { closeMarkerDialog(); return true; }
    if (key == juce::KeyPress::returnKey) { confirmMarkerDialog(); return true; }
    return false;
  }
  // M8 首次引导：Esc 跳过；Enter 继续/完成；←/→ 在场景卡间选择或上一步/下一步；Space 开始/停止试音
  if (onboardDlg_) {
    const int kc = key.getKeyCode();
    const int tc = key.getTextCharacter();
    if (outputDeviceMenuOpen_) {
      if (key == juce::KeyPress::escapeKey) { outputDeviceMenuOpen_ = false; repaint(); return true; }
      if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey) {
        focusIdx_ = -1;
        outputDeviceMenuOpen_ = false;
        repaint();
        return true;
      }
      return false; // 焦点激活由顶部通用逻辑处理（菜单项已在焦点列表）
    }
    if (key == juce::KeyPress::escapeKey) { skipOnboarding(); return true; }
    if (onboardStep_ == 0) {
      if (tc >= '1' && tc <= '3') {
        const int idx = tc - '1';
        if (idx != onboardChoice_) {
          stopRoomTone();
          onboardChoice_ = idx;
          roomChoice_ = roomPresetIndex(kOnboardPresets[idx]);
          roomNotice_.clear();
          roomStatus_.clear();
          repaint();
        }
        return true;
      }
      if (kc == juce::KeyPress::leftKey && onboardChoice_ > 0) {
        stopRoomTone();
        --onboardChoice_;
        roomChoice_ = roomPresetIndex(kOnboardPresets[onboardChoice_]);
        roomNotice_.clear();
        roomStatus_.clear();
        repaint();
        return true;
      }
      if (kc == juce::KeyPress::rightKey && onboardChoice_ < kOnboardCount - 1) {
        stopRoomTone();
        ++onboardChoice_;
        roomChoice_ = roomPresetIndex(kOnboardPresets[onboardChoice_]);
        roomNotice_.clear();
        roomStatus_.clear();
        repaint();
        return true;
      }
      if (key == juce::KeyPress::returnKey) { setOnboardStep(1); return true; }
    } else if (onboardStep_ == 1) {
      if (key == juce::KeyPress::spaceKey) {
        if (roomToneRunning_) {
          stopRoomTone();
          roomStatus_ = U8("已停止试音");
          roomNotice_.clear();
          repaint();
        } else {
          startRoomToneQueue(true);
        }
        return true;
      }
      if (kc == juce::KeyPress::leftKey) { setOnboardStep(0); return true; }
      if (key == juce::KeyPress::returnKey || kc == juce::KeyPress::rightKey) { setOnboardStep(2); return true; }
    } else {
      if (tc >= '1' && tc <= '3') {
        onboardEngineChoice_ = tc - '1';
        repaint();
        return true;
      }
      if (kc == juce::KeyPress::leftKey) { setOnboardStep(1); return true; }
      if (key == juce::KeyPress::returnKey) { finishOnboarding(); return true; }
    }
    return true;
  }
  // 工程模式切换：PRD §7.9 Cmd+Shift+E（macOS）/ Ctrl+Shift+E（Windows 开发环境）
  const bool cmdShiftE = (key.getModifiers().isCommandDown() || key.getModifiers().isCtrlDown()) &&
                         key.getModifiers().isShiftDown() &&
                         (key.getTextCharacter() == 'e' || key.getTextCharacter() == 'E');
  if (engineDlg_) {
    if (key == juce::KeyPress::escapeKey) { closeEngineDialog(); return true; }
    return false;
  }
  if (roomDlg_) {
    if (inputDeviceMenuOpen_) {
      if (key == juce::KeyPress::escapeKey) { inputDeviceMenuOpen_ = false; repaint(); return true; }
      if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey) {
        focusIdx_ = -1;
        inputDeviceMenuOpen_ = false;
        repaint();
        return true;
      }
      return false; // 焦点激活由顶部通用逻辑处理（菜单项已在焦点列表）
    }
    if (outputDeviceMenuOpen_) {
      if (key == juce::KeyPress::escapeKey) { outputDeviceMenuOpen_ = false; repaint(); return true; }
      return false; // 焦点激活由顶部通用逻辑处理（菜单项已在焦点列表）
    }
    if (key == juce::KeyPress::escapeKey) { closeRoomDialog(); return true; }
    return false;
  }
  if (engineering_) {
    // 隐藏调试快捷键：Ctrl/Cmd+Alt+Shift+D 导出解析/解码/渲染诊断日志（无可见按钮）
    const auto mods = key.getModifiers();
    const int kc = key.getKeyCode();
    const int tc = key.getTextCharacter();
    const bool diagKey = (mods.isCommandDown() || mods.isCtrlDown()) && mods.isAltDown() && mods.isShiftDown() &&
                         (kc == 'd' || kc == 'D' || tc == 'd' || tc == 'D');
    if (diagKey) { exportDiagnosticReport(); return true; }
    const bool zipKey = (mods.isCommandDown() || mods.isCtrlDown()) && mods.isAltDown() && mods.isShiftDown() &&
                        (kc == 'z' || kc == 'Z' || tc == 'z' || tc == 'Z');
    if (zipKey) { exportDiagnosticZip(); return true; }
    // 隐藏诊断页内同样接受单键 Z（几乎隐藏、无可见按钮；方便自动化与无障碍设备触发）
    if (kc == 'z' || kc == 'Z' || tc == 'z' || tc == 'Z') { exportDiagnosticZip(); return true; }
    if (cmdShiftE || key == juce::KeyPress::escapeKey) {
      if (key == juce::KeyPress::escapeKey && engPage_ == 1) { engPage_ = 0; repaint(); return true; }
      exitEngineering();
      return true;
    }
    if (key == juce::KeyPress::spaceKey) { engine_.togglePlay(); return true; }
    if (key.getTextCharacter() == 'm' || key.getTextCharacter() == 'M') {
      engPage_ = engPage_ == 0 ? 1 : 0;
      engToast_.clear();
      repaint();
      return true;
    }
    return false;
  }
  if (presentation_) {
    // A03：ESC / F 退出，Space 播放暂停，←/→ ±5 s，V 切换视图（不出现控件）
    if (key == juce::KeyPress::escapeKey || key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F') {
      exitPresentation();
      return true;
    }
    if (key == juce::KeyPress::spaceKey || key == juce::KeyPress::returnKey) {
      engine_.togglePlay();
      return true;
    }
    if (key.getKeyCode() == juce::KeyPress::leftKey) { seekBy(-5.0); return true; }
    if (key.getKeyCode() == juce::KeyPress::rightKey) { seekBy(5.0); return true; }
    if (key.getTextCharacter() == 'v' || key.getTextCharacter() == 'V') { toggleVizMode(); return true; }
    return false;
  }
  // M9 工程文件快捷键：Ctrl/Cmd+S 保存工程，Ctrl/Cmd+Shift+S 另存为，Ctrl/Cmd+O 打开音频或工程
  {
    const auto mods = key.getModifiers();
    const bool cmdOrCtrl = mods.isCommandDown() || mods.isCtrlDown();
    const int kc = key.getKeyCode();
    const int tc = key.getTextCharacter();
    if (cmdOrCtrl && !mods.isAltDown()) {
      if (kc == 's' || kc == 'S' || tc == 's' || tc == 'S') {
        saveProject(mods.isShiftDown());
        return true;
      }
      if (kc == 'o' || kc == 'O' || tc == 'o' || tc == 'O') {
        openChooser();
        return true;
      }
    }
  }
  if (view_ == View::Welcome &&
      recoveryPosSec_ > 0.0 && recoveryPath_.isNotEmpty() &&
      (key.getTextCharacter() == 'r' || key.getTextCharacter() == 'R' ||
       key.getKeyCode() == 'r' || key.getKeyCode() == 'R')) {
    resumeLastPlayback();
    return true;
  }
  if (key == juce::KeyPress::returnKey) {
    if (view_ == View::Welcome) {
      // 无文件时回车进入 Mock 演示（真实 Session/ISA 指标驱动）
      loadDemo();
    } else {
      engine_.togglePlay();
    }
    return true;
  }
  if (key == juce::KeyPress::spaceKey && view_ == View::Player) {
    engine_.togglePlay();
    return true;
  }
  if (key == juce::KeyPress::escapeKey && view_ == View::Player) {
    goWelcome();
    return true;
  }
  if (view_ == View::Player) {
    if (cmdShiftE) { toggleEngineering(); return true; }
    if (key.getKeyCode() == juce::KeyPress::upKey) { adjustPlayerVolume(0.05f); return true; }
    if (key.getKeyCode() == juce::KeyPress::downKey) { adjustPlayerVolume(-0.05f); return true; }
    if (isVolumeSliderFocused() && key.getKeyCode() == juce::KeyPress::leftKey) { adjustPlayerVolume(-0.05f); return true; }
    if (isVolumeSliderFocused() && key.getKeyCode() == juce::KeyPress::rightKey) { adjustPlayerVolume(0.05f); return true; }
    if (key.getKeyCode() == juce::KeyPress::leftKey) { seekBy(-5.0); return true; }
    if (key.getKeyCode() == juce::KeyPress::rightKey) { seekBy(5.0); return true; }
    if (key.getTextCharacter() == 'v' || key.getTextCharacter() == 'V') { toggleVizMode(); return true; }
    if (key.getTextCharacter() == 'f' || key.getTextCharacter() == 'F') { enterPresentation(); return true; }
    const auto mods = key.getModifiers();
    const int mk = key.getKeyCode();
    if (!mods.isCommandDown() && !mods.isCtrlDown() && !mods.isAltDown() &&
        (mk == 'm' || mk == 'M' || key.getTextCharacter() == 'm' || key.getTextCharacter() == 'M')) {
      openMarkerDialog();
      return true;
    }
  }
  return false;
}

bool MainComponent::isInterestedInFileDrag(const juce::StringArray& files) {
  for (const auto& f : files) {
    const auto ext = juce::File(f).getFileExtension().toLowerCase();
    if (ext == ".mp4" || ext == ".mov" || ext == ".mkv" || ext == ".wav" || ext == ".m4a" || ext == ".mka" ||
        ext == ".lumenproj")
      return true;
  }
  return false;
}
void MainComponent::filesDropped(const juce::StringArray& files, int, int) {
  dragOver_ = false;
  if (files.isEmpty()) return;
  const juce::File f(files[0]);
  if (f.getFileExtension().equalsIgnoreCase(".lumenproj")) loadProjectFile(f);
  else loadFile(f);
}
void MainComponent::fileDragEnter(const juce::StringArray&, int, int) { dragOver_ = true; repaint(); }
void MainComponent::fileDragExit(const juce::StringArray&) { dragOver_ = false; repaint(); }

void MainComponent::goWelcome() {
  focusIdx_ = -1;
  // 若从播放页返回且仍在有效进度内，先落盘一次恢复点，欢迎页可继续上次播放
  if (view_ == View::Player && playing_ && !demo_ && durSec_ > 2.0 && posSec_ > 1.0 && posSec_ < durSec_ - 1.0)
    writeRecovery();
  if (markerDlg_) closeMarkerDialog();
  projectPath_.clear();
  hasProject_ = false;
  project_ = lp::Project{};
  projectMarkers_.clear();
  projectWarning_.clear();
  if (presentation_) exitPresentation();
  if (engineering_) exitEngineering();
  engine_.close();
  if (videoPreview_) {
    const auto vs = videoPreview_->stats();
    if (!vs.empty()) appendLog(U8("视频"), juce::String::fromUTF8(vs.c_str()));
    videoPreview_->stop();
  }
  videoFrame_ = {};
  videoSeq_ = 0;
  view_ = View::Welcome;
  if (viz_) viz_->setVisible(false);
  vizLayoutKey_.clear();
  playing_ = false;
  hasLufs_ = false;
  posSec_ = 0.0;
  durSec_ = 0.0;
  hintText_ = {};
  errorText_ = {};
  stateText_ = "IDLE";
  layoutFor(getWidth(), getHeight());
  repaint();
}

void MainComponent::loadFile(const juce::File& f) {
  focusIdx_ = -1;
  errorText_ = {};
  // 直接打开媒体文件：退出此前工程上下文（由 loadProjectFile 在加载后恢复工程字段）
  projectPath_.clear();
  hasProject_ = false;
  project_ = lp::Project{};
  projectMarkers_.clear();
  projectWarning_.clear();
  std::string err;
  if (!engine_.openFile(f.getFullPathName().toStdString(), &err)) {
    errorText_ = U8("无法打开：") + juce::String::fromUTF8(err.c_str());
    appendLog(U8("媒体"), U8("打开失败：") + f.getFileName() + U8(" · ") + juce::String::fromUTF8(err.c_str()));
    view_ = View::Welcome;
    repaint();
    return;
  }
  appendLog(U8("媒体"), U8("打开：") + f.getFileName());
  view_ = View::Player;
  trackPath_ = f.getFullPathName();
  posSec_ = 0.0;
  hasLufs_ = false;
  lastRecoveryWriteMs_ = 0;
  const PlayerSnapshot snap = engine_.snapshot();
  rememberRecentFile(f, snap);
  if (videoPreview_) {
    videoFrame_ = {};
    videoSeq_ = 0;
    if (videoPreview_) {
      const auto vs = videoPreview_->stats();
      if (!vs.empty()) appendLog(U8("视频"), juce::String::fromUTF8(vs.c_str()));
    }
    if (snap.hasVideo) videoPreview_->start(f.getFullPathName().toStdString(), 480, 270, 24);
    else videoPreview_->stop();
  }
  syncVizLayout();
  if (viz_) viz_->setVisible(volumeViz_);
  engine_.play();
  repaint();
}

void MainComponent::loadDemo() {
  focusIdx_ = -1;
  errorText_ = {};
  projectPath_.clear();
  hasProject_ = false;
  project_ = lp::Project{};
  projectMarkers_.clear();
  projectWarning_.clear();
  std::string err;
  if (!engine_.openDemo(&err)) {
    errorText_ = U8("演示启动失败：") + juce::String::fromUTF8(err.c_str());
    repaint();
    return;
  }
  view_ = View::Player;
  trackPath_.clear();
  posSec_ = 0.0;
  hasLufs_ = false;
  lastRecoveryWriteMs_ = 0;
  if (videoPreview_) videoPreview_->stop();
  videoFrame_ = {};
  videoSeq_ = 0;
  syncVizLayout();
  if (viz_) viz_->setVisible(volumeViz_);
  engine_.play();
  repaint();
}

// ---------------- M9 工程文件（.lumenproj）与标记 ----------------
bool MainComponent::loadProjectFile(const juce::File& projectFile) {
  focusIdx_ = -1;
  errorText_.clear();
  std::string err;
  lp::Project p;
  if (!lp::loadProjectFile(projectFile.getFullPathName().toStdString(), p, &err)) {
    errorText_ = U8("无法打开工程：") + juce::String::fromUTF8(err.c_str());
    view_ = View::Welcome;
    layoutFor(getWidth(), getHeight());
    repaint();
    return false;
  }
  juce::String mp = juce::String::fromUTF8(p.mediaPath.c_str());
  juce::File media(mp);
  if (mp.isNotEmpty() && !juce::File::isAbsolutePath(mp))
    media = projectFile.getParentDirectory().getChildFile(mp);
  if (!media.existsAsFile()) {
    errorText_ = U8("无法打开工程：引用的媒体文件不存在（") + media.getFullPathName() + U8("）");
    view_ = View::Welcome;
    layoutFor(getWidth(), getHeight());
    repaint();
    return false;
  }
  p.mediaPath = media.getFullPathName().toStdString();
  std::string actualHash;
  const lp::ProjectMediaState mediaState = lp::checkProjectMedia(p, &actualHash);

  // 工程保存的引擎偏好与目标布局在打开媒体前生效（loadFile 会按目标布局重建会话）
  ic::EnginePreference pref = ic::EnginePreference::Auto;
  if (p.engineMode == "immersive") pref = ic::EnginePreference::Immersive;
  else if (p.engineMode == "system") pref = ic::EnginePreference::System;
  engine_.setEnginePreference(pref);
  juce::String layoutWarning;
  if (!p.targetLayoutPreset.empty()) {
    if (ic::makeBuiltinLayout(p.targetLayoutPreset).channelCount() > 0) {
      engine_.setTargetLayout(p.targetLayoutPreset);
      roomChoice_ = roomPresetIndex(p.targetLayoutPreset);
    } else {
      layoutWarning = U8("工程布局预设无效（") + juce::String::fromUTF8(p.targetLayoutPreset.c_str()) + U8("），已沿用当前布局");
    }
  }
  loadFile(media);
  const bool opened = view_ == View::Player && errorText_.trim().isEmpty();
  if (!opened) return false;

  // loadFile 会清空工程上下文；工程字段在媒体成功打开后恢复
  project_ = p;
  hasProject_ = true;
  projectPath_ = projectFile.getFullPathName();
  projectMarkers_ = p.markers;
  // M17：工程内保存的声学回环校准结果优先于全局设置恢复（旧工程缺省 -1 时保持当前设置）
  if (p.loopbackDelayMs >= 0.0 && p.loopbackCorrelation > 0.0 && !p.loopbackInput.empty()) {
    savedLoopbackDelayMs_ = p.loopbackDelayMs;
    savedLoopbackCorr_ = p.loopbackCorrelation;
    savedLoopbackInput_ = juce::String::fromUTF8(p.loopbackInput.c_str());
    roomCalibDelayMs_ = p.loopbackDelayMs;
    roomCalibCorr_ = p.loopbackCorrelation;
    roomCalibError_.clear();
  }
  projectWarning_.clear();
  if (mediaState == lp::ProjectMediaState::Changed)
    projectWarning_ = U8("工程提示：文件已变更，映射可能失效（hash 不一致）");
  else if (mediaState == lp::ProjectMediaState::Missing)
    projectWarning_ = U8("工程提示：媒体文件缺失");
  if (layoutWarning.isNotEmpty())
    projectWarning_ = projectWarning_.isEmpty() ? layoutWarning : projectWarning_ + U8("；") + layoutWarning;

  saveSettings();
  const int nMarkers = static_cast<int>(projectMarkers_.size());
  playerToast_ = U8("已打开工程：") + projectFile.getFileName();
  if (nMarkers > 0) playerToast_ += U8(" · ") + juce::String(nMarkers) + U8(" 个标记");
  if (mediaState == lp::ProjectMediaState::Changed) playerToast_ += U8(" · 文件已变更");
  playerToastUntilMs_ = juce::Time::getMillisecondCounter() + 4200;
  repaint();
  return true;
}

void MainComponent::saveProject(bool saveAs) {
  const PlayerSnapshot s = engine_.snapshot();
  if (!s.hasSession || s.demo || s.mediaPath.empty()) {
    showPlayerToast(U8("请先打开一个媒体文件（演示模式没有媒体文件，不能保存工程）"));
    return;
  }
  if (!saveAs && projectPath_.isNotEmpty()) {
    saveProjectToFile(juce::File(projectPath_));
    return;
  }
  juce::File initial;
  if (projectPath_.isNotEmpty()) {
    initial = juce::File(projectPath_);
  } else {
    const juce::File media(juce::String::fromUTF8(s.mediaPath.c_str()));
    juce::String stem = media.getFileNameWithoutExtension();
    if (stem.isEmpty()) stem = "Luminous Project";
    initial = media.getParentDirectory().getChildFile(stem + ".lumenproj");
  }
  juce::Component::SafePointer<MainComponent> safe(this);
  chooser_ = std::make_unique<juce::FileChooser>(U8("保存工程（.lumenproj）"), initial, "*.lumenproj");
  chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                        [safe](const juce::FileChooser& fc) {
                          if (!safe) return;
                          juce::File f = fc.getResult();
                          if (f.getFullPathName().isEmpty()) return;
                          if (!f.getFileExtension().equalsIgnoreCase(".lumenproj")) f = f.withFileExtension(".lumenproj");
                          safe->saveProjectToFile(f);
                        });
}

bool MainComponent::saveProjectToFile(const juce::File& projectFile) {
  const PlayerSnapshot s = engine_.snapshot();
  if (!s.hasSession || s.demo || s.mediaPath.empty()) {
    showPlayerToast(U8("请先打开一个媒体文件（演示模式没有媒体文件，不能保存工程）"));
    return false;
  }
  lp::Project p = hasProject_ ? project_ : lp::Project{};
  p.schema = lp::kProjectSchema;
  const juce::File media(juce::String::fromUTF8(s.mediaPath.c_str()));
  if (p.name.empty()) p.name = media.getFileNameWithoutExtension().toStdString();
  p.mediaPath = s.mediaPath;
  uint64_t hash = 0;
  std::string hashErr;
  if (lp::xxh64File(p.mediaPath, hash, &hashErr)) p.mediaHash = lp::formatXxh64(hash);
  else p.mediaHash.clear();
  p.mediaDurationSec = s.durationSec > 0.1 ? s.durationSec : durSec_;
  p.engineMode = s.enginePref == ic::EnginePreference::Immersive
                     ? "immersive"
                     : (s.enginePref == ic::EnginePreference::System ? "system" : "auto");
  p.engineResolved = s.engine == "-" ? std::string() : s.engine;
  p.targetLayoutPreset = !s.targetLayout.empty() ? s.targetLayout : engine_.targetLayoutPreset();
  p.speakers.clear();
  if (const ic::LayoutTarget lay = ic::makeBuiltinLayout(p.targetLayoutPreset); !lay.empty()) {
    for (const auto& sp : lay.speakers)
      p.speakers.push_back({sp.name, static_cast<double>(sp.azimuthDeg), static_cast<double>(sp.elevationDeg)});
  }
  p.deviceUid = s.deviceUid;
  p.deviceName = s.deviceName;
  p.deviceChannels = s.deviceChannels;
  p.deviceSampleRate = s.deviceSampleRate;
  // channelMap：render = 渲染通道 → ISA 索引；isa = ISA 通道 → 设备通道索引；device = 设备通道序号
  p.mapRender = s.renderToIsa;
  p.mapIsa = s.isaToDevice;
  p.mapDevice.clear();
  for (int i = 0; i < s.deviceChannels; ++i) p.mapDevice.push_back(i);
  p.markers = projectMarkers_;
  std::sort(p.markers.begin(), p.markers.end(),
            [](const lp::ProjectMarker& a, const lp::ProjectMarker& b) { return a.t < b.t; });
  p.engineBLatencyMs = s.latencyFrames * 1000.0 / (s.deviceSampleRate > 0 ? s.deviceSampleRate : 48000);
  p.loopbackDelayMs = savedLoopbackDelayMs_;
  p.loopbackCorrelation = savedLoopbackCorr_;
  p.loopbackInput = savedLoopbackInput_.toStdString();

  std::string err;
  if (!lp::saveProjectFile(projectFile.getFullPathName().toStdString(), p, &err)) {
    showPlayerToast(U8("保存工程失败：") + juce::String::fromUTF8(err.c_str()));
    return false;
  }
  project_ = p;
  hasProject_ = true;
  projectPath_ = projectFile.getFullPathName();
  projectWarning_.clear();
  const int n = static_cast<int>(p.markers.size());
  playerToast_ = U8("已保存工程：") + projectFile.getFileName();
  if (n > 0) playerToast_ += U8(" · ") + juce::String(n) + U8(" 个标记");
  playerToastUntilMs_ = juce::Time::getMillisecondCounter() + 3200;
  repaint();
  return true;
}

void MainComponent::openMarkerDialog() {
  if (view_ != View::Player || presentation_ || engineering_ || markerDlg_ || roomDlg_ || engineDlg_ || onboardDlg_)
    return;
  focusIdx_ = -1;
  markerTimeSec_ = posSec_;
  markerDlg_ = true;
  // GL 体积渲染是原生子 HWND，会盖住自绘对话框与输入框 → 打开时隐藏，关闭时恢复
  if (viz_) viz_->setVisible(false);
  const float sx = static_cast<float>(getWidth()) / 1440.0f;
  const float sy = static_cast<float>(getHeight()) / 900.0f;
  markerEditRect_ = juce::Rectangle<float>(480.0f * sx, 408.0f * sy, 480.0f * sx, 44.0f * sy).toNearestInt();
  markerEditor_.setBounds(markerEditRect_);
  markerEditor_.setText(U8("标记 ") + fmtTime(markerTimeSec_), false);
  markerEditor_.selectAll();
  markerEditor_.setVisible(true);
  markerEditor_.grabKeyboardFocus();
  repaint();
}

void MainComponent::closeMarkerDialog() {
  if (!markerDlg_) return;
  markerDlg_ = false;
  markerEditor_.setVisible(false);
  if (viz_) {
    const bool showViz = view_ == View::Player && volumeViz_ && !presentation_ && !engineering_;
    viz_->setVisible(showViz);
    if (showViz) viz_->repaint();
  }
  grabKeyboardFocus();
  repaint();
}

void MainComponent::confirmMarkerDialog() {
  if (!markerDlg_) return;
  juce::String note = markerEditor_.getText().trim();
  if (note.isEmpty()) note = U8("标记 ") + fmtTime(markerTimeSec_);
  projectMarkers_.push_back({markerTimeSec_, note.toStdString()});
  std::sort(projectMarkers_.begin(), projectMarkers_.end(),
            [](const lp::ProjectMarker& a, const lp::ProjectMarker& b) { return a.t < b.t; });
  const double t = markerTimeSec_;
  closeMarkerDialog();
  bool saved = false;
  if (projectPath_.isNotEmpty()) saved = saveProjectToFile(juce::File(projectPath_));
  if (saved) {
    playerToast_ = U8("已添加标记并保存工程：") + fmtTime(t);
    playerToastUntilMs_ = juce::Time::getMillisecondCounter() + 3200;
    repaint();
  } else if (projectPath_.isEmpty()) {
    showPlayerToast(U8("已添加标记 ") + fmtTime(t) + U8(" · 按 Ctrl/Cmd+S 保存工程"));
  }
}

void MainComponent::handleMarkerDialogClick(juce::Point<int> p) {
  if (markerOkRect_.contains(p)) { confirmMarkerDialog(); return; }
  if (markerCancelRect_.contains(p)) { closeMarkerDialog(); return; }
}

void MainComponent::paintMarkerDialog(juce::Graphics& g) {
  // 基准 1440×900 坐标系，居中 560×300 对话框（与 A04/A05 同一套暖黑金对话框样式）
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  const float sx = w / 1440.0f, sy = h / 900.0f;
  const float fs = juce::jmin(sx, sy);
  auto R = [=](float x, float y, float ww, float hh) { return juce::Rectangle<float>(x * sx, y * sy, ww * sx, hh * sy); };
  g.setColour(hex(0x000000, 0.55f));
  g.fillRect(getLocalBounds());
  const float dx = (1440.0f - 560.0f) * 0.5f, dy = (900.0f - 300.0f) * 0.5f;
  auto C = [=](float x, float y, float ww, float hh) { return R(dx + x, dy + y, ww, hh); };
  fillPanel(g, C(0, 0, 560, 300), 16.0f * fs, 0.96f);

  g.setColour(textPrimary);
  g.setFont(serif(fs * 24.0f, 0.08f));
  g.drawText(U8("添加标记"), C(40, 30, 300, 36), juce::Justification::centredLeft, false);
  g.setColour(gold2);
  g.setFont(mono(fs * 15.0f, 0.04f));
  g.drawText(fmtTime(markerTimeSec_), C(360, 32, 160, 32), juce::Justification::centredRight, false);
  g.setColour(textMuted);
  g.setFont(sans(fs * 13.5f, 0.02f));
  g.drawText(U8("给这一刻写个备注，例如：左前上方对象漂移异常。标记随工程文件保存。"), C(40, 76, 480, 24),
             juce::Justification::centredLeft, false);
  g.setColour(hairline);
  g.fillRect(C(40, 104, 480, 1));

  markerEditRect_ = C(40, 108, 480, 44).toNearestInt();
  if (markerEditor_.getBounds() != markerEditRect_) markerEditor_.setBounds(markerEditRect_);

  g.setColour(textMuted);
  g.setFont(sans(fs * 12.0f, 0.02f));
  g.drawText(U8("Enter 保存 · Esc 取消 · 输入框支持中文输入法"), C(40, 160, 480, 22), juce::Justification::centredLeft, false);

  const juce::Rectangle<float> cancel = C(272, 222, 96, 38);
  const juce::Rectangle<float> ok = C(380, 222, 140, 38);
  g.setColour(hex(0x151110));
  g.fillRoundedRectangle(cancel, 8.0f * fs);
  g.setColour(hairline);
  g.drawRoundedRectangle(cancel.reduced(0.5f), 8.0f * fs, 1.0f);
  g.setColour(textSecondary);
  g.setFont(sans(fs * 15.0f, 0.04f));
  g.drawText(U8("取消"), cancel, juce::Justification::centred, false);

  juce::ColourGradient okFill(gold2.withAlpha(0.92f), ok.getX(), ok.getY(), hex(0xB8862E), ok.getX(), ok.getBottom(), false);
  g.setGradientFill(okFill);
  g.fillRoundedRectangle(ok, 8.0f * fs);
  g.setColour(hex(0x120E0B));
  g.setFont(sans(fs * 15.0f, 0.04f));
  g.drawText(U8("保存标记"), ok, juce::Justification::centred, false);

  markerCancelRect_ = cancel.toNearestInt();
  markerOkRect_ = ok.toNearestInt();
}

juce::File MainComponent::recentStoreFile() const {
  return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
      .getChildFile("LuminousPlayer")
      .getChildFile("recent.json");
}

void MainComponent::loadRecent() {
  recent_.clear();
  const auto file = recentStoreFile();
  if (!file.existsAsFile()) return;
  const juce::var root = juce::JSON::parse(file);
  const juce::Array<juce::var>* arr = root.getArray();
  if (!arr) return;
  for (const auto& item : *arr) {
    if (auto* o = item.getDynamicObject()) {
      RecentEntry e;
      e.path = o->getProperty("path").toString();
      e.name = o->getProperty("name").toString();
      e.meta = o->getProperty("meta").toString();
      e.durationSec = static_cast<double>(o->getProperty("durationSec"));
      e.lastOpenedMs = static_cast<juce::int64>(o->getProperty("lastOpenedMs"));
      if (e.path.isEmpty() || !juce::File(e.path).existsAsFile()) continue;
      if (e.name.isEmpty()) e.name = juce::File(e.path).getFileNameWithoutExtension();
      if (e.name.isEmpty()) e.name = juce::File(e.path).getFileName();
      if (e.meta.isEmpty()) e.meta = U8("多声道");
      recent_.push_back(std::move(e));
    }
  }
  std::sort(recent_.begin(), recent_.end(), [](const RecentEntry& a, const RecentEntry& b) {
    return a.lastOpenedMs > b.lastOpenedMs;
  });
  if (recent_.size() > 3) recent_.resize(3);
}

void MainComponent::saveRecent() const {
  juce::Array<juce::var> arr;
  for (const auto& e : recent_) {
    auto* o = new juce::DynamicObject();
    o->setProperty("path", e.path);
    o->setProperty("name", e.name);
    o->setProperty("meta", e.meta);
    o->setProperty("durationSec", e.durationSec);
    o->setProperty("lastOpenedMs", static_cast<juce::int64>(e.lastOpenedMs));
    arr.add(juce::var(o));
  }
  const auto file = recentStoreFile();
  const auto dir = file.getParentDirectory();
  if (!dir.exists()) dir.createDirectory();
  file.replaceWithText(juce::JSON::toString(juce::var(arr), false));
}

void MainComponent::rememberRecentFile(const juce::File& f, const PlayerSnapshot& s) {
  RecentEntry e;
  e.path = f.getFullPathName();
  e.name = f.getFileNameWithoutExtension();
  if (e.name.isEmpty()) e.name = f.getFileName();
  std::string lay = s.renderLayout.empty() ? s.targetLayout : s.renderLayout;
  lay = lay.empty() ? std::string("多声道") : lay;
  lay = viewLayoutName(lay).toStdString();
  juce::String kind = U8("多声道");
  if (lay.rfind("7.1.4", 0) == 0 || lay.rfind("5.1.4", 0) == 0) kind = U8("空间音频");
  else if (lay.rfind("2.0", 0) == 0 || lay.rfind("1.0", 0) == 0) kind = U8("立体声");
  else if (lay.rfind("5.1", 0) == 0 || lay.rfind("7.1", 0) == 0) kind = U8("多声道");
  e.meta = juce::String::fromUTF8(lay.c_str()) + U8(" · ") + kind;
  e.durationSec = s.durationSec;
  e.lastOpenedMs = juce::Time::currentTimeMillis();
  recent_.erase(std::remove_if(recent_.begin(), recent_.end(),
                              [&e](const RecentEntry& x) { return x.path == e.path; }),
                recent_.end());
  recent_.insert(recent_.begin(), std::move(e));
  if (recent_.size() > 3) recent_.resize(3);
  saveRecent();
}

void MainComponent::saveSettings() const {
  auto* o = new juce::DynamicObject();
  const auto pref = engine_.enginePreference();
  const char* mode = pref == ic::EnginePreference::Immersive ? "immersive"
                   : (pref == ic::EnginePreference::System ? "system" : "auto");
  o->setProperty("targetLayout", juce::String(engine_.targetLayoutPreset()));
  o->setProperty("engineMode", juce::String(mode));
  const PlayerSnapshot snap = engine_.snapshot();
  o->setProperty("outputDeviceUid", juce::String::fromUTF8(snap.deviceUid.c_str()));
  o->setProperty("outputDevice", juce::String::fromUTF8(snap.deviceName.c_str()));
  o->setProperty("volume", static_cast<double>(lp::ui::clampVolume(volume_)));
  o->setProperty("muted", muted_);
  o->setProperty("firstRunDone", firstRunDone_);
  // M21 可视化风格偏好（LP_VIZ_STYLE 环境覆盖只影响本次启动，不污染已保存的偏好）
  o->setProperty("vizStyle", vizStyleEnvOverride_ ? savedVizStyle_ : vizStyle_);
  // M16 A05 回环校准结果（仅成功结果持久化；未校准不写或保持缺省）
  o->setProperty("loopbackDelayMs", savedLoopbackDelayMs_);
  o->setProperty("loopbackCorrelation", savedLoopbackCorr_);
  o->setProperty("loopbackInput", savedLoopbackInput_);
  const auto file = settingsStoreFile();
  const auto dir = file.getParentDirectory();
  if (!dir.exists()) dir.createDirectory();
  file.replaceWithText(juce::JSON::toString(juce::var(o), false));
}

void MainComponent::loadSettings() {
  const auto file = settingsStoreFile();
  if (!file.existsAsFile()) return;
  const juce::var root = juce::JSON::parse(file);
  auto* o = root.getDynamicObject();
  if (!o) return;
  const juce::String preset = o->getProperty("targetLayout").toString();
  bool valid = false;
  for (int i = 0; i < kRoomPresetCount; ++i) if (preset == kRoomPresets[i]) valid = true;
  if (valid) engine_.setTargetLayout(preset.toStdString(), nullptr);
  const juce::String em = o->getProperty("engineMode").toString();
  if (em == "immersive") engine_.setEnginePreference(ic::EnginePreference::Immersive);
  else if (em == "system") engine_.setEnginePreference(ic::EnginePreference::System);
  else if (em == "auto") engine_.setEnginePreference(ic::EnginePreference::Auto);
  // M13 输出设备偏好：设备存在则恢复；缺失/打开失败回退系统默认并留下提示（在 A05 里如实显示）
  const juce::String devUid = o->getProperty("outputDeviceUid").toString();
  if (devUid.isNotEmpty()) {
    const auto devs = engine_.outputDevices(false);
    (void)devs;
    std::string msg;
    if (engine_.setOutputDevice(devUid.toStdString(), &msg)) {
      appendLog(U8("设置"), U8("恢复输出设备：") + juce::String::fromUTF8(engine_.snapshot().deviceName.c_str()));
    } else {
      appendLog(U8("设置"), U8("恢复输出设备失败：") + juce::String::fromUTF8(msg.c_str()));
      startupDeviceNotice_ = U8("上次选择的输出设备不可用，已回退系统默认设备");
    }
    engine_.probeOutputDeviceForSetup();
  }
  // A02 主音量/静音偏好（缺省 100% 单位增益、未静音）
  if (o->hasProperty("volume")) {
    const auto vvar = o->getProperty("volume");
    if (vvar.isDouble() || vvar.isInt() || vvar.isInt64())
      volume_ = lp::ui::clampVolume(static_cast<float>(static_cast<double>(vvar)));
  }
  if (o->hasProperty("muted")) muted_ = static_cast<bool>(o->getProperty("muted"));
  engine_.setVolume(volume_);
  engine_.setMuted(muted_);
  if (o->hasProperty("firstRunDone")) firstRunDone_ = static_cast<bool>(o->getProperty("firstRunDone"));
  // M21 可视化风格偏好（缺省/非法保持体积多球；LP_VIZ_STYLE 显式覆盖时只记录到 savedVizStyle_）
  if (o->hasProperty("vizStyle")) {
    const auto sv = o->getProperty("vizStyle");
    if (sv.isInt() || sv.isInt64() || sv.isDouble()) {
      const int style = static_cast<int>(static_cast<double>(sv));
      if (style >= 0 && style < lp::ui::kVizStyleCount) {
        savedVizStyle_ = style;
        if (!vizStyleEnvOverride_) {
          vizStyle_ = style;
          if (viz_) viz_->setVizStyle(static_cast<luminous::render::VizStyle>(vizStyle_));
        }
      }
    }
  }
  // M16 A05 回环校准历史（缺失/非法视为未校准；加载值用于 A05 面板展示）
  if (o->hasProperty("loopbackDelayMs")) {
    const auto dv = o->getProperty("loopbackDelayMs");
    if (dv.isDouble() || dv.isInt() || dv.isInt64()) {
      const double ms = static_cast<double>(dv);
      if (std::isfinite(ms) && ms >= 0.0 && ms <= 2000.0) savedLoopbackDelayMs_ = ms;
    }
  }
  if (o->hasProperty("loopbackCorrelation")) {
    const auto cv = o->getProperty("loopbackCorrelation");
    if (cv.isDouble() || cv.isInt() || cv.isInt64()) {
      const double c = static_cast<double>(cv);
      if (std::isfinite(c) && c >= 0.0 && c <= 1.0) savedLoopbackCorr_ = c;
    }
  }
  savedLoopbackInput_ = o->getProperty("loopbackInput").toString();
  roomCalibDelayMs_ = savedLoopbackDelayMs_;
  roomCalibCorr_ = savedLoopbackCorr_;
}

juce::File MainComponent::settingsStoreFile() const {
  return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
      .getChildFile("LuminousPlayer")
      .getChildFile("settings.json");
}

// ---------------- M11 崩溃恢复（recovery.json，同 settings.json 目录） ----------------
juce::File MainComponent::recoveryStoreFile() const {
  return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
      .getChildFile("LuminousPlayer")
      .getChildFile("recovery.json");
}

void MainComponent::loadRecovery() {
  recoveryPath_.clear();
  recoveryName_.clear();
  recoveryProjectPath_.clear();
  recoveryPosSec_ = 0.0;
  recoveryDurSec_ = 0.0;
  const auto file = recoveryStoreFile();
  if (!file.existsAsFile()) return;
  const juce::var root = juce::JSON::parse(file);
  auto* o = root.getDynamicObject();
  if (!o) return;
  const juce::String media = o->getProperty("mediaPath").toString();
  const double pos = static_cast<double>(o->getProperty("posSec"));
  const double dur = static_cast<double>(o->getProperty("durationSec"));
  if (media.isEmpty() || !juce::File(media).existsAsFile()) return;
  if (!(pos > 1.0)) return;
  if (dur > 2.0 && pos >= dur - 1.0) return;
  recoveryPath_ = media;
  recoveryPosSec_ = pos;
  recoveryDurSec_ = dur;
  recoveryName_ = o->getProperty("trackName").toString();
  if (recoveryName_.isEmpty()) recoveryName_ = juce::File(media).getFileNameWithoutExtension();
  const juce::String pp = o->getProperty("projectPath").toString();
  if (pp.isNotEmpty() && juce::File(pp).existsAsFile()) recoveryProjectPath_ = pp;
}

void MainComponent::writeRecovery() {
  const PlayerSnapshot s = engine_.snapshot();
  if (!s.hasSession || s.demo || s.durationSec <= 2.0) return;
  if (s.posSec <= 1.0 || s.posSec >= s.durationSec - 1.0) return;
  auto* o = new juce::DynamicObject();
  o->setProperty("mediaPath", trackPath_);
  o->setProperty("posSec", s.posSec);
  o->setProperty("durationSec", s.durationSec);
  o->setProperty("trackName", trackName_);
  o->setProperty("projectPath", projectPath_);
  o->setProperty("savedAt", juce::Time::getCurrentTime().toISO8601(true));
  const auto file = recoveryStoreFile();
  const auto dir = file.getParentDirectory();
  if (!dir.exists()) dir.createDirectory();
  file.replaceWithText(juce::JSON::toString(juce::var(o), false));
  recoveryPath_ = trackPath_;
  recoveryPosSec_ = s.posSec;
  recoveryDurSec_ = s.durationSec;
  recoveryName_ = trackName_.isNotEmpty() ? trackName_ : juce::File(trackPath_).getFileNameWithoutExtension();
  recoveryProjectPath_ = projectPath_;
}

void MainComponent::clearRecoveryFile() {
  const auto file = recoveryStoreFile();
  if (file.existsAsFile()) file.deleteFile();
  recoveryPath_.clear();
  recoveryName_.clear();
  recoveryProjectPath_.clear();
  recoveryPosSec_ = 0.0;
  recoveryDurSec_ = 0.0;
}

void MainComponent::resumeLastPlayback() {
  if (recoveryPath_.isEmpty() || recoveryPosSec_ <= 0.0) return;
  const juce::File media(recoveryPath_);
  if (!media.existsAsFile()) {
    clearRecoveryFile();
    errorText_ = U8("上次播放的文件已不存在，已清除恢复记录");
    layoutFor(getWidth(), getHeight());
    repaint();
    return;
  }
  const double targetPos = recoveryPosSec_;
  const double savedDur = recoveryDurSec_;
  bool loaded = false;
  if (recoveryProjectPath_.isNotEmpty()) {
    const juce::File pf(recoveryProjectPath_);
    if (pf.existsAsFile()) loaded = loadProjectFile(pf);
  }
  if (!loaded) {
    loadFile(media);
    loaded = view_ == View::Player;
  }
  if (!loaded) { repaint(); return; }
  const double dur = durSec_ > 0.1 ? durSec_ : savedDur;
  if (dur > 0.1) {
    const double ratio = juce::jlimit(0.0, 1.0, targetPos / dur);
    engine_.seekFraction(static_cast<float>(ratio));
    posSec_ = targetPos;
  }
  clearRecoveryFile();
  appendLog(U8("恢复"), U8("从上次位置继续：") + fmtTime(targetPos));
  showPlayerToast(U8("已从上次位置继续：") + fmtTime(targetPos));
}

void MainComponent::syncVizLayout() {
  if (!viz_) return;
  const auto layout = engine_.vizLayout();
  if (!layout.empty()) {
    viz_->setLayout(layout);
    vizLayoutKey_ = juce::String(layout.name());
  }
}

void MainComponent::toggleVizMode() {
  if (!volumeViz_) {
    // 从 --classic 对照回到 GL 默认多球；之后 V 键/按钮在 4 种 GL 风格间循环
    volumeViz_ = true;
    vizStyle_ = 0;
  } else {
    vizStyle_ = lp::ui::nextVizStyle(vizStyle_);  // 体积多球 → 声波池 → 金丝声弦 → 声幕极光 → 体积多球
  }
  const juce::String label = volumeViz_ ? vizStyleLabel(vizStyle_) : U8("经典金球·对照");
  if (viz_) {
    if (volumeViz_) syncVizLayout();
    viz_->setVizStyle(static_cast<luminous::render::VizStyle>(vizStyle_));
    viz_->setVisible(volumeViz_ && view_ == View::Player);
  }
  saveSettings();  // 记住用户选择（LP_VIZ_STYLE 覆盖启动时由 saveSettings 保护，不写当前环境值）
  updatePresentationOverlayMode();
  appendLog(U8("视图"), U8("可视化：") + label);
  showPlayerToast(U8("视图：") + label);
  repaint();
}

void MainComponent::toggleVideoWall() {
  videoWall_ = !videoWall_;
  if (viz_) viz_->setVideoWallEnabled(videoWall_);
  appendLog(U8("视图"), videoWall_ ? U8("前墙视频：开") : U8("前墙视频：关"));
  showPlayerToast(videoWall_ ? U8("前墙视频：开") : U8("前墙视频：关"));
  repaint();
}

// 根据当前（演示模式 × 可视化类型）选择覆盖层承载方式：
//   体积渲染 → 纹理合成进 GL 帧（原生 GL 子窗口会遮挡普通组件）
//   经典金球 → PresentationOverlay 透明子组件（由 JUCE 窗口统一绘制）
void MainComponent::updatePresentationOverlayMode() {
  const bool glOverlay = presentation_ && volumeViz_;
  glOverlayActive_.store(glOverlay, std::memory_order_relaxed);
  if (viz_) viz_->setOverlayEnabled(glOverlay);
  if (overlay_) {
    overlay_->setVisible(presentation_ && !volumeViz_);
    if (presentation_ && !volumeViz_) overlay_->toFront(false);
  }
  if (viz_) viz_->invalidateOverlay();
}

// ---------------- A03 演示全屏（PRD §6.9 大屏模式 + §7.5/§7.8） ----------------
// 画板 A03_Presentation（2560×1440）：仅可视化 + 左上巨型时间码 / 标题 + 右上布局标识，
// 无任何控件；3 s 无鼠标移动隐藏光标；ESC / F 退出；Space 播放暂停；←/→ ±5 s。
void MainComponent::enterPresentation() {
  if (view_ != View::Player || presentation_) return;
  focusIdx_ = -1;
  presentation_ = true;
  publishPresentationModel();
  lastMouseActivityMs_ = juce::Time::getMillisecondCounterHiRes();
  lastMouseScreenPos_ = juce::Desktop::getInstance().getMainMouseSource().getScreenPosition();
  cursorHidden_ = false;
  if (viz_) viz_->setVisible(volumeViz_);
  updatePresentationOverlayMode();
  layoutFor(getWidth(), getHeight());
  if (auto* dw = findParentComponentOfClass<juce::DocumentWindow>()) dw->setFullScreen(true);
  grabKeyboardFocus();
  repaint();
}

void MainComponent::exitPresentation() {
  if (!presentation_) return;
  focusIdx_ = -1;
  presentation_ = false;
  if (cursorHidden_) {
    cursorHidden_ = false;
    setMouseCursor(juce::MouseCursor::NormalCursor);
    if (viz_) viz_->setMouseCursor(juce::MouseCursor::NormalCursor);
  }
  updatePresentationOverlayMode();
  if (auto* dw = findParentComponentOfClass<juce::DocumentWindow>()) dw->setFullScreen(false);
  layoutFor(getWidth(), getHeight());
  if (viz_) viz_->setVisible(volumeViz_ && view_ == View::Player);
  grabKeyboardFocus();
  repaint();
}

void MainComponent::togglePresentation() {
  if (presentation_) exitPresentation();
  else enterPresentation();
}

void MainComponent::paintPresentationBackground(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  g.fillAll(hex(0x050403));
  juce::ColourGradient grad(hex(0xB4703C, 0.10f), w * 0.5f, h * 0.50f, hex(0x050403, 1.0f), w * 0.5f,
                            h * 0.50f + juce::jmax(w, h) * 0.62f, true);
  grad.addColour(0.55, hex(0x1A130D, 0.5f));
  g.setGradientFill(grad);
  g.fillRect(getLocalBounds());
}

void MainComponent::paintPresentationOverlay(juce::Graphics& g) {
  paintPresentationOverlayTo(g, static_cast<float>(getWidth()), static_cast<float>(getHeight()));
}

void MainComponent::paintPresentationOverlayTo(juce::Graphics& g, float w, float h) {
  PresentationModel m;
  {
    const juce::ScopedLock l(presentationModelLock_);
    m = presentationModel_;
  }
  const float s = h / 1440.0f; // 以 A03 画板 2560×1440 为基准等比缩放
  const float padX = 96.0f * s;

  // M21：极光等满墙亮画面下，顶部文字需要轻量暗角衬底（顶部渐变压暗，不影响房间主体）
  {
    const float scrimH = juce::jlimit(0.0f, h, 420.0f * s);
    juce::ColourGradient scrim(juce::Colours::black.withAlpha(0.46f), 0.0f, 0.0f,
                               juce::Colours::transparentBlack, 0.0f, scrimH, false);
    g.setGradientFill(scrim);
    g.fillRect(0.0f, 0.0f, w, scrimH);
  }

  auto textAtBaseline = [&g, w, s](const juce::String& text, float x, float baselineY, const juce::Font& font,
                                   juce::Colour colour, bool rightAlign) {
    g.setFont(font);
    const float asc = font.getAscent();
    const float hh = asc + font.getDescent() + 8.0f;
    auto drawPass = [&](float dx, float dy, juce::Colour c) {
      g.setColour(c);
      if (rightAlign)
        g.drawText(text, juce::Rectangle<float>(dx, baselineY - asc + dy, x, hh), juce::Justification::centredRight, false);
      else
        g.drawText(text, juce::Rectangle<float>(x + dx, baselineY - asc + dy, w - x, hh),
                   juce::Justification::centredLeft, false);
    };
    // M21：极光等亮墙场景下浅色文字对比度不足，加一层很轻的暗影保证 A03 叠加层可读
    const float dy = juce::jmax(1.0f, 1.2f * s);
    drawPass(0.0f, dy, juce::Colours::black.withAlpha(0.55f));
    drawPass(0.0f, 0.0f, colour);
  };

  // 左上：巨型时间码 / 总时长 / 标题 / 副题（A03：76 / 18 / 26 / 12 @2560×1440）
  textAtBaseline(fmtTime(m.posSec), padX, 150.0f * s, serif(76.0f * s, 0.03f), textPrimary, false);
  textAtBaseline(U8("／ ") + fmtTime(m.durSec), padX, 196.0f * s, mono(18.0f * s, 0.02f), textMuted, false);
  textAtBaseline(m.trackName, padX, 268.0f * s, serif(26.0f * s, 0.12f), textPrimary, false);
  {
    const juce::String sub = m.trackSub.isNotEmpty() ? m.trackSub : m.layoutText;
    textAtBaseline(sub, padX, 300.0f * s, sans(12.0f * s, 0.18f), textMuted, false);
  }

  // 右上：布局标识 + 渲染方式
  textAtBaseline(m.layoutText, w - padX, 150.0f * s, mono(20.0f * s, 0.10f), gold2, true);
  textAtBaseline(m.engineLabel + U8(" · 已校准"), w - padX, 180.0f * s, sans(11.0f * s, 0.14f), textSecondary, true);

  // 装饰细金线：左下长线 + 两角极细线
  g.setColour(gold3.withAlpha(0.35f));
  g.drawLine(padX, 1240.0f * s, 560.0f * s, 1240.0f * s, 1.0f);
  g.setColour(gold3.withAlpha(0.25f));
  g.drawLine(0.0f, 60.0f * s, 120.0f * s, 60.0f * s, 1.0f);
  g.drawLine(w, h - 60.0f * s, w - 120.0f * s, h - 60.0f * s, 1.0f);
}

void MainComponent::openChooser() {
  chooser_ = std::make_unique<juce::FileChooser>(U8("选择音频文件或工程文件（.lumenproj）"), juce::File{},
                                                 "*.mp4;*.mov;*.mkv;*.wav;*.m4a;*.mka;*.lumenproj");
  chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                        [this](const juce::FileChooser& fc) {
                          const auto f = fc.getResult();
                          if (!f.existsAsFile()) return;
                          if (f.getFileExtension().equalsIgnoreCase(".lumenproj")) loadProjectFile(f);
                          else loadFile(f);
                        });
}

void MainComponent::paint(juce::Graphics& g) {
  if (engineering_) {
    paintEngineering(g);
    paintFocusRing(g);
    return;
  }
  if (presentation_) {
    paintPresentationBackground(g);
    if (!volumeViz_) paintSphere(g, getLocalBounds().toFloat());
    return;
  }
  layoutFor(getWidth(), getHeight());
  juce::ColourGradient bg(bgBase, 0.0f, 0.0f, bgDeep, 0.0f, static_cast<float>(getHeight()), false);
  g.setGradientFill(bg);
  g.fillRect(getLocalBounds());
  if (view_ == View::Welcome) paintWelcome(g);
  else paintPlayer(g);
  if (onboardDlg_) paintOnboardDialog(g);
  else if (markerDlg_) paintMarkerDialog(g);
  else if (engineDlg_) paintEngineDialog(g);
  else if (roomDlg_) paintRoomDialog(g);
  else if (playerToast_.isNotEmpty() &&
           juce::Time::getMillisecondCounter() < playerToastUntilMs_) {
    // PRD 流程 2：Toast「已切换」——顶部居中玻璃提示，2.8 s 自动消失
    const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
    const float tw = juce::jmin(480.0f, w - 40.0f), th = 52.0f;
    juce::Rectangle<float> r((w - tw) * 0.5f, 84.0f, tw, th);
    g.setColour(hex(0x120E0B, 0.94f));
    g.fillRoundedRectangle(r, 12.0f);
    g.setColour(gold3.withAlpha(0.75f));
    g.drawRoundedRectangle(r.reduced(0.5f), 12.0f, 1.0f);
    g.setColour(gold1);
    g.fillEllipse(r.getX() + 18.0f, r.getCentreY() - 4.0f, 8.0f, 8.0f);
    g.setColour(textPrimary);
    g.setFont(sans(14.0f, 0.03f));
    g.drawText(playerToast_, r.withTrimmedLeft(38.0f).reduced(8.0f, 0.0f), juce::Justification::centredLeft, true);
  }
  if (licenseDlg_) paintLicenseDialog(g);
  paintFocusRing(g);
}

// ---------------- A01 欢迎 / 空状态 ----------------
void MainComponent::paintWelcome(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());

  // 巨型暗球背景（径向渐变叠层，无模糊滤镜）
  {
    const float cx = w * 0.60f, cy = h * 0.44f, rr = h * 0.62f;
    juce::ColourGradient glow(gold3.withAlpha(0.20f), cx, cy, gold3.withAlpha(0.0f), cx, cy + rr, true);
    glow.addColour(0.55, gold4.withAlpha(0.08f));
    g.setColour(hex(0x050403));
    g.setGradientFill(glow);
    g.fillEllipse(cx - rr, cy - rr, rr * 2, rr * 2);
    juce::ColourGradient rim(gold2.withAlpha(0.28f), cx - rr * 0.96f, cy - rr * 0.96f, hex(0x050403, 0.0f), cx, cy, true);
    g.setGradientFill(rim);
    g.fillEllipse(cx - rr, cy - rr, rr * 2, rr * 2);
    g.setColour(gold3.withAlpha(0.22f));
    g.drawEllipse(cx - rr, cy - rr, rr * 2, rr * 2, 1.0f);
    g.setColour(gold4.withAlpha(0.18f));
    g.drawEllipse(cx - rr * 0.72f, cy - rr * 0.72f, rr * 1.44f, rr * 1.44f, 1.0f);
  }

  // 顶部品牌（左上角名称：Luminous Player，金色圆点为品牌标记；小窗口按顶栏高度居中）
  {
    const float topCy = topBar_.getCentreY();
    g.setColour(gold1);
    g.fillEllipse(logoRect_.getX() + 0.5f, topCy - 2.5f, 5.0f, 5.0f);
    g.setFont(sans(16.0f, 0.05f));
    g.drawText("Luminous Player", juce::Rectangle<int>(logoRect_.getX() + 12, static_cast<int>(topCy - 16.0f), 220, 32),
               juce::Justification::centredLeft, false);
  }
  drawTopCloseButton(g, topCloseRect_);

  // 主标题（宋体 42，字距 0.08）
  g.setColour(textPrimary);
  g.setFont(serif(42.0f, 0.08f));
  g.drawText(U8("把声音放进房间"), juce::Rectangle<float>(0, h * 0.24f, w, 64.0f), juce::Justification::centred, false);
  g.setColour(textSecondary);
  g.setFont(sans(15.0f, 0.04f));
  g.drawText(U8("LUMINOUS PLAYER · 为空间音频而生的聆听室"), juce::Rectangle<float>(0, h * 0.24f + 72.0f, w, 26.0f),
             juce::Justification::centred, false);

  // 金框拖放区 600×190
  const auto dz = dropZone_.toFloat();
  {
    juce::ColourGradient panel(hex(0x1A1512, 0.92f), dz.getX(), dz.getY(), hex(0x100D0B, 0.92f), dz.getX(), dz.getBottom(), false);
    g.setGradientFill(panel);
    g.fillRoundedRectangle(dz, 14.0f);
    drawDashedRoundRect(g, dz.reduced(0.5f), 14.0f, (dragOver_ ? gold1 : gold2).withAlpha(dragOver_ ? 0.95f : 0.75f));
    if (dragOver_) {
      g.setColour(gold2.withAlpha(0.10f));
      g.fillRoundedRectangle(dz.reduced(2.0f), 13.0f);
    }
    g.setColour(gold1);
    g.setFont(serif(20.0f, 0.06f));
    g.drawText(U8("拖放音频文件到此处"), dz.withTrimmedTop(22.0f).withHeight(34.0f), juce::Justification::centred, false);
    g.setColour(textMuted);
    g.setFont(sans(11.0f, 0.02f));
    g.drawText(U8("支持 MP4 · MOV · MKV · WAV　EAC3-JOC / TrueHD / AC3 / PCM"),
               dz.withTrimmedTop(58.0f).withHeight(22.0f), juce::Justification::centred, false);

    // 主按钮：金色渐变 + 顶部高光
    const auto b = chooseBtn_.toFloat();
    juce::ColourGradient gold(gold1, b.getX(), b.getY(), gold3, b.getX(), b.getBottom(), false);
    gold.addColour(0.55, gold2);
    g.setGradientFill(gold);
    g.fillRoundedRectangle(b, 8.0f);
    g.setColour(juce::Colours::white.withAlpha(0.28f));
    g.drawLine(b.getX() + 8.0f, b.getY() + 1.0f, b.getRight() - 8.0f, b.getY() + 1.0f, 1.0f);
    g.setColour(hex(0x1A1208));
    g.setFont(sans(15.0f, 0.06f));
    g.drawText(U8("选择文件"), b, juce::Justification::centred, false);
  }

  // 最近播放三卡（A01：286×116，真实持久化记录，点击重新打开）
  const int recentCount = static_cast<int>(std::min<size_t>(recent_.size(), 3));
  for (int i = 0; i < recentCount; ++i) {
    const auto r = recentRects_[static_cast<size_t>(i)].toFloat();
    if (r.isEmpty()) continue;
    juce::ColourGradient cardCol(hex(0x1A1512, 0.92f), r.getX(), r.getY(), hex(0x100D0B, 0.92f), r.getX(), r.getBottom(), false);
    g.setGradientFill(cardCol);
    g.fillRoundedRectangle(r, 14.0f);
    g.setColour(gold3.withAlpha(0.45f));
    g.drawRoundedRectangle(r.reduced(0.5f), 14.0f, 1.0f);
    g.setColour(gold1.withAlpha(0.10f));
    g.drawLine(r.getX() + 14.0f, r.getY() + 1.0f, r.getRight() - 14.0f, r.getY() + 1.0f, 1.0f);
    // 缩略图：64×64 深底 + 金环 + 金点
    const juce::Rectangle<float> th(r.getX() + 16.0f, r.getY() + 16.0f, 64.0f, 64.0f);
    juce::ColourGradient thCol(hex(0x141110), th.getX(), th.getY(), hex(0x070605), th.getX(), th.getBottom(), false);
    g.setGradientFill(thCol);
    g.fillRoundedRectangle(th, 8.0f);
    g.setColour(hairline);
    g.drawRoundedRectangle(th.reduced(0.5f), 8.0f, 1.0f);
    g.setColour(gold3.withAlpha(0.60f));
    g.drawEllipse(th.getCentreX() - 12.0f, th.getCentreY() - 12.0f, 24.0f, 24.0f, 1.0f);
    g.setColour(gold2);
    g.fillEllipse(th.getCentreX() - 3.0f, th.getCentreY() - 3.0f, 6.0f, 6.0f);
    const auto& e = recent_[static_cast<size_t>(i)];
    const float tx = r.getX() + 96.0f;
    const float tw = r.getRight() - tx - 16.0f;
    g.setColour(textPrimary);
    g.setFont(sans(16.0f, 0.02f));
    g.drawText(e.name, juce::Rectangle<float>(tx, r.getY() + 18.0f, tw, 24.0f), juce::Justification::centredLeft, true);
    g.setColour(textMuted);
    g.setFont(sans(13.0f, 0.02f));
    g.drawText(e.meta, juce::Rectangle<float>(tx, r.getY() + 46.0f, tw, 20.0f), juce::Justification::centredLeft, true);
    g.setColour(gold3);
    g.setFont(mono(13.0f, 0.02f));
    g.drawText(fmtTime(e.durationSec), juce::Rectangle<float>(tx, r.getY() + 70.0f, tw, 20.0f),
               juce::Justification::centredLeft, false);
  }

  // M11 崩溃恢复：欢迎页右上角「继续上次播放」条（点击或按 R 续播）
  if (recoveryPosSec_ > 0.0 && recoveryPath_.isNotEmpty()) {
    const auto r = resumeRect_.toFloat();
    juce::ColourGradient rc(hex(0x1A1512, 0.96f), r.getX(), r.getY(), hex(0x100D0B, 0.96f), r.getX(), r.getBottom(), false);
    g.setGradientFill(rc);
    g.fillRoundedRectangle(r, 10.0f);
    g.setColour(gold2.withAlpha(0.85f));
    g.drawRoundedRectangle(r.reduced(0.5f), 10.0f, 1.0f);
    g.setColour(gold1);
    g.fillEllipse(r.getX() + 14.0f, r.getCentreY() - 3.0f, 6.0f, 6.0f);
    g.setColour(textPrimary);
    g.setFont(sans(14.0f, 0.02f));
    const juce::String line = U8("继续上次播放  ") + fmtTime(recoveryPosSec_) + U8("  ·  ") + recoveryName_;
    g.drawText(line, r.withTrimmedLeft(28.0f).withTrimmedRight(74.0f), juce::Justification::centredLeft, true);
    g.setColour(gold1);
    g.setFont(sans(13.0f, 0.04f));
    g.drawText(U8("继续 →"), r.withTrimmedRight(14.0f), juce::Justification::centredRight, false);
  }

  // 底部提示（错误放在最近卡下方，避免与最近卡重叠）
  if (errorText_.isNotEmpty() && errorText_.trim().isNotEmpty()) {
    g.setColour(danger);
    g.setFont(sans(13.0f, 0.02f));
    g.drawText(errorText_, juce::Rectangle<float>(20.0f, h - 90.0f, w - 40.0f, 24.0f),
               juce::Justification::centred, true);
  }
  g.setColour(textMuted);
  g.setFont(sans(13.0f, 0.04f));
  g.drawText(U8("按回车进入 Mock 7.1.4 演示 · 设计规范 v1.2 黑金 · 1440×900"), juce::Rectangle<float>(0, h - 46.0f, w, 22.0f),
             juce::Justification::centred, false);
  // M10 开源许可入口（右下角小链接）
  g.setColour(gold3.withAlpha(0.9f));
  g.setFont(sans(13.0f, 0.04f));
  g.drawText(U8("开源许可"), licenseLinkRect_.toFloat(), juce::Justification::centredRight, false);
}

// ---------------- A02 播放中主界面 ----------------
void MainComponent::paintPlayer(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());

  // ---- 顶栏（标准 72 / 紧凑 54）----
  {
    const auto r = topBar_.toFloat();
    const float topCy = topBar_.getCentreY();
    g.setColour(bgDeep.withAlpha(0.85f));
    g.fillRect(r);
    g.setColour(hairline);
    g.drawLine(0.0f, r.getBottom() - 0.5f, w, r.getBottom() - 0.5f, 1.0f);
    g.setColour(gold1);
    g.fillEllipse(logoRect_.getX() + 0.5f, topCy - 2.5f, 5.0f, 5.0f);
    g.setFont(sans(16.0f, 0.05f));
    g.drawText("Luminous Player", juce::Rectangle<int>(logoRect_.getX() + 12, static_cast<int>(topCy - 16.0f), 200, 32),
               juce::Justification::centredLeft, false);
    // 播放页显式「打开文件」入口（不需要先返回欢迎页）
    drawOpenFileButton(g, openFileRect_, compactUi_);
    // 文件名（等宽，位于打开文件按钮与视图开关之间；过长自动省略）
    {
      const float nameL = static_cast<float>(openFileRect_.getRight() + 16);
      const float nameR = static_cast<float>(videoWallRect_.getX() - 12);
      if (nameR - nameL > 120.0f) {
        const auto nameFont = mono(compactUi_ ? 11.5f : 12.5f, 0.05f);
        const juce::Rectangle<float> nameArea(nameL, r.getY(), nameR - nameL, r.getHeight());
        g.setColour(textSecondary);
        g.setFont(nameFont);
        const float tw = juce::GlyphArrangement::getStringWidth(nameFont, trackName_) + 16.0f;
        g.drawFittedText(trackName_, nameArea.toNearestInt(), juce::Justification::centred, 1, 0.85f);
        if (tw + 72.0f < nameArea.getWidth()) {
          g.setColour(gold3.withAlpha(0.7f));
          const float cx = nameArea.getCentreX();
          g.drawLine(nameArea.getX(), topCy, cx - tw * 0.5f - 12.0f, topCy, 1.0f);
          g.drawLine(cx + tw * 0.5f + 12.0f, topCy, nameArea.getRight(), topCy, 1.0f);
        }
      }
    }
    // M20：前墙视频开关
    {
      const auto wr = videoWallRect_.toFloat();
      g.setColour(videoWall_ ? gold3.withAlpha(0.22f) : hairline2);
      g.fillRoundedRectangle(wr, 14.0f);
      g.setColour(videoWall_ ? gold3.withAlpha(0.8f) : hairline);
      g.drawRoundedRectangle(wr.reduced(0.5f), 14.0f, 1.0f);
      g.setColour(videoWall_ ? textGold : textSecondary);
      g.setFont(sans(compactUi_ ? 12.0f : 12.5f, 0.03f));
      g.drawText(videoWall_ ? U8("前墙视频：开") : U8("前墙视频：关"), wr, juce::Justification::centred, false);
    }
    // 视图切换开关：体积渲染（原 Luminous 成型渲染器）⇄ 经典金球（M2 2D 射线）
    {
      const auto vr = vizToggleRect_.toFloat();
      g.setColour(volumeViz_ ? gold3.withAlpha(0.22f) : hairline2);
      g.fillRoundedRectangle(vr, 14.0f);
      g.setColour(volumeViz_ ? gold3.withAlpha(0.8f) : hairline);
      g.drawRoundedRectangle(vr.reduced(0.5f), 14.0f, 1.0f);
      g.setColour(volumeViz_ ? textGold : textSecondary);
      g.setFont(sans(compactUi_ ? 12.0f : 12.5f, 0.03f));
      g.drawText(U8("视图：") + (volumeViz_ ? vizStyleLabel(vizStyle_) : U8("经典金球·对照")) + U8(" ⇄"), vr,
                 juce::Justification::centred, false);
    }
    // 右侧图标：⚙ 播放方式 / ⛶ 演示全屏 / 显式「关闭」
    g.setColour(textMuted);
    g.setFont(sans(18.0f));
    g.drawText(U8("⚙"), gearRect_, juce::Justification::centred, false);
    g.drawText(U8("⛶"), topFullRect_, juce::Justification::centred, false);
    drawTopCloseButton(g, topCloseRect_);
  }

  // ---- 左栏：封面 + 标题 + 4 行元数据 + 徽章 + JOC 状态卡 + A05 入口 ----
  {
    const auto lr = leftBar_.toFloat();
    g.setColour(bgBase.withAlpha(0.55f));
    g.fillRect(lr);
    g.setColour(hairline2);
    g.drawLine(lr.getRight() - 0.5f, lr.getY() + 16.0f, lr.getRight() - 0.5f, lr.getBottom() - 16.0f, 1.0f);
    const float pad = static_cast<float>(uiLeftPad_);
    const float coverSize = static_cast<float>(uiCoverSize_);
    const float coverX = lr.getX() + (lr.getWidth() - coverSize) * 0.5f;
    juce::Rectangle<float> cover(coverX, lr.getY() + (compactUi_ ? 12.0f : 20.0f), coverSize, coverSize);
    {
      if (videoFrame_.isValid()) {
        // M6：有视频轨时左栏封面显示与音频主时钟同步的真实画面（232×232 RGB，按封面尺寸缩放）
        g.saveState();
        juce::Path clip;
        clip.addRoundedRectangle(cover, 14.0f);
        g.reduceClipRegion(clip);
        g.drawImage(videoFrame_, cover, juce::RectanglePlacement::centred, false);
        g.restoreState();
      } else {
        juce::ColourGradient cg(bgElevated, cover.getX(), cover.getY(), bgInset, cover.getRight(), cover.getBottom(), false);
        g.setGradientFill(cg);
        g.fillRoundedRectangle(cover, 14.0f);
        // 封面装饰：同心圆 + 光点（无视频轨时）
        const auto cc = cover.getCentre();
        const float sc = coverSize / 232.0f;
        for (int i = 0; i < 4; ++i) {
          const float rr = (24.0f + static_cast<float>(i) * 22.0f) * sc;
          g.setColour((i % 2 == 0 ? gold3 : gold4).withAlpha(0.55f - 0.1f * static_cast<float>(i)));
          g.drawEllipse(cc.x - rr, cc.y - rr, rr * 2, rr * 2, 1.0f);
        }
        const float dotR = 18.0f * sc;
        juce::ColourGradient dot(gold1, cc.x, cc.y, gold2.withAlpha(0.0f), cc.x + dotR, cc.y, true);
        g.setGradientFill(dot);
        g.fillEllipse(cc.x - dotR, cc.y - dotR, dotR * 2, dotR * 2);
      }
      g.setColour(gold3.withAlpha(0.55f));
      g.drawRoundedRectangle(cover.reduced(0.5f), 14.0f, 1.0f);
    }
    const float metaX = lr.getX() + pad;
    const float metaW = lr.getWidth() - 2.0f * pad;
    float y = cover.getBottom() + (compactUi_ ? 8.0f : 20.0f);
    g.setColour(textPrimary);
    g.setFont(serif(compactUi_ ? 18.0f : 20.0f, 0.03f));
    g.drawText(trackName_, juce::Rectangle<float>(metaX, y, metaW, compactUi_ ? 24.0f : 28.0f),
               juce::Justification::centredLeft, true);
    y += compactUi_ ? 26.0f : 32.0f;
    g.setColour(textSecondary);
    g.setFont(sans(compactUi_ ? 12.5f : 13.0f));
    g.drawText(trackSub_, juce::Rectangle<float>(metaX, y, metaW, compactUi_ ? 16.0f : 20.0f),
               juce::Justification::centredLeft, true);
    y += compactUi_ ? 20.0f : 34.0f;
    const juce::String keys[4] = {U8("容器"), U8("音频"), U8("时长"), U8("采样率")};
    const juce::String vals[4] = {containerText_, codecText_, fmtTime(durSec_), sampleRateText_};
    const float rowH = compactUi_ ? 18.5f : 24.0f;
    const float valOff = compactUi_ ? 54.0f : 64.0f;
    for (int i = 0; i < 4; ++i) {
      g.setColour(textMuted);
      g.setFont(sans(compactUi_ ? 11.5f : 12.0f));
      g.drawText(keys[i], juce::Rectangle<float>(metaX, y, valOff, compactUi_ ? 16.0f : 18.0f),
                 juce::Justification::centredLeft, false);
      g.setColour(textPrimary);
      g.setFont(mono(compactUi_ ? 11.5f : 12.0f));
      g.drawText(vals[i], juce::Rectangle<float>(metaX + valOff, y, metaW - valOff, compactUi_ ? 16.0f : 18.0f),
                 juce::Justification::centredLeft, true);
      y += rowH;
    }
    y += compactUi_ ? 4.0f : 10.0f;
    // 空间音频徽章（描边胶囊）
    const juce::String badge = badgeText_;
    const auto bf = sans(compactUi_ ? 11.5f : 12.0f, 0.04f);
    g.setFont(bf);
    const float bw = juce::GlyphArrangement::getStringWidth(bf, badge) + 26.0f;
    juce::Rectangle<float> pill(metaX, y, bw, 22.0f);
    g.setColour(gold2.withAlpha(0.9f));
    g.drawRoundedRectangle(pill.reduced(0.5f), 11.0f, 1.0f);
    g.setColour(textGold);
    g.drawText(badge, pill, juce::Justification::centred, false);
    const float afterBadge = y + 22.0f;

    // M3 JOC 状态卡：按 OpenJOC 实际声像模式如实区分 OAMD 对象渲染 / 兼容渲染 / bed 降级 / 准备中
    if (jocMode_.isNotEmpty()) {
      const bool fallback = (jocMode_ == "bed-fallback");
      const bool failed = (jocMode_ == "openjoc" && jocError_.isNotEmpty());
      const bool preparing = jocPreparing_;
      const bool compat = (jocMode_ == "openjoc" && !failed && !preparing && jocRenderMode_ == "compatibility");
      const bool objects = (jocMode_ == "openjoc" && !failed && !preparing && jocRenderMode_ == "objects");
      const auto accent = fallback ? juce::Colour(0xffE0B050u)
                                   : (failed ? danger : (preparing ? gold2 : (objects ? sage : gold2)));
      const float cardTop = afterBadge + (compactUi_ ? 8.0f : 12.0f);
      const float cardBottom = static_cast<float>(roomBtnRect_.getY()) - 8.0f;
      const float cardH = juce::jmin(compactUi_ ? 124.0f : 152.0f, cardBottom - cardTop);
      if (cardH >= 44.0f) {
        const juce::Rectangle<float> card(metaX, cardTop, metaW, cardH);
        g.setColour(accent.withAlpha(0.10f));
        g.fillRoundedRectangle(card, 10.0f);
        g.setColour(accent.withAlpha(0.70f));
        g.drawRoundedRectangle(card.reduced(0.5f), 10.0f, 1.0f);
        g.setColour(accent);
        g.setFont(sans(compactUi_ ? 12.0f : 13.0f, 0.04f));
        const bool realtime = jocRealtime_;
        const juce::String title =
            fallback ? U8("JOC 对象流 · bed 降级")
                     : (failed ? U8("Atmos JOC · 渲染失败")
                               : (preparing ? U8("Atmos JOC · 整段渲染准备中…")
                                            : (objects ? U8("Atmos JOC · 对象渲染")
                                                       : (realtime ? U8("Atmos JOC · 实时 · 兼容渲染")
                                                                   : (jocRenderMode_ == "compatibility" ? U8("Atmos JOC · 兼容渲染")
                                                                                                        : U8("Atmos JOC · 渲染完成"))))));
        g.drawText(title, card.reduced(12.0f, 7.0f).withHeight(20.0f), juce::Justification::centredLeft, true);
        g.setColour((fallback || compat) ? juce::Colour(0xffE7D3A6u) : textSecondary);
        g.setFont(sans(compactUi_ ? 11.0f : 12.0f));
        juce::String body;
        if (fallback) {
          body = jocMessage_.isNotEmpty()
                     ? jocMessage_
                     : U8("OpenJOC 不可用，当前为 bed 声道床解码；顶部/后环绕可能被混入侧环绕，不代表 Atmos 最终听感");
        } else if (failed) {
          body = jocError_;
        } else if (preparing) {
          body = jocPrepareStatus_.isNotEmpty() ? jocPrepareStatus_ : (U8("OpenJOC 正在渲染 ") + layoutText_ + U8("（首次约 30 秒，之后有缓存）…"));
        } else if (compat) {
          body = (realtime ? U8("OpenJOC C ABI 流式实时解码（打开即播，无预渲染）\n兼容/相位重建渲染 · 输出 ")
                           : U8("OpenJOC 离线兼容渲染器（对象绑定未准入）\n输出 ")) +
                 layoutText_ + U8("；顶部声道有无信号取决于文件内容");
          if (realtime) body += U8("\n兼容重建可能向相邻声道少量串扰（约 1~2.5 dB，非声道映射错误）");
          if (jocSanitized_ && jocSkippedAUs_ > 0)
            body += U8("\n实时跳过 ") + juce::String(jocSkippedAUs_) + U8(" 个异常 OAMD 帧（各约 32 ms）");
        } else if (objects) {
          body = (realtime ? U8("OpenJOC C ABI 流式实时解码\n已按 OAMD 对象坐标渲染到 ") : jocMessage_ + U8("\n已按 OAMD 对象坐标渲染到 ")) +
                 layoutText_ + U8(" 扬声器布局");
          if (jocSanitized_ && jocSkippedAUs_ > 0)
            body += U8("\n已跳过 ") + juce::String(jocSkippedAUs_) + U8(" 个异常 OAMD 帧");
        } else {
          body = U8("OpenJOC 已输出 ") + layoutText_ + U8(" 声道\n渲染模式未记录（旧缓存或摘要缺失）");
        }
        g.drawFittedText(body, card.reduced(12.0f, 6.0f).withTrimmedTop(24.0f).toNearestInt(),
                         juce::Justification::topLeft, 5, 0.88f);
      }
    }

    // A05 入口按钮：声音从哪里出来（设备与房间）
    {
      const auto rb = roomBtnRect_.toFloat();
      juce::ColourGradient grad(hex(0x1D1713), rb.getX(), rb.getY(), hex(0x120F0C), rb.getX(), rb.getBottom(), false);
      g.setGradientFill(grad);
      g.fillRoundedRectangle(rb, 10.0f);
      g.setColour(gold3.withAlpha(0.72f));
      g.drawRoundedRectangle(rb.reduced(0.5f), 10.0f, 1.0f);
      const float icx = rb.getX() + 22.0f, icy = rb.getCentreY();
      g.setColour(gold1);
      juce::Path sp;
      sp.addRectangle(icx - 8.0f, icy - 4.0f, 4.0f, 8.0f);
      sp.addTriangle(icx - 4.0f, icy - 4.0f, icx + 4.0f, icy - 9.0f, icx + 4.0f, icy + 9.0f);
      g.fillPath(sp);
      juce::Path wave1, wave2;
      wave1.addCentredArc(icx + 4.0f, icy, 8.0f, 8.0f, 0.0f, -0.8f, 0.8f, true);
      wave2.addCentredArc(icx + 4.0f, icy, 12.0f, 12.0f, 0.0f, -0.75f, 0.75f, true);
      g.strokePath(wave1, juce::PathStrokeType(1.4f));
      g.strokePath(wave2, juce::PathStrokeType(1.1f));
      g.setColour(textGold);
      g.setFont(sans(compactUi_ ? 13.5f : 14.0f, 0.03f));
      g.drawText(U8("声音从哪里出来"), rb.withTrimmedLeft(42.0f), juce::Justification::centredLeft, false);
    }
  }

  // ---- 中区：可视化 ----
  // 默认：原有 Luminous 体积渲染（OpenGL 子组件覆盖 vizRect_，由独立 GL 线程绘制）；
  // 切到经典金球时回到 2D 射线视图。
  if (!volumeViz_) {
    paintSphere(g, center_.toFloat());
  } else {
    const juce::String hint = playing_ ? (demo_ ? (U8("Mock ") + layoutText_ + U8(" · ") + vizStyleLabel(vizStyle_) + U8(" · 真实分析数据驱动"))
                                                : vizStyleHint(vizStyle_))
                                       : (stateText_ == "ENDED" ? U8("播放完毕 · 按 ▶ 重播")
                                                                : (durSec_ > 0.0 ? U8("已暂停 · 按 ▶ 继续") : U8("已停止")));
    g.setColour(textMuted);
    g.setFont(sans(compactUi_ ? 11.5f : 11.0f, 0.04f));
    g.drawText(hint, juce::Rectangle<float>(static_cast<float>(center_.getX()),
                                            static_cast<float>(center_.getBottom() - 36),
                                            static_cast<float>(center_.getWidth()), 20.0f),
               juce::Justification::centred, false);
  }

  // ---- 右栏：LUFS / 12 通道电平 / 扩散度环 ----
  {
    const auto rr = rightBar_.toFloat();
    g.setColour(bgBase.withAlpha(0.55f));
    g.fillRect(rr);
    g.setColour(hairline2);
    g.drawLine(rr.getX() + 0.5f, rr.getY() + 16.0f, rr.getX() + 0.5f, rr.getBottom() - 16.0f, 1.0f);
    const float pad = compactUi_ ? 16.0f : 24.0f;
    const float x0 = rr.getX() + pad;
    float y = rr.getY() + (compactUi_ ? 10.0f : 20.0f);
    g.setColour(textMuted);
    g.setFont(mono(10.0f, 0.18f));
    g.drawText("LOUDNESS", juce::Rectangle<float>(x0, y, 180.0f, 12.0f), juce::Justification::centredLeft, false);
    y += compactUi_ ? 14.0f : 16.0f;
    g.setColour(textPrimary);
    const float lufsSize = compactUi_ ? 36.0f : 44.0f;
    const float lufsH = compactUi_ ? 40.0f : 52.0f;
    g.setFont(mono(lufsSize, -0.02f));
    char buf[48];
    if (hasLufs_) std::snprintf(buf, sizeof buf, "%.1f", static_cast<double>(lufs_));
    else std::snprintf(buf, sizeof buf, "--");
    g.drawText(buf, juce::Rectangle<float>(x0, y, 140.0f, lufsH), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(mono(9.5f, 0.18f));
    g.drawText("LUFS", juce::Rectangle<float>(x0 + (compactUi_ ? 104.0f : 132.0f), y + lufsH - 17.0f, 60.0f, 14.0f),
               juce::Justification::centredLeft, false);
    y += compactUi_ ? 46.0f : 66.0f;

    g.setColour(textMuted);
    g.setFont(mono(10.0f, 0.18f));
    g.drawText("CHANNELS", juce::Rectangle<float>(x0, y, 180.0f, 12.0f), juce::Justification::centredLeft, false);
    y += compactUi_ ? 14.0f : 20.0f;
    const float rowH = compactUi_ ? 13.5f : 15.5f;
    const float nameW = compactUi_ ? 34.0f : 38.0f;
    const float trackX = x0 + nameW + 4.0f;
    const float trackW = rr.getRight() - pad - trackX;
    for (int i = 0; i < 12; ++i) {
      const float norm = juce::jlimit(0.0f, 1.0f, (rmsDb_[static_cast<size_t>(i)] + 60.0f) / 60.0f);
      const float holdNorm = juce::jlimit(0.0f, 1.0f, (peakHold_[static_cast<size_t>(i)] + 60.0f) / 60.0f);
      g.setColour(textMuted);
      g.setFont(mono(compactUi_ ? 10.5f : 11.0f));
      g.drawText(kChName[i], juce::Rectangle<float>(x0, y, nameW, 12.0f), juce::Justification::centredLeft, false);
      juce::Rectangle<float> track(trackX, y + 4.5f, trackW, 3.0f);
      g.setColour(hairline2);
      g.fillRect(track);
      g.setColour(channelColour(i).withAlpha(0.92f));
      g.fillRect(track.withWidth(track.getWidth() * norm));
      g.setColour(gold1.withAlpha(0.9f));
      g.fillRect(juce::Rectangle<float>(track.getX() + track.getWidth() * holdNorm - 1.0f, y + 2.5f, 2.0f, 6.0f));
      y += rowH;
    }
    y += compactUi_ ? 4.0f : 10.0f;
    g.setColour(textMuted);
    g.setFont(mono(10.0f, 0.18f));
    g.drawText("DIFFUSION", juce::Rectangle<float>(x0, y, 180.0f, 12.0f), juce::Justification::centredLeft, false);
    y += compactUi_ ? 12.0f : 18.0f;
    const float ringR = compactUi_ ? 24.0f : 34.0f;
    const juce::Point<float> rc(x0 + ringR, y + ringR);
    juce::Path ring;
    ring.addCentredArc(rc.x, rc.y, ringR, ringR, 0.0f, -kPi * 0.5f, -kPi * 0.5f + kPi * 2.0f * juce::jlimit(0.0f, 1.0f, diffusion_), true);
    g.setColour(hairline);
    g.drawEllipse(rc.x - ringR, rc.y - ringR, ringR * 2, ringR * 2, 1.0f);
    g.setColour(gold2);
    g.strokePath(ring, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour(textPrimary);
    g.setFont(mono(compactUi_ ? 13.5f : 14.0f));
    std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(diffusion_));
    const float numX = x0 + ringR * 2.0f + 14.0f;
    g.drawText(buf, juce::Rectangle<float>(numX, y + ringR - 15.0f, 90.0f, 18.0f), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(sans(compactUi_ ? 11.0f : 11.5f));
    g.drawText(U8("声场扩散度"), juce::Rectangle<float>(numX, y + ringR + 3.0f, 100.0f, 16.0f), juce::Justification::centredLeft, false);
    y += ringR * 2.0f + (compactUi_ ? 6.0f : 18.0f);

    // M8：可视化文字摘要（PRD §7.9：如「能量集中在左前方，扩散度 0.42」，同时供 VoiceOver 朗读）
    {
      const float cardX = rr.getX() + (compactUi_ ? 12.0f : 16.0f);
      const float cardW = rr.getWidth() - 2.0f * (compactUi_ ? 12.0f : 16.0f);
      const float cardY = y;
      const float cardH = juce::jmin(compactUi_ ? 120.0f : 118.0f, rr.getBottom() - 10.0f - cardY);
      if (cardH >= 56.0f) {
        const juce::Rectangle<float> cr(cardX, cardY, cardW, cardH);
        g.setColour(hex(0x120F0C, 0.88f));
        g.fillRoundedRectangle(cr, 12.0f);
        g.setColour(hairline);
        g.drawRoundedRectangle(cr.reduced(0.5f), 12.0f, 1.0f);
        g.setColour(gold2);
        g.setFont(sans(compactUi_ ? 11.5f : 12.5f, 0.12f));
        g.drawText(U8("声场一句话"), cr.reduced(14.0f, 9.0f).withHeight(18.0f), juce::Justification::centredLeft, false);
        g.setColour(textPrimary);
        g.setFont(sans(compactUi_ ? 14.0f : 15.5f, 0.03f));
        g.drawFittedText(spatialSummary_, cr.reduced(14.0f, 9.0f).withTrimmedTop(26.0f).toNearestInt(),
                         juce::Justification::topLeft, 4, 0.92f);
      }
    }
  }

  // ---- 控制条 ----
  {
    const auto tr = transport_.toFloat();
    g.setColour(bgDeep.withAlpha(0.92f));
    g.fillRect(tr);
    g.setColour(hairline);
    g.drawLine(0.0f, tr.getY() + 0.5f, w, tr.getY() + 0.5f, 1.0f);

    // 播放键：金色径向渐变 + 内阴影环（标准 52 / 紧凑 44）
    const auto pb = playBtn_.toFloat();
    const auto pc = pb.getCentre();
    const float haloR = pb.getWidth() * 0.78f;
    const float sc = pb.getWidth() / 52.0f;
    juce::ColourGradient halo(gold2.withAlpha(0.30f), pc.x, pc.y, gold2.withAlpha(0.0f), pc.x, pc.y + haloR, true);
    g.setGradientFill(halo);
    g.fillEllipse(pc.x - haloR, pc.y - haloR, haloR * 2.0f, haloR * 2.0f);
    juce::ColourGradient pg(gold1, pc.x - 18.0f * sc, pc.y - 20.0f * sc, gold3, pc.x + 18.0f * sc, pc.y + 20.0f * sc, true);
    g.setGradientFill(pg);
    g.fillEllipse(pb);
    g.setColour(gold4.withAlpha(0.9f));
    g.drawEllipse(pb.reduced(0.5f), 1.0f);
    g.setColour(hex(0x1A1208));
    if (playing_) {
      g.fillRect(juce::Rectangle<float>(pc.x - 9.0f * sc, pc.y - 10.0f * sc, 6.0f * sc, 20.0f * sc));
      g.fillRect(juce::Rectangle<float>(pc.x + 3.0f * sc, pc.y - 10.0f * sc, 6.0f * sc, 20.0f * sc));
    } else {
      juce::Path tri;
      tri.addTriangle(pc.x - 7.0f * sc, pc.y - 10.0f * sc, pc.x - 7.0f * sc, pc.y + 10.0f * sc,
                      pc.x + 11.0f * sc, pc.y);
      g.fillPath(tri);
    }

    // 时间码
    const int trH = transport_.getHeight();
    g.setColour(textSecondary);
    g.setFont(mono(compactUi_ ? 12.5f : 13.0f));
    g.drawText(fmtTime(posSec_), juce::Rectangle<int>(playBtn_.getRight() + 18, transport_.getY(), compactUi_ ? 54 : 60, trH),
               juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(mono(compactUi_ ? 11.0f : 10.5f));
    g.drawText(fmtTime(durSec_), juce::Rectangle<int>(progressRect_.getRight() + (compactUi_ ? 12 : 16), transport_.getY(),
                                                     compactUi_ ? 54 : 60, trH),
               juce::Justification::centredLeft, false);

    // 进度条 h3：细金线 + 发光把手
    const auto pr = progressRect_.toFloat();
    const float prog = static_cast<float>(durSec_ > 0 ? posSec_ / durSec_ : 0.0);
    g.setColour(hairline);
    g.fillRoundedRectangle(pr.withHeight(3.0f), 1.5f);
    g.setColour(gold2);
    g.fillRoundedRectangle(pr.withHeight(3.0f).withWidth(pr.getWidth() * prog), 1.5f);
    const float hx = pr.getX() + pr.getWidth() * prog;
    juce::ColourGradient kg(gold1.withAlpha(0.55f), hx, pr.getCentreY(), gold1.withAlpha(0.0f), hx, pr.getCentreY() + 10.0f, true);
    g.setGradientFill(kg);
    g.fillEllipse(hx - 10.0f, pr.getCentreY() - 10.0f, 20.0f, 20.0f);
    g.setColour(gold1);
    g.fillEllipse(hx - 5.0f, pr.getCentreY() - 5.0f, 10.0f, 10.0f);

    // A02 音量 / 静音（矢量喇叭 + 120 px 滑杆 + 百分比 + 静音状态），全部真实控制主输出增益
    {
      const auto c = ctrlMuteRect_.toFloat().getCentre();
      juce::Path sp;
      sp.startNewSubPath(c.x - 10.0f, c.y - 4.0f);
      sp.lineTo(c.x - 5.0f, c.y - 4.0f);
      sp.lineTo(c.x + 1.0f, c.y - 9.0f);
      sp.lineTo(c.x + 1.0f, c.y + 9.0f);
      sp.lineTo(c.x - 5.0f, c.y + 4.0f);
      sp.lineTo(c.x - 10.0f, c.y + 4.0f);
      sp.closeSubPath();
      g.setColour(muted_ ? textMuted : gold2);
      g.fillPath(sp);
      juce::Path marks;
      if (muted_) {
        marks.startNewSubPath(c.x + 5.0f, c.y - 4.0f);
        marks.lineTo(c.x + 12.0f, c.y + 4.0f);
        marks.startNewSubPath(c.x + 12.0f, c.y - 4.0f);
        marks.lineTo(c.x + 5.0f, c.y + 4.0f);
        g.setColour(textMuted);
        g.strokePath(marks, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
      } else {
        for (int k = 0; k < 2; ++k) {
          const float rr = 5.0f + static_cast<float>(k) * 4.0f;
          marks.addCentredArc(c.x + 3.0f, c.y, rr, rr, 0.0f, -0.9f, 0.9f, true);
        }
        g.setColour(gold3.withAlpha(0.9f));
        g.strokePath(marks, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
      }

      const auto vt = ctrlVolumeRect_.toFloat();
      g.setColour(hairline);
      g.fillRoundedRectangle(vt, 2.0f);
      const float vv = lp::ui::clampVolume(volume_);
      const float fillW = vt.getWidth() * vv;
      if (fillW > 0.5f) {
        g.setColour(muted_ ? gold4 : gold2);
        g.fillRoundedRectangle(vt.withWidth(fillW), 2.0f);
      }
      const float hx = vt.getX() + fillW;
      g.setColour(hex(0x0A0806, 0.92f));
      g.fillEllipse(hx - 7.0f, vt.getCentreY() - 7.0f, 14.0f, 14.0f);
      g.setColour(muted_ ? textMuted : gold1);
      g.fillEllipse(hx - 5.0f, vt.getCentreY() - 5.0f, 10.0f, 10.0f);

      if (muted_) {
        g.setColour(gold2);
        g.setFont(sans(11.0f, 0.05f));
        g.drawText(U8("静音"), ctrlVolumePercentRect_, juce::Justification::centred, false);
      } else {
        g.setColour(textSecondary);
        g.setFont(mono(11.0f));
        g.drawText(juce::String(lp::ui::volumePercent(volume_)) + "%", ctrlVolumePercentRect_,
                   juce::Justification::centred, false);
      }

      const float dx = static_cast<float>(ctrlFullRect_.getX() - 8);
      g.setColour(hairline);
      g.drawLine(dx, tr.getCentreY() - 10.0f, dx, tr.getCentreY() + 10.0f, 1.0f);
      g.setColour(textMuted);
      g.setFont(sans(15.0f));
      g.drawText(U8("⛶"), ctrlFullRect_, juce::Justification::centred, false);
    }
  }

  // ---- 状态条 ----
  {
    const auto sr = statusBar_.toFloat();
    g.setColour(bgDeep);
    g.fillRect(sr);
    g.setColour(hairline2);
    g.drawLine(0.0f, sr.getY() + 0.5f, w, sr.getY() + 0.5f, 1.0f);
    const bool hasErr = errorText_.isNotEmpty() && errorText_.trim().isNotEmpty();
    const bool hasProjWarn = !hasErr && projectWarning_.isNotEmpty();
    const bool hasHint = !hasErr && !hasProjWarn && hintText_.isNotEmpty();
    g.setColour(hasErr ? danger : ((hasProjWarn || hasHint) ? gold2 : sage));
    g.fillEllipse(sr.getX() + 18.0f, sr.getCentreY() - 3.0f, 6.0f, 6.0f);
    g.setColour(hasErr ? danger : ((hasProjWarn || hasHint) ? textGold : textSecondary));
    g.setFont(sans(compactUi_ ? 11.5f : 11.5f, 0.02f));
    const float rightW = juce::jmin(440.0f, w * 0.38f);
    const float leftW = juce::jmax(120.0f, w - rightW - 26.0f);
    g.drawText(hasErr ? errorText_ : (hasProjWarn ? projectWarning_ : (hasHint ? hintText_ : statusLeft_)),
               juce::Rectangle<float>(30.0f, sr.getY(), leftW, sr.getHeight()),
               juce::Justification::centredLeft, true);
    g.setColour(textMuted);
    g.setFont(mono(compactUi_ ? 10.0f : 10.5f, 0.02f));
    g.drawText(statusRight_, juce::Rectangle<float>(w - rightW - 12.0f, sr.getY(), rightW, sr.getHeight()),
               juce::Justification::centredRight, true);
  }
}

// ---------------- A07 工程模式 · 分析（PRD §7.5 / §7.9）----------------
// 设计画板 1440×900（build_frames.py::a07）：左「通道电平」300 宽 / 中「通道相关矩阵」604 / 中下「响度与声场」
// + 右栏「检查结果 / 内容信息 / 处理状态」+ 底部状态条。所有数值来自真实 ic::MeterFrame（12 槽位重排）。
namespace {
juce::String fmtDbValue(float v) {
  if (!std::isfinite(v) || v <= -100.0f) return U8("−∞");
  return juce::String(v, 1);
}
juce::String fmtLufsValue(float v, const char* unit) {
  if (!std::isfinite(v) || v <= -100.0f) return U8("—");
  return juce::String(v, 1) + " " + unit;
}
juce::String csvQuoteFrame(const juce::String& s) {
  juce::String t = s;
  t = t.replace("\"", "\"\"");
  return "\"" + t + "\"";
}
float slotRms(const ic::MeterFrame& m, int i) {
  return (i >= 0 && i < static_cast<int>(m.rmsDb.size())) ? m.rmsDb[static_cast<size_t>(i)] : -200.0f;
}
float slotPeak(const ic::MeterFrame& m, int i) {
  return (i >= 0 && i < static_cast<int>(m.peakDb.size())) ? m.peakDb[static_cast<size_t>(i)] : -200.0f;
}
float slotTruePeak(const ic::MeterFrame& m, int i) {
  return (i >= 0 && i < static_cast<int>(m.truePeakDb.size())) ? m.truePeakDb[static_cast<size_t>(i)] : -200.0f;
}
} // namespace

void MainComponent::toggleEngineering() {
  if (engineering_) { exitEngineering(); return; }
  if (view_ != View::Player) return;
  if (presentation_) exitPresentation();
  focusIdx_ = -1;
  engineering_ = true;
  engPage_ = 0;
  engToast_.clear();
  // GL 子窗口是原生子 HWND，会盖住自绘的工程面板 → 必须隐藏
  if (viz_) viz_->setVisible(false);
  if (overlay_) overlay_->setVisible(false);
  grabKeyboardFocus();
  repaint();
}

void MainComponent::exitEngineering() {
  if (!engineering_) return;
  focusIdx_ = -1;
  engineering_ = false;
  engToast_.clear();
  updatePresentationOverlayMode();
  if (viz_) viz_->setVisible(view_ == View::Player && volumeViz_ && !presentation_);
  layoutFor(getWidth(), getHeight());
  repaint();
}

void MainComponent::openEngineDialog() {
  if (view_ != View::Player || presentation_ || engineering_) return;
  focusIdx_ = -1;
  engineChoice_ = engine_.enginePreference();
  engineDlg_ = true;
  // 体积渲染是原生 GL 子 HWND，会盖住父组件自绘的对话框 → 打开时隐藏，关闭时恢复
  if (viz_) viz_->setVisible(false);
  repaint();
}

void MainComponent::closeEngineDialog() {
  if (!engineDlg_) return;
  focusIdx_ = -1;
  engineDlg_ = false;
  if (viz_) {
    const bool showViz = view_ == View::Player && volumeViz_ && !presentation_ && !engineering_;
    viz_->setVisible(showViz);
    if (showViz) viz_->repaint(); // 立即恢复 GL 子窗口画面，避免关闭瞬间闪黑
  }
  repaint();
}

void MainComponent::showPlayerToast(const juce::String& text) {
  playerToast_ = text;
  playerToastUntilMs_ = juce::Time::getMillisecondCounter() + 2800;
  repaint();
}

// ---------------- M10 开源许可页 ----------------
void MainComponent::openLicenseDialog() {
  licenseDlg_ = true;
  focusIdx_ = -1;
  layoutFor(getWidth(), getHeight());
  repaint();
}

void MainComponent::closeLicenseDialog() {
  licenseDlg_ = false;
  focusIdx_ = -1;
  repaint();
}

void MainComponent::paintLicenseDialog(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  g.setColour(hex(0x050403, 0.80f));
  g.fillRect(0.0f, 0.0f, w, h);
  const float cw = juce::jmin(900.0f, w - 60.0f), ch = juce::jmin(680.0f, h - 60.0f);
  const juce::Rectangle<float> card((w - cw) * 0.5f, (h - ch) * 0.5f, cw, ch);
  juce::ColourGradient cg(hex(0x1A1512, 0.98f), card.getX(), card.getY(), hex(0x0C0A08, 0.98f), card.getX(), card.getBottom(), false);
  g.setGradientFill(cg);
  g.fillRoundedRectangle(card, 16.0f);
  g.setColour(gold3.withAlpha(0.85f));
  g.drawRoundedRectangle(card.reduced(0.5f), 16.0f, 1.2f);
  const float x = card.getX() + 40.0f, tw = card.getWidth() - 80.0f;
  g.setColour(textPrimary);
  g.setFont(serif(26.0f, 0.06f));
  g.drawText(U8("开源许可与第三方组件"), juce::Rectangle<float>(x, card.getY() + 26.0f, tw, 38.0f), juce::Justification::centredLeft, false);
  g.setColour(gold3.withAlpha(0.7f));
  g.drawLine(x, card.getY() + 72.0f, card.getRight() - 40.0f, card.getY() + 72.0f, 1.0f);

  struct Row { const char* name; const char* body; };
  static const Row kRows[] = {
      {"JUCE 8", "双许可：AGPLv3 或商业许可（juce.com/legal）；本应用基于 JUCE 8.0.4 构建。"},
      {"Luminous 可视化内核", "来自原 Luminous 项目（commit f69eff1），AGPLv3；已迁入并改造为暖黑金房间/地板/空气。"},
      {"OpenJOC 0.22.1", "Apache License 2.0；作为外部渲染器通过子进程调用，实际渲染模式写入界面与缓存日志。"},
      {"FFmpeg / FFprobe", "GPLv3（本机构建，视构建配置亦可能为 LGPL）；通过外部可执行文件调用，不静态链接 FFmpeg。"},
      {"思源黑体 / 思源宋体", "SIL Open Font License 1.1（Source Han Sans SC / Source Han Serif SC）。"},
      {"JetBrains Mono", "SIL Open Font License 1.1，用于时间码与数值显示。"},
  };
  float y = card.getY() + 88.0f;
  for (const auto& row : kRows) {
    g.setColour(gold1);
    g.setFont(sans(18.0f, 0.03f));
    g.drawText(U8(row.name), juce::Rectangle<float>(x, y, tw, 24.0f), juce::Justification::centredLeft, false);
    g.setColour(textSecondary);
    g.setFont(sans(16.0f, 0.02f));
    g.drawFittedText(U8(row.body), juce::Rectangle<int>(static_cast<int>(x), static_cast<int>(y + 25.0f), static_cast<int>(tw), 44), juce::Justification::topLeft, 2);
    y += 76.0f;
  }
  g.setColour(textMuted);
  g.setFont(sans(15.0f, 0.02f));
  g.drawFittedText(U8("说明：本软件是独立本地空间音频播放器，非 Dolby 认证产品；Dolby Atmos / 杜比全景声为 Dolby Laboratories 商标。完整许可原文与第三方声明见仓库 THIRD_PARTY_NOTICES.md 及 licenses/ 目录。"),
                   juce::Rectangle<int>(static_cast<int>(x), static_cast<int>(y + 2.0f), static_cast<int>(tw), 60), juce::Justification::topLeft, 3);
  const auto br = licenseCloseRect_.toFloat();
  juce::ColourGradient gold(gold1, br.getX(), br.getY(), gold3, br.getX(), br.getBottom(), false);
  g.setGradientFill(gold);
  g.fillRoundedRectangle(br, 8.0f);
  g.setColour(hex(0x1A1208));
  g.setFont(sans(16.0f, 0.05f));
  g.drawText(U8("关闭"), br, juce::Justification::centred, false);
}

void MainComponent::handleEngineDialogClick(juce::Point<int> p) {
  for (int i = 0; i < 3; ++i) {
    if (dlgCardRect_[i].contains(p)) {
      engineChoice_ = static_cast<ic::EnginePreference>(i); // 0 Auto / 1 Immersive / 2 System
      repaint();
      return;
    }
  }
  if (dlgCancelRect_.contains(p)) { closeEngineDialog(); return; }
  if (dlgApplyRect_.contains(p)) {
    const bool ok = engine_.setEnginePreference(engineChoice_);
    const PlayerSnapshot s = engine_.snapshot();
    juce::String msg;
    if (ok) {
      saveSettings();
      appendLog(U8("引擎"), U8("播放方式切换：") + juce::String(s.engine.empty() ? "-" : s.engine));
      msg = U8("已切换播放方式：Engine ") + juce::String(s.engine.empty() ? "-" : s.engine);
      if (!s.engineReason.empty()) msg += U8(" · ") + juce::String::fromUTF8(s.engineReason.c_str());
    } else {
      msg = U8("切换失败：当前没有可切换的会话");
    }
    closeEngineDialog();
    showPlayerToast(msg);
    return;
  }
}

void MainComponent::paintEngineDialog(juce::Graphics& g) {
  // 基准 1440×900 坐标系，居中 720×560 对话框（PRD 画板 A04）
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  const float sx = w / 1440.0f, sy = h / 900.0f;
  const float fs = juce::jmin(sx, sy);
  auto R = [=](float x, float y, float ww, float hh) { return juce::Rectangle<float>(x * sx, y * sy, ww * sx, hh * sy); };

  g.setColour(hex(0x000000, 0.55f));
  g.fillRect(getLocalBounds());

  const float dx = (1440.0f - 720.0f) * 0.5f, dy = (900.0f - 560.0f) * 0.5f;
  auto C = [=](float x, float y, float ww, float hh) { return R(dx + x, dy + y, ww, hh); };
  fillPanel(g, C(0, 0, 720, 560), 16.0f * fs, 0.95f);

  g.setColour(textPrimary);
  g.setFont(serif(fs * 22.0f, 0.10f));
  g.drawText(U8("播放方式"), C(40, 34, 300, 34), juce::Justification::centredLeft, false);
  g.setColour(textMuted);
  g.setFont(sans(fs * 12.0f, 0.04f));
  g.drawText(U8("不确定就选自动，之后可随时改"), C(40, 70, 500, 22), juce::Justification::centredLeft, false);
  g.setColour(hairline);
  g.fillRect(C(40, 100, 640, 1));

  struct Item { const char* title; const char* desc; bool badge; };
  const Item items[3] = {
      {"自动", "让播放器自己判断，通常效果最好", true},
      {"沉浸渲染", "逐只音箱精确还原，画面最准", false},
      {"系统渲染", "交给系统播放，最省事，部分能力受限（Windows 开发版为逻辑切换）", false},
  };
  const float cardY[3] = {112.0f, 226.0f, 340.0f};
  for (int i = 0; i < 3; ++i) {
    const auto rr = C(40, cardY[i], 640, 100);
    const bool sel = static_cast<int>(engineChoice_) == i;
    if (sel) {
      juce::ColourGradient grad(hex(0x241A12), rr.getX(), rr.getY(), hex(0x151110), rr.getX(), rr.getBottom(), false);
      g.setGradientFill(grad);
      g.fillRoundedRectangle(rr, 12.0f * fs);
      juce::ColourGradient border(gold1.withAlpha(0.92f), rr.getX(), rr.getY(), gold3.withAlpha(0.72f),
                                  rr.getX(), rr.getBottom(), false);
      g.setGradientFill(border);
      g.drawRoundedRectangle(rr.reduced(0.5f), 12.0f * fs, 1.5f);
      g.setColour(gold1.withAlpha(0.16f));
      g.fillRect(rr.getX() + 16.0f * sx, rr.getY() + 1.0f, rr.getWidth() - 32.0f * sx, 1.0f);
    } else {
      g.setColour(hex(0x151110));
      g.fillRoundedRectangle(rr, 12.0f * fs);
      g.setColour(hairline);
      g.drawRoundedRectangle(rr.reduced(0.5f), 12.0f * fs, 1.0f);
    }
    const float rcx = dx + 70.0f, rcy = dy + cardY[i] + 50.0f;
    g.setColour(sel ? gold2 : textMuted);
    g.drawEllipse(rcx * sx - 9.0f * fs, rcy * sy - 9.0f * fs, 18.0f * fs, 18.0f * fs, 1.4f * fs);
    if (sel) {
      g.setColour(gold1);
      g.fillEllipse(rcx * sx - 4.0f * fs, rcy * sy - 4.0f * fs, 8.0f * fs, 8.0f * fs);
      g.setColour(gold2.withAlpha(0.25f));
      g.drawEllipse(rcx * sx - 14.0f * fs, rcy * sy - 14.0f * fs, 28.0f * fs, 28.0f * fs, 0.8f * fs);
    }
    g.setColour(textPrimary);
    g.setFont(serif(fs * 16.0f, 0.08f));
    g.drawText(U8(items[i].title), C(96, cardY[i] + 16, 400, 26), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(sans(fs * 12.0f, 0.02f));
    g.drawText(U8(items[i].desc), C(96, cardY[i] + 44, 560, 22), juce::Justification::centredLeft, true);
    if (items[i].badge) {
      const auto br = C(96, cardY[i] + 70, 52, 20);
      g.setColour(hex(0x2A1F14));
      g.fillRoundedRectangle(br, br.getHeight() * 0.5f);
      g.setColour(gold1);
      g.setFont(sans(fs * 10.5f, 0.05f));
      g.drawText(U8("推荐"), br, juce::Justification::centred, false);
    }
    dlgCardRect_[i] = rr.toNearestInt();
  }

  g.setColour(hairline2.withAlpha(0.45f));
  g.fillRect(C(40, 466, 640, 1));

  // 按钮：取消（幽灵）/ 应用（金色主按钮）
  const auto cancel = C(40, 488, 120, 40);
  g.setColour(gold2.withAlpha(0.5f));
  g.drawRoundedRectangle(cancel.reduced(0.5f), 8.0f * fs, 1.0f);
  g.setColour(gold1);
  g.setFont(sans(fs * 12.0f, 0.06f));
  g.drawText(U8("取消"), cancel, juce::Justification::centred, false);
  dlgCancelRect_ = cancel.toNearestInt();

  const auto apply = C(174, 488, 150, 40);
  {
    juce::ColourGradient goldGrad(gold1, apply.getX(), apply.getY(), gold3, apply.getX(), apply.getBottom(), false);
    goldGrad.addColour(0.55, gold2);
    g.setGradientFill(goldGrad);
    g.fillRoundedRectangle(apply, 8.0f * fs);
    g.setColour(hex(0x1A1208));
    g.setFont(sans(fs * 12.0f, 0.07f));
    g.drawText(U8("应用"), apply, juce::Justification::centred, false);
  }
  dlgApplyRect_ = apply.toNearestInt();

  const PlayerSnapshot s = engine_.snapshot();
  const char* choiceName = engineChoice_ == ic::EnginePreference::Auto
                               ? "自动"
                               : (engineChoice_ == ic::EnginePreference::Immersive ? "沉浸渲染" : "系统渲染");
  juce::String foot = U8(choiceName) + U8("  ·  当前文件：") +
                      (containerText_.isNotEmpty() ? containerText_ : juce::String("-")) + U8(" / ") +
                      (codecText_.isNotEmpty() ? codecText_ : juce::String("-"));
  g.setColour(textMuted);
  g.setFont(mono(fs * 10.5f, 0.02f));
  g.drawText(foot, C(330, 498, 350, 22), juce::Justification::centredRight, true);
  if (s.engineReason.size() > 0) {
    g.setColour(textMuted.withAlpha(0.8f));
    g.setFont(sans(fs * 10.5f, 0.02f));
    g.drawText(U8("当前：Engine ") + juce::String(s.engine) + U8(" · ") +
                   juce::String::fromUTF8(s.engineReason.c_str()),
               C(40, 536, 640, 18), juce::Justification::centredLeft, true);
  }
}

// ---------------- M13 输出设备选择（A05 / 首次引导共用） ----------------
void MainComponent::refreshOutputDevices(bool rescan) {
  outputDevices_ = engine_.outputDevices(rescan);
  outputDeviceItemRects_.clear();
  outputDeviceMenuRect_ = {};
}

void MainComponent::chooseOutputDevice(const std::string& uid) {
  outputDeviceMenuOpen_ = false;
  focusIdx_ = -1;
  stopRoomTone();
  std::string msg;
  const bool ok = engine_.setOutputDevice(uid, &msg);
  roomNotice_ = juce::String::fromUTF8(msg.c_str());
  roomStatus_.clear();
  const PlayerSnapshot snap = engine_.snapshot();
  if (ok || snap.deviceUid == uid) {
    saveSettings();
    appendLog(U8("音频设备"), roomNotice_);
  }
  refreshOutputDevices(false);
  refreshRoomSpeakerState();
  if (auto* ah = getAccessibilityHandler()) {
    ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
    juce::AccessibilityHandler::postAnnouncement(roomNotice_, juce::AccessibilityHandler::AnnouncementPriority::medium);
  }
  repaint();
}

bool MainComponent::handleOutputDeviceMenuClick(juce::Point<int> p) {
  for (size_t i = 0; i < outputDeviceItemRects_.size() && i < outputDevices_.size(); ++i) {
    if (!outputDeviceItemRects_[i].contains(p)) continue;
    chooseOutputDevice(outputDevices_[i].uid);
    return true;
  }
  return outputDeviceMenuRect_.contains(p);
}

void MainComponent::paintOutputDeviceMenu(juce::Graphics& g, juce::Rectangle<int> anchor, float fs, float sx, float sy) {
  outputDeviceMenuRect_ = {};
  outputDeviceItemRects_.clear();
  if (!outputDeviceMenuOpen_) return;
  const int W = getWidth(), H = getHeight();
  const int menuW = std::max(anchor.getWidth(), static_cast<int>(std::lround(380.0f * sx)));
  const int rowH = std::max(28, static_cast<int>(std::lround(36.0f * sy)));
  const int pad = std::max(6, static_cast<int>(std::lround(8.0f * sy)));
  const int n = static_cast<int>(outputDevices_.size());
  const int topY = anchor.getBottom() + std::max(4, static_cast<int>(std::lround(6.0f * sy)));
  const int maxRows = std::max(1, (H - topY - 12 - 2 * pad) / rowH);
  const bool overflow = n > maxRows;
  const int shown = std::min(n, std::min(maxRows, 12));
  const int rows = std::max(1, shown + (overflow ? 1 : 0));
  const int menuH = pad * 2 + rows * rowH;
  int menuY = topY;
  if (menuY + menuH > H - 8) menuY = std::max(8, H - 8 - menuH);
  const int menuX = std::clamp(anchor.getRight() - menuW, 8, std::max(8, W - 8 - menuW));
  const juce::Rectangle<int> menu(menuX, menuY, menuW, menuH);
  outputDeviceMenuRect_ = menu;

  g.setColour(hex(0x0E0B09, 0.985f));
  g.fillRoundedRectangle(menu.toFloat(), 12.0f * fs);
  g.setColour(gold3.withAlpha(0.70f));
  g.drawRoundedRectangle(menu.toFloat().reduced(0.5f), 12.0f * fs, 1.0f);

  const PlayerSnapshot snap = engine_.snapshot();
  if (n == 0) {
    g.setColour(textMuted);
    g.setFont(sans(fs * 14.0f, 0.02f));
    g.drawText(U8("未检测到输出设备，请检查系统音频设备后点「刷新」"),
               juce::Rectangle<int>(menuX + pad * 2, menuY + pad, menuW - pad * 4, rowH),
               juce::Justification::centredLeft, true);
    return;
  }
  for (int i = 0; i < shown; ++i) {
    const auto& d = outputDevices_[static_cast<size_t>(i)];
    const juce::Rectangle<int> row(menuX + pad, menuY + pad + i * rowH, menuW - 2 * pad, rowH);
    outputDeviceItemRects_.push_back(row);
    const bool sel = d.isDefault || (!snap.deviceUid.empty() && d.uid == snap.deviceUid);
    if (sel) {
      g.setColour(gold2.withAlpha(0.16f));
      g.fillRoundedRectangle(row.toFloat().reduced(1.0f), 8.0f * fs);
      g.setColour(gold1);
      g.fillEllipse(static_cast<float>(row.getX()) + 10.0f * sx, static_cast<float>(row.getCentreY()) - 3.5f * fs,
                    7.0f * fs, 7.0f * fs);
    }
    const juce::String nm = juce::String::fromUTF8(d.name.c_str());
    const juce::String detail = juce::String(std::max(1, d.maxOutputChannels)) + U8(" ch · ") +
                                juce::String(static_cast<int>(d.nominalSampleRate + 0.5) / 1000) + U8(" kHz");
    const int detailW = static_cast<int>(std::lround(104.0f * sx));
    g.setColour(sel ? textGold : textPrimary);
    g.setFont(sans(fs * 14.5f, 0.02f));
    g.drawFittedText(nm, row.withTrimmedLeft(sel ? 24 : 10).withTrimmedRight(detailW + 8).reduced(0, 1),
                     juce::Justification::centredLeft, 1);
    g.setColour(sel ? textGold.withAlpha(0.9f) : textMuted);
    g.setFont(mono(fs * 12.5f, 0.01f));
    g.drawText(detail, row.withTrimmedRight(10), juce::Justification::centredRight, false);
  }
  if (overflow) {
    const int y = menuY + pad + shown * rowH;
    g.setColour(textMuted);
    g.setFont(sans(fs * 13.0f, 0.02f));
    g.drawText(U8("还有 ") + juce::String(n - shown) + U8(" 台设备未显示"),
               juce::Rectangle<int>(menuX + pad * 2, y, menuW - pad * 4, rowH),
               juce::Justification::centredLeft, false);
  }
}

// ---------------- M16 A05 声学回环延迟校准 ----------------
void MainComponent::refreshInputDevices() {
  inputDevices_ = engine_.inputDevices();
  inputDeviceItemRects_.clear();
  inputDeviceMenuRect_ = {};
  auto contains = [this](const std::string& nm) {
    for (const auto& d : inputDevices_)
      if (d.name == nm) return true;
    return false;
  };
  if (!roomInputName_.empty() && contains(roomInputName_)) return;
  roomInputName_.clear();
  if (savedLoopbackInput_.isNotEmpty() && contains(savedLoopbackInput_.toStdString())) {
    roomInputName_ = savedLoopbackInput_.toStdString();
    return;
  }
  for (const auto& d : inputDevices_) {
    if (d.isDefault) {
      roomInputName_ = d.name;
      return;
    }
  }
  if (!inputDevices_.empty()) roomInputName_ = inputDevices_.front().name;
}

void MainComponent::chooseInputDevice(const std::string& name) {
  inputDeviceMenuOpen_ = false;
  focusIdx_ = -1;
  if (name != roomInputName_) {
    roomInputName_ = name;
    roomCalibError_.clear();
    appendLog(U8("A05"), U8("选择回环输入设备：") + juce::String::fromUTF8(name.c_str()));
  }
  repaint();
}

bool MainComponent::handleInputDeviceMenuClick(juce::Point<int> p) {
  for (size_t i = 0; i < inputDeviceItemRects_.size() && i < inputDevices_.size(); ++i) {
    if (!inputDeviceItemRects_[i].contains(p)) continue;
    chooseInputDevice(inputDevices_[i].name);
    return true;
  }
  return inputDeviceMenuRect_.contains(p);
}

void MainComponent::paintInputDeviceMenu(juce::Graphics& g, float fs, float sx, float sy) {
  inputDeviceMenuRect_ = {};
  inputDeviceItemRects_.clear();
  if (!inputDeviceMenuOpen_) return;
  const int W = getWidth(), H = getHeight();
  const auto anchor = roomInputRect_;
  const int menuW = std::max(anchor.getWidth(), static_cast<int>(std::lround(320.0f * sx)));
  const int rowH = std::max(28, static_cast<int>(std::lround(34.0f * sy)));
  const int pad = std::max(6, static_cast<int>(std::lround(8.0f * sy)));
  const int n = static_cast<int>(inputDevices_.size());
  const int shown = std::min(n, 8);
  const int rows = std::max(1, shown);
  const int menuH = pad * 2 + rows * rowH;
  const int gap = std::max(4, static_cast<int>(std::lround(6.0f * sy)));
  // 面板位于对话框右下，菜单优先向上展开
  int menuY = anchor.getY() - menuH - gap;
  if (menuY < 8) menuY = std::min(std::max(8, anchor.getBottom() + gap), std::max(8, H - 8 - menuH));
  const int menuX = std::clamp(anchor.getRight() - menuW, 8, std::max(8, W - 8 - menuW));
  const juce::Rectangle<int> menu(menuX, menuY, menuW, menuH);
  inputDeviceMenuRect_ = menu;

  g.setColour(hex(0x0E0B09, 0.985f));
  g.fillRoundedRectangle(menu.toFloat(), 12.0f * fs);
  g.setColour(gold3.withAlpha(0.70f));
  g.drawRoundedRectangle(menu.toFloat().reduced(0.5f), 12.0f * fs, 1.0f);
  if (n == 0) {
    g.setColour(textMuted);
    g.setFont(sans(fs * 13.5f, 0.02f));
    g.drawText(U8("未检测到回环输入设备"), juce::Rectangle<int>(menuX + pad * 2, menuY + pad, menuW - pad * 4, rowH),
               juce::Justification::centredLeft, true);
    return;
  }
  for (int i = 0; i < shown; ++i) {
    const auto& d = inputDevices_[static_cast<size_t>(i)];
    const juce::Rectangle<int> row(menuX + pad, menuY + pad + i * rowH, menuW - 2 * pad, rowH);
    inputDeviceItemRects_.push_back(row);
    const bool sel = d.name == roomInputName_;
    if (sel) {
      g.setColour(gold2.withAlpha(0.16f));
      g.fillRoundedRectangle(row.toFloat().reduced(1.0f), 8.0f * fs);
      g.setColour(gold1);
      g.fillEllipse(static_cast<float>(row.getX()) + 10.0f * sx, static_cast<float>(row.getCentreY()) - 3.5f * fs,
                    7.0f * fs, 7.0f * fs);
    }
    const juce::String nm = juce::String::fromUTF8(d.name.c_str());
    const int rightW = d.isDefault ? static_cast<int>(std::lround(76.0f * sx)) : 8;
    g.setColour(sel ? textGold : textPrimary);
    g.setFont(sans(fs * 14.0f, 0.02f));
    g.drawFittedText(nm, row.withTrimmedLeft(sel ? 24 : 10).withTrimmedRight(rightW).reduced(0, 1),
                     juce::Justification::centredLeft, 1);
    if (d.isDefault) {
      g.setColour(sel ? textGold.withAlpha(0.85f) : textMuted);
      g.setFont(sans(fs * 11.5f, 0.02f));
      g.drawText(U8("默认输入"), row.withTrimmedRight(10), juce::Justification::centredRight, false);
    }
  }
}

void MainComponent::startOrCancelLoopbackCalibration() {
  stopRoomTone();
  if (roomCalibWaiting_) {
    engine_.cancelLoopbackCalibration();
    roomCalibWaiting_ = false;
    roomCalibError_.clear();
    roomNotice_ = U8("已取消回环校准");
    appendLog(U8("A05"), roomNotice_);
    repaint();
    return;
  }
  if (roomInputName_.empty()) {
    roomCalibError_ = U8("未检测到可用的回环输入设备");
    repaint();
    return;
  }
  roomCalibError_.clear();
  roomNotice_.clear();
  std::string err;
  if (!engine_.startLoopbackCalibration(roomInputName_, &err)) {
    roomCalibError_ = U8("无法开始：") + juce::String::fromUTF8(err.c_str());
    appendLog(U8("A05"), U8("回环校准启动失败：") + roomCalibError_);
    repaint();
    return;
  }
  roomCalibWaiting_ = true;
  const PlayerSnapshot snap = engine_.snapshot();
  appendLog(U8("A05"), U8("开始声学回环校准：输出 ") + juce::String::fromUTF8(snap.deviceName.c_str()) +
                           U8(" → 输入 ") + juce::String::fromUTF8(roomInputName_.c_str()));
  repaint();
}

void MainComponent::openRoomDialog() {
  if (view_ != View::Player || presentation_ || engineering_ || roomDlg_ || engineDlg_) return;
  focusIdx_ = -1;
  const PlayerSnapshot before = engine_.snapshot();
  if (before.playing) engine_.pause();
  stopRoomTone();
  roomChoice_ = roomPresetIndex(engine_.targetLayoutPreset());
  roomNotice_ = startupDeviceNotice_;
  startupDeviceNotice_.clear();
  roomStatus_.clear();
  outputDeviceMenuOpen_ = false;
  inputDeviceMenuOpen_ = false;
  engine_.resetLoopbackCalibration();
  roomCalibWaiting_ = false;
  roomCalibError_.clear();
  roomCalibDelayMs_ = savedLoopbackDelayMs_;
  roomCalibCorr_ = savedLoopbackCorr_;
  refreshOutputDevices(true);
  refreshInputDevices();
  roomDlg_ = true;
  refreshRoomSpeakerState();
  // GL 子 HWND 会盖住自绘对话框，打开期间隐藏（与 A04 相同处理）
  if (viz_) viz_->setVisible(false);
  repaint();
}

void MainComponent::closeRoomDialog() {
  if (!roomDlg_) return;
  focusIdx_ = -1;
  stopRoomTone();
  if (roomCalibWaiting_) {
    engine_.cancelLoopbackCalibration();
    roomCalibWaiting_ = false;
  }
  engine_.resetLoopbackCalibration();
  roomCalibError_.clear();
  outputDeviceMenuOpen_ = false;
  inputDeviceMenuOpen_ = false;
  roomDlg_ = false;
  syncVizLayout();
  if (viz_) {
    const bool showViz = view_ == View::Player && volumeViz_ && !presentation_ && !engineering_;
    viz_->setVisible(showViz);
    if (showViz) viz_->repaint();
  }
  repaint();
}

void MainComponent::refreshRoomSpeakerState() {
  for (int i = 0; i < 12; ++i) {
    std::string reason;
    roomSlotRoutable_[i] = engine_.canTestSpeakerSlot(i, &reason);
  }
}

void MainComponent::stopRoomTone() {
  engine_.stopSpeakerTone();
  roomToneRunning_ = false;
  roomToneActiveSlot_ = -1;
  roomToneQueue_.clear();
  roomToneQueueIdx_ = 0;
}

bool MainComponent::beginRoomToneSlot(int slot) {
  std::string reason;
  if (!engine_.startSpeakerTone(slot, 1.1, &reason)) {
    roomNotice_ = juce::String::fromUTF8(reason.c_str());
    roomToneRunning_ = false;
    roomToneActiveSlot_ = -1;
    repaint();
    return false;
  }
  roomToneActiveSlot_ = slot;
  roomToneUntilMs_ = juce::Time::getMillisecondCounterHiRes() + 1200.0;
  roomNotice_.clear();
  roomStatus_.clear();
  repaint();
  return true;
}

void MainComponent::startRoomToneQueue(bool allSpeakers) {
  stopRoomTone();
  refreshRoomSpeakerState();
  if (!allSpeakers) return;
  const auto slots = roomSpeakerSlots(roomChoice_);
  for (int slot : slots)
    if (slot >= 0 && slot < 12 && roomSlotRoutable_[slot]) roomToneQueue_.push_back(slot);
  if (roomToneQueue_.empty()) {
    roomStatus_.clear();
    roomNotice_ = slots.empty() ? U8("当前布局没有可试音声道")
                                : U8("当前设备未覆盖所选布局的任何声道，无法试音");
    repaint();
    return;
  }
  roomToneQueueIdx_ = 0;
  roomToneRunning_ = true;
  beginRoomToneSlot(roomToneQueue_[0]);
}

void MainComponent::handleRoomDialogClick(juce::Point<int> p) {
  if (inputDeviceMenuOpen_) {
    if (handleInputDeviceMenuClick(p)) return;
    inputDeviceMenuOpen_ = false;
    repaint();
    return;
  }
  if (outputDeviceMenuOpen_) {
    if (handleOutputDeviceMenuClick(p)) return;
    outputDeviceMenuOpen_ = false;
    repaint();
    return;
  }
  if (roomCalibWaiting_ && roomCancelRect_.contains(p)) {
    closeRoomDialog();
    return;
  }
  if (roomDeviceRect_.contains(p)) {
    if (roomCalibWaiting_) {
      roomNotice_ = U8("回环校准进行中，暂不能切换输出设备");
      repaint();
      return;
    }
    stopRoomTone();
    outputDeviceMenuOpen_ = true;
    repaint();
    return;
  }
  if (roomDeviceRefreshRect_.contains(p)) {
    stopRoomTone();
    refreshOutputDevices(true);
    roomStatus_.clear();
    roomNotice_ = U8("已刷新输出设备列表（") + juce::String(static_cast<int>(outputDevices_.size())) + U8(" 台）");
    refreshRoomSpeakerState();
    repaint();
    return;
  }
  for (int i = 0; i < 6; ++i) {
    if (!roomCardRect_[i].contains(p)) continue;
    if (i == 5) {
      roomNotice_ = U8("自定义摆位编辑尚未开放；当前请选择标准布局");
      repaint();
      return;
    }
    if (i != roomChoice_) {
      stopRoomTone();
      roomChoice_ = i;
      roomStatus_.clear();
      roomNotice_.clear();
      repaint();
    }
    return;
  }
  const auto slots = roomSpeakerSlots(roomChoice_);
  for (int i = 0; i < 12; ++i) {
    if (!roomSpeakerRect_[i].contains(p)) continue;
    if (i >= static_cast<int>(slots.size())) return;
    const int slot = slots[static_cast<size_t>(i)];
    std::string reason;
    if (!engine_.canTestSpeakerSlot(slot, &reason)) {
      stopRoomTone();
      roomStatus_.clear();
      roomNotice_ = juce::String::fromUTF8(reason.c_str());
      repaint();
      return;
    }
    stopRoomTone();
    roomToneQueue_.assign(1, slot);
    roomToneQueueIdx_ = 0;
    roomToneRunning_ = true;
    beginRoomToneSlot(slot);
    return;
  }
  if (roomStartRect_.contains(p)) {
    if (roomToneRunning_) {
      stopRoomTone();
      roomStatus_ = U8("已停止试音");
      roomNotice_.clear();
      repaint();
    } else {
      startRoomToneQueue(true);
    }
    return;
  }
  if (roomInputRect_.contains(p)) {
    if (roomCalibWaiting_) {
      roomNotice_ = U8("回环校准进行中，暂不能切换回环输入");
      repaint();
      return;
    }
    if (inputDevices_.empty()) refreshInputDevices();
    inputDeviceMenuOpen_ = true;
    repaint();
    return;
  }
  if (roomCalibStartRect_.contains(p)) {
    startOrCancelLoopbackCalibration();
    return;
  }
  if (roomCalibWaiting_) {
    roomNotice_ = U8("回环校准进行中，请稍候（可点「取消校准」）");
    repaint();
    return;
  }
  if (roomRecalRect_.contains(p)) {
    const PlayerSnapshot s = engine_.snapshot();
    if (s.latencyFrames > 0 && s.deviceSampleRate > 0) {
      const float ms = static_cast<float>(s.latencyFrames) * 1000.0f / static_cast<float>(s.deviceSampleRate);
      roomNotice_ = U8("已重新读取驱动输出延迟：") + juce::String(ms, 1) + U8(" ms（驱动报告值）");
    } else {
      roomNotice_ = U8("驱动未报告输出延迟（0 帧）");
    }
    appendLog(U8("A05"), roomNotice_);
    repaint();
    return;
  }
  if (roomApplyRect_.contains(p)) {
    stopRoomTone();
    if (roomCalibWaiting_) {
      engine_.cancelLoopbackCalibration();
      roomCalibWaiting_ = false;
    }
    const std::string preset = kRoomPresets[std::clamp(roomChoice_, 0, kRoomPresetCount - 1)];
    std::string msg;
    if (!engine_.setTargetLayout(preset, &msg)) {
      roomNotice_ = juce::String::fromUTF8(msg.c_str());
      repaint();
      return;
    }
    saveSettings();
    closeRoomDialog();
    showPlayerToast(juce::String::fromUTF8(msg.c_str()));
    return;
  }
  if (roomCancelRect_.contains(p)) { closeRoomDialog(); return; }
}

void MainComponent::paintRoomDialog(juce::Graphics& g) {
  // 基准 1440×900 坐标系，居中 980×700 对话框（PRD 画板 A05）
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  const float sx = w / 1440.0f, sy = h / 900.0f;
  const float fs = juce::jmin(sx, sy);
  auto R = [=](float x, float y, float ww, float hh) { return juce::Rectangle<float>(x * sx, y * sy, ww * sx, hh * sy); };
  g.setColour(hex(0x000000, 0.58f));
  g.fillRect(getLocalBounds());

  const float dx = (1440.0f - 980.0f) * 0.5f, dy = (900.0f - 700.0f) * 0.5f;
  auto C = [=](float x, float y, float ww, float hh) { return R(dx + x, dy + y, ww, hh); };
  fillPanel(g, C(0, 0, 980, 700), 16.0f * fs, 0.96f);

  const PlayerSnapshot s = engine_.snapshot();
  const juce::String devName = s.deviceName.empty() ? U8("系统默认设备") : juce::String::fromUTF8(s.deviceName.c_str());

  g.setColour(textPrimary);
  g.setFont(serif(fs * 26.0f, 0.08f));
  g.drawText(U8("声音从哪里出来"), C(48, 38, 500, 40), juce::Justification::centredLeft, false);
  g.setColour(textMuted);
  g.setFont(sans(fs * 14.0f, 0.02f));
  g.drawText(U8("选择输出设备与房间布局，稍后可在设置里细调"), C(48, 84, 530, 24), juce::Justification::centredLeft, false);
  g.setColour(hairline);
  g.fillRect(C(48, 130, 884, 1));

  // M13 输出设备选择按钮（顶栏右侧）+ 刷新
  {
    const auto db = C(596, 44, 268, 38);
    roomDeviceRect_ = db.toNearestInt();
    const bool open = outputDeviceMenuOpen_;
    g.setColour(open ? hex(0x241A12) : hex(0x120F0C, 0.92f));
    g.fillRoundedRectangle(db, 8.0f * fs);
    g.setColour(open ? gold1.withAlpha(0.9f) : gold3.withAlpha(0.5f));
    g.drawRoundedRectangle(db.reduced(0.5f), 8.0f * fs, 1.0f);
    g.setColour(textMuted);
    g.setFont(sans(fs * 11.5f, 0.02f));
    g.drawText(U8("输出设备 ▾"), db.withTrimmedLeft(10.0f * sx).withTrimmedTop(3.0f * sy).withHeight(14.0f * sy),
               juce::Justification::centredLeft, false);
    g.setColour(textPrimary);
    g.setFont(sans(fs * 14.0f, 0.02f));
    g.drawFittedText(devName, db.withTrimmedLeft(10.0f * sx).withTrimmedRight(8.0f * sx).withTrimmedTop(17.0f * sy).toNearestInt(),
                     juce::Justification::centredLeft, 1);
    const auto rb = C(870, 44, 62, 38);
    roomDeviceRefreshRect_ = rb.toNearestInt();
    g.setColour(hex(0x120F0C, 0.92f));
    g.fillRoundedRectangle(rb, 8.0f * fs);
    g.setColour(gold2.withAlpha(0.5f));
    g.drawRoundedRectangle(rb.reduced(0.5f), 8.0f * fs, 1.0f);
    g.setColour(gold1);
    g.setFont(sans(fs * 13.5f, 0.03f));
    g.drawText(U8("刷新"), rb, juce::Justification::centred, false);
  }

  // ---- 6 张布局卡（3×2）----
  for (int i = 0; i < 6; ++i) {
    const float x = 48.0f + static_cast<float>(i % 3) * 300.0f;
    const float y = 156.0f + static_cast<float>(i / 3) * 176.0f;
    const auto rr = C(x, y, 276, 156);
    roomCardRect_[i] = rr.toNearestInt();
    const bool disabled = (i == 5);
    const bool sel = !disabled && roomChoice_ == i;
    const float rad = 14.0f * fs;
    if (sel) {
      juce::ColourGradient grad(hex(0x241A12), rr.getX(), rr.getY(), hex(0x151110), rr.getX(), rr.getBottom(), false);
      g.setGradientFill(grad);
      g.fillRoundedRectangle(rr, rad);
      juce::ColourGradient border(gold1.withAlpha(0.94f), rr.getX(), rr.getY(), gold3.withAlpha(0.72f),
                                  rr.getX(), rr.getBottom(), false);
      g.setGradientFill(border);
      g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.6f);
      g.setColour(gold1.withAlpha(0.16f));
      g.fillRect(rr.getX() + 16.0f * sx, rr.getY() + 1.0f, rr.getWidth() - 32.0f * sx, 1.0f);
    } else {
      g.setColour(disabled ? hex(0x0F0D0B) : hex(0x151110));
      g.fillRoundedRectangle(rr, rad);
      g.setColour(disabled ? hairline2 : hairline);
      g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.0f);
    }

    // 房间声场示意：按真实布局方位/仰角投影成小点
    const float cx = rr.getX() + rr.getWidth() * 0.235f;
    const float cy = rr.getY() + rr.getHeight() * 0.50f;
    const float ringW = rr.getHeight() * 0.46f, ringH = rr.getHeight() * 0.36f;
    if (sel) {
      g.setColour(gold2.withAlpha(0.10f));
      g.fillEllipse(cx - ringW * 0.8f, cy - ringH * 0.8f, ringW * 1.6f, ringH * 1.6f);
    }
    g.setColour((sel ? gold2 : (disabled ? hairline : gold4)).withAlpha(disabled ? 0.65f : 0.72f));
    g.drawEllipse(cx - ringW * 0.55f, cy - ringH * 0.55f, ringW * 1.1f, ringH * 1.1f, 1.0f * fs);
    g.setColour((sel ? gold2 : gold4).withAlpha(disabled ? 0.35f : 0.45f));
    g.drawEllipse(cx - ringW * 0.38f, cy - ringH * 0.24f, ringW * 0.76f, ringH * 0.48f, 1.0f * fs);
    if (!disabled) {
      const ic::LayoutTarget lay = ic::makeBuiltinLayout(kRoomPresets[i]);
      for (const auto& sp : lay.speakers) {
        const double az = static_cast<double>(sp.azimuthDeg) * kPi / 180.0;
        const double el = static_cast<double>(sp.elevationDeg) * kPi / 180.0;
        const float px = cx + static_cast<float>(std::sin(az) * std::cos(el)) * ringW * 0.55f;
        const float py = cy - static_cast<float>(std::sin(el)) * ringH * 0.58f;
        const float dotR = (sp.isLfe ? 2.0f : 2.6f) * fs;
        g.setColour((sel ? gold1 : gold2).withAlpha(sp.isLfe ? 0.55f : 0.95f));
        g.fillEllipse(px - dotR, py - dotR, dotR * 2.0f, dotR * 2.0f);
      }
    } else {
      for (int k = 0; k < 5; ++k) {
        const float ang = -kPi * 0.5f + static_cast<float>(k) * (2.0f * kPi / 5.0f);
        g.setColour(textMuted.withAlpha(0.45f));
        g.fillEllipse(cx + std::cos(ang) * ringW * 0.42f - 2.2f * fs, cy + std::sin(ang) * ringH * 0.36f - 2.2f * fs,
                      4.4f * fs, 4.4f * fs);
      }
    }

    const float tx = rr.getX() + rr.getWidth() * 0.44f;
    const float tw = rr.getWidth() * 0.52f;
    g.setColour(disabled ? textMuted.withAlpha(0.60f) : textPrimary);
    g.setFont(serif(fs * 18.0f, 0.06f));
    g.drawText(U8(kRoomCards[i].title),
               juce::Rectangle<float>(tx, rr.getY() + rr.getHeight() * 0.50f, tw, 30.0f * fs),
               juce::Justification::centredLeft, false);
    g.setColour(disabled ? textMuted.withAlpha(0.50f) : (sel ? textGold : textMuted));
    g.setFont(sans(fs * 13.5f, 0.02f));
    g.drawText(U8(kRoomCards[i].sub),
               juce::Rectangle<float>(tx, rr.getY() + rr.getHeight() * 0.70f, tw, 24.0f * fs),
               juce::Justification::centredLeft, false);

    if (sel) {
      const float cr = 11.0f * fs;
      const float ccx = rr.getRight() - 22.0f * fs, ccy = rr.getY() + 22.0f * fs;
      g.setColour(gold1);
      g.fillEllipse(ccx - cr, ccy - cr, cr * 2.0f, cr * 2.0f);
      g.setColour(hex(0x1A1208));
      juce::Path check;
      check.startNewSubPath(ccx - 5.0f * fs, ccy);
      check.lineTo(ccx - 1.5f * fs, ccy + 4.0f * fs);
      check.lineTo(ccx + 5.5f * fs, ccy - 4.5f * fs);
      g.strokePath(check, juce::PathStrokeType(1.8f * fs, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    if (disabled) {
      const auto tag = juce::Rectangle<float>(rr.getRight() - 68.0f * fs, rr.getY() + 12.0f * fs, 54.0f * fs, 22.0f * fs);
      g.setColour(hairline2);
      g.fillRoundedRectangle(tag, 11.0f * fs);
      g.setColour(textMuted.withAlpha(0.80f));
      g.setFont(sans(fs * 12.5f, 0.02f));
      g.drawText(U8("待开放"), tag, juce::Justification::centred, false);
    }
  }

  // ---- 逐只试音面板 ----
  {
    const auto tp = C(48, 520, 560, 140);
    g.setColour(hex(0x120F0C, 0.92f));
    g.fillRoundedRectangle(tp, 14.0f * fs);
    g.setColour(hairline);
    g.drawRoundedRectangle(tp.reduced(0.5f), 14.0f * fs, 1.0f);
    g.setColour(textPrimary);
    g.setFont(sans(fs * 15.0f, 0.04f));
    g.drawText(U8("逐只试音"), C(72, 532, 220, 24), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(sans(fs * 13.0f, 0.02f));
    g.drawText(U8("按顺序每只响一次，确认位置正确"), C(72, 555, 420, 20), juce::Justification::centredLeft, false);

    const auto slots = roomSpeakerSlots(roomChoice_);
    for (int i = 0; i < 12; ++i) {
      const auto rr = C(72.0f + static_cast<float>(i) * 42.0f, 588.0f, 32.0f, 28.0f);
      roomSpeakerRect_[i] = rr.toNearestInt();
      const bool exists = i < static_cast<int>(slots.size());
      const float rad = 6.0f * fs;
      if (!exists) {
        g.setColour(hairline2.withAlpha(0.45f));
        g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.0f);
        g.setColour(textMuted.withAlpha(0.30f));
        g.setFont(sans(fs * 13.0f));
        g.drawText(U8("·"), rr, juce::Justification::centred, false);
        continue;
      }
      const int slot = slots[static_cast<size_t>(i)];
      const bool rout = slot >= 0 && slot < 12 && roomSlotRoutable_[slot];
      const bool active = slot == roomToneActiveSlot_ && roomToneRunning_;
      if (active) {
        juce::ColourGradient grad(gold2.withAlpha(0.42f), rr.getX(), rr.getY(), gold4.withAlpha(0.22f),
                                  rr.getX(), rr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(rr, rad);
        g.setColour(gold1);
        g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.5f);
      } else {
        g.setColour(rout ? hex(0x100D0B) : hex(0x0D0B09));
        g.fillRoundedRectangle(rr, rad);
        g.setColour(rout ? hairline : hairline2.withAlpha(0.55f));
        g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.0f);
      }
      g.setColour(active ? gold1 : (rout ? textSecondary : textMuted.withAlpha(0.38f)));
      g.setFont(mono(fs * 13.0f));
      g.drawText(slot >= 0 ? kChName[slot] : "", rr, juce::Justification::centred, false);
    }

    // 开始 / 停止试音按钮
    const auto sb = C(72, 622, 108, 30);
    roomStartRect_ = sb.toNearestInt();
    {
      juce::ColourGradient gold(gold1, sb.getX(), sb.getY(), gold3, sb.getX(), sb.getBottom(), false);
      gold.addColour(0.55, gold2);
      g.setGradientFill(gold);
      g.fillRoundedRectangle(sb, 7.0f * fs);
      g.setColour(hex(0x1A1208));
      g.setFont(sans(fs * 13.5f, 0.04f));
      g.drawText(roomToneRunning_ ? U8("停止试音") : U8("开始试音"), sb, juce::Justification::centred, false);
    }

    juce::String st = roomStatus_;
    if (roomToneRunning_ && roomToneActiveSlot_ >= 0) {
      const int total = static_cast<int>(roomToneQueue_.size());
      if (total > 1) {
        st = U8("正在试音 ") + juce::String(kChName[roomToneActiveSlot_]) + U8("（") +
             juce::String(static_cast<int>(roomToneQueueIdx_) + 1) + "/" + juce::String(total) + U8("）");
      } else {
        st = U8("正在试音 ") + juce::String(kChName[roomToneActiveSlot_]) + U8(" · 880 Hz");
      }
    } else if (st.isEmpty()) {
      int routableCount = 0;
      for (int slot : slots)
        if (slot >= 0 && slot < 12 && roomSlotRoutable_[slot]) ++routableCount;
      const int estSec = std::max(1, static_cast<int>(std::ceil(static_cast<double>(routableCount) * 1.2)));
      st = routableCount > 0 ? (U8("预计约 ") + juce::String(estSec) + U8(" 秒 · 当前设备可试 ") + juce::String(routableCount) + U8(" 只"))
                             : U8("当前设备未覆盖该布局声道");
    }
    g.setColour(roomToneRunning_ ? textGold : textMuted);
    g.setFont(sans(fs * 13.0f, 0.02f));
    g.drawText(st, C(190, 622, 400, 30), juce::Justification::centredLeft, true);
  }

  // ---- 延迟校准面板（M16 回环实测 + 驱动报告延迟；未校准时明确标注，不伪造结论）----
  {
    const auto cp = C(628, 520, 304, 140);
    g.setColour(hex(0x120F0C, 0.92f));
    g.fillRoundedRectangle(cp, 14.0f * fs);
    g.setColour(hairline);
    g.drawRoundedRectangle(cp.reduced(0.5f), 14.0f * fs, 1.0f);
    g.setColour(textPrimary);
    g.setFont(sans(fs * 15.0f, 0.04f));
    g.drawText(U8("延迟校准"), C(652, 530, 180, 22), juce::Justification::centredLeft, false);

    const float ms = (s.latencyFrames > 0 && s.deviceSampleRate > 0)
                         ? static_cast<float>(s.latencyFrames) * 1000.0f / static_cast<float>(s.deviceSampleRate)
                         : 0.0f;
    const int sr = s.deviceSampleRate > 0 ? s.deviceSampleRate : 48000;
    const int ch = s.deviceChannels > 0 ? s.deviceChannels : s.renderChannels;
    const juce::String rate = juce::String(ch) + U8("ch · ") + juce::String((sr + 500) / 1000) + U8(" kHz");
    g.setColour(s.latencyFrames > 0 ? textGold : textMuted);
    g.setFont(sans(fs * 12.5f, 0.02f));
    const juce::String lat = s.latencyFrames > 0
                                 ? (U8("驱动延迟 ") + juce::String(ms, 1) + U8(" ms · ") + rate)
                                 : (U8("驱动未报告延迟 · ") + rate);
    g.drawFittedText(lat, C(652, 552, 260, 18).toNearestInt(), juce::Justification::centredLeft, 1);

    // 回环输入设备选择（向上/下弹出菜单）
    const auto ib = C(652, 574, 260, 30);
    roomInputRect_ = ib.toNearestInt();
    const bool menuOpen = inputDeviceMenuOpen_;
    g.setColour(menuOpen ? hex(0x241A12) : hex(0x0E0C0A, 0.96f));
    g.fillRoundedRectangle(ib, 7.0f * fs);
    g.setColour(menuOpen ? gold1.withAlpha(0.9f) : gold3.withAlpha(0.45f));
    g.drawRoundedRectangle(ib.reduced(0.5f), 7.0f * fs, 1.0f);
    g.setColour(textMuted);
    g.setFont(sans(fs * 10.5f, 0.02f));
    g.drawText(U8("回环输入 ▾"), C(662, 576, 150, 12), juce::Justification::centredLeft, false);
    const juce::String inName = roomInputName_.empty() ? juce::String(U8("未检测到输入设备"))
                                                        : juce::String::fromUTF8(roomInputName_.c_str());
    g.setColour(inputDevices_.empty() ? textMuted : textPrimary);
    g.setFont(sans(fs * 13.0f, 0.02f));
    g.drawFittedText(inName, C(662, 587, 236, 15).toNearestInt(), juce::Justification::centredLeft, 1);

    // 校准结果/状态行
    const juce::String selectedInput = juce::String::fromUTF8(roomInputName_.c_str());
    const bool hasMeasuredForInput = roomCalibDelayMs_ >= 0.0 && savedLoopbackInput_.isNotEmpty() &&
                                     savedLoopbackInput_ == selectedInput;
    juce::String status;
    juce::Colour statusCol = textMuted;
    if (roomCalibWaiting_) {
      status = U8("正在播放扫频并采集回环…");
      statusCol = textGold;
    } else if (roomCalibError_.isNotEmpty()) {
      status = U8("失败：") + roomCalibError_;
      statusCol = hex(0xE08A6A);
    } else if (hasMeasuredForInput) {
      status = U8("回环实测 ") + juce::String(roomCalibDelayMs_, 1) + U8(" ms · 相关 ") +
               juce::String(roomCalibCorr_, 2);
      statusCol = textGold;
    } else {
      status = U8("尚未做声学回环校准");
    }
    g.setColour(statusCol);
    g.setFont(sans(fs * 12.5f, 0.02f));
    g.drawFittedText(status, C(652, 606, 260, 18).toNearestInt(), juce::Justification::centredLeft, 1);

    // 开始/取消回环校准 + 重读驱动延迟
    const auto sb = C(652, 628, 146, 26);
    roomCalibStartRect_ = sb.toNearestInt();
    if (roomCalibWaiting_) {
      g.setColour(hex(0x2A1512, 0.95f));
      g.fillRoundedRectangle(sb, 7.0f * fs);
      g.setColour(hex(0xE08A6A).withAlpha(0.85f));
      g.drawRoundedRectangle(sb.reduced(0.5f), 7.0f * fs, 1.1f);
      g.setColour(hex(0xF2B39A));
      g.setFont(sans(fs * 13.0f, 0.04f));
      g.drawText(U8("取消校准"), sb, juce::Justification::centred, false);
    } else {
      juce::ColourGradient gold(gold1, sb.getX(), sb.getY(), gold3, sb.getX(), sb.getBottom(), false);
      gold.addColour(0.55, gold2);
      g.setGradientFill(gold);
      g.fillRoundedRectangle(sb, 7.0f * fs);
      g.setColour(hex(0x1A1208));
      g.setFont(sans(fs * 12.5f, 0.04f));
      g.drawText(hasMeasuredForInput ? U8("重新回环校准") : U8("开始回环校准"), sb, juce::Justification::centred,
                 false);
    }
    const auto rb = C(806, 628, 106, 26);
    roomRecalRect_ = rb.toNearestInt();
    g.setColour(gold2.withAlpha(0.50f));
    g.drawRoundedRectangle(rb.reduced(0.5f), 7.0f * fs, 1.0f);
    g.setColour(gold1);
    g.setFont(sans(fs * 12.0f, 0.03f));
    g.drawText(U8("重读驱动延迟"), rb, juce::Justification::centred, false);
  }

  // ---- 底栏：当前引擎/目标布局 + 取消/应用 ----
  {
    const auto fr = C(0, 670, 980, 30);
    g.setColour(hex(0x080706, 0.98f));
    g.fillRect(fr);
    g.setColour(hairline2);
    g.fillRect(C(0, 670, 980, 1));
    juce::String foot;
    if (!roomNotice_.isNotEmpty()) {
      const char* eng = s.engine.empty() ? "-" : s.engine.c_str();
      const int cnt = ic::makeBuiltinLayout(kRoomPresets[std::clamp(roomChoice_, 0, kRoomPresetCount - 1)]).channelCount();
      foot = U8("Engine ") + juce::String(eng) + U8(" · 目标布局 ") + kRoomPresets[roomChoice_] + U8(" · ") +
             juce::String(cnt) + U8(" 只音箱");
      if (s.targetLayout != kRoomPresets[roomChoice_]) foot += U8(" · 待应用");
    } else {
      foot = roomNotice_;
    }
    g.setColour(roomNotice_.isNotEmpty() ? textGold : textSecondary);
    g.setFont(sans(fs * 13.0f, 0.02f));
    g.drawText(foot, C(24, 673, 730, 24), juce::Justification::centredLeft, true);

    const auto cancel = C(766, 673, 72, 24);
    roomCancelRect_ = cancel.toNearestInt();
    g.setColour(gold2.withAlpha(0.5f));
    g.drawRoundedRectangle(cancel.reduced(0.5f), 6.0f * fs, 1.0f);
    g.setColour(gold1);
    g.setFont(sans(fs * 13.0f, 0.03f));
    g.drawText(U8("取消"), cancel, juce::Justification::centred, false);

    const auto apply = C(850, 673, 108, 24);
    roomApplyRect_ = apply.toNearestInt();
    {
      juce::ColourGradient gold(gold1, apply.getX(), apply.getY(), gold3, apply.getX(), apply.getBottom(), false);
      gold.addColour(0.55, gold2);
      g.setGradientFill(gold);
      g.fillRoundedRectangle(apply, 6.0f * fs);
      g.setColour(hex(0x1A1208));
      g.setFont(sans(fs * 13.0f, 0.05f));
      g.drawText(U8("应用"), apply, juce::Justification::centred, false);
    }
  }
  paintOutputDeviceMenu(g, roomDeviceRect_, fs, sx, sy);
  paintInputDeviceMenu(g, fs, sx, sy);
}

void MainComponent::openOnboarding() {
  if (onboardDlg_) return;
  focusIdx_ = -1;
  stopRoomTone();
  // 未打开任何文件时也探测一次当前输出设备，供「选择设备 / 逐只试音」真实映射物理通道
  outputDeviceMenuOpen_ = false;
  engine_.outputDevices(true);
  engine_.probeOutputDeviceForSetup();
  refreshOutputDevices(false);
  onboardDlg_ = true;
  onboardStep_ = 0;
  onboardChoice_ = onboardIndexForPreset(engine_.targetLayoutPreset());
  roomChoice_ = roomPresetIndex(kOnboardPresets[onboardChoice_]);
  roomNotice_.clear();
  roomStatus_.clear();
  refreshRoomSpeakerState();
  juce::AccessibilityHandler::postAnnouncement(
      U8("初次引导，第 1 步，共 3 步：声音从哪里出来？请选择使用场景，Tab 切换焦点，Enter 继续，Escape 跳过。"),
      juce::AccessibilityHandler::AnnouncementPriority::medium);
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
  repaint();
}

void MainComponent::setOnboardStep(int step) {
  const int target = std::clamp(step, 0, 2);
  if (target == onboardStep_) return;
  focusIdx_ = -1;
  stopRoomTone();
  outputDeviceMenuOpen_ = false;
  roomNotice_.clear();
  roomStatus_.clear();
  onboardStep_ = target;
  if (onboardStep_ == 1) {
    roomChoice_ = roomPresetIndex(kOnboardPresets[std::clamp(onboardChoice_, 0, kOnboardCount - 1)]);
    refreshRoomSpeakerState();
  } else if (onboardStep_ == 2) {
    const auto pref = engine_.enginePreference();
    onboardEngineChoice_ = pref == ic::EnginePreference::Immersive ? 1 : (pref == ic::EnginePreference::System ? 2 : 0);
  }
  static const char* kStepAnnounce[3] = {
      "初次引导，第 1 步，共 3 步：声音从哪里出来？请选择使用场景。",
      "初次引导，第 2 步，共 3 步：逐只试音。按空格键开始或停止逐只试音，Tab 可聚焦单只声道，Enter 试听。",
      "初次引导，第 3 步，共 3 步：确认设置并选择默认播放方式。按 1 自动、2 沉浸渲染、3 系统渲染，按回车开始聆听。"};
  juce::AccessibilityHandler::postAnnouncement(U8(kStepAnnounce[onboardStep_]),
                                               juce::AccessibilityHandler::AnnouncementPriority::medium);
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
  repaint();
}

void MainComponent::finishOnboarding() {
  focusIdx_ = -1;
  stopRoomTone();
  outputDeviceMenuOpen_ = false;
  const std::string preset = kOnboardPresets[std::clamp(onboardChoice_, 0, kOnboardCount - 1)];
  const ic::EnginePreference pref = onboardEngineChoice_ == 1 ? ic::EnginePreference::Immersive
                                   : (onboardEngineChoice_ == 2 ? ic::EnginePreference::System : ic::EnginePreference::Auto);
  engine_.setEnginePreference(pref);
  std::string msg;
  const bool ok = engine_.setTargetLayout(preset, &msg);
  firstRunDone_ = true;
  saveSettings();
  onboardDlg_ = false;
  showPlayerToast(ok ? juce::String::fromUTF8(msg.c_str())
                     : juce::String(U8("目标布局设置失败；可稍后在「声音从哪里出来」中重试")));
  juce::AccessibilityHandler::postAnnouncement(
      ok ? U8("初次引导完成。") + juce::String::fromUTF8(msg.c_str()) : U8("目标布局设置失败，可稍后重试。"),
      juce::AccessibilityHandler::AnnouncementPriority::medium);
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
  repaint();
}

void MainComponent::skipOnboarding() {
  focusIdx_ = -1;
  stopRoomTone();
  outputDeviceMenuOpen_ = false;
  firstRunDone_ = true;
  saveSettings();
  onboardDlg_ = false;
  showPlayerToast(U8("已跳过初次引导，可随时在「声音从哪里出来」里设置"));
  juce::AccessibilityHandler::postAnnouncement(U8("已跳过初次引导，可随时在声音从哪里出来中设置。"),
                                               juce::AccessibilityHandler::AnnouncementPriority::medium);
  if (auto* ah = getAccessibilityHandler()) ah->notifyAccessibilityEvent(juce::AccessibilityEvent::structureChanged);
  repaint();
}

void MainComponent::handleOnboardClick(juce::Point<int> p) {
  if (outputDeviceMenuOpen_) {
    if (handleOutputDeviceMenuClick(p)) return;
    outputDeviceMenuOpen_ = false;
    repaint();
    return;
  }
  if (onboardSkipRect_.contains(p)) { skipOnboarding(); return; }
  if (onboardPrevRect_.contains(p)) {
    if (onboardStep_ > 0) setOnboardStep(onboardStep_ - 1);
    return;
  }
  if (onboardNextRect_.contains(p)) {
    if (onboardStep_ < 2) setOnboardStep(onboardStep_ + 1);
    else finishOnboarding();
    return;
  }
  if (onboardStep_ == 0) {
    for (int i = 0; i < kOnboardCount; ++i) {
      if (!onboardOptRect_[static_cast<size_t>(i)].contains(p)) continue;
      if (i != onboardChoice_) {
        stopRoomTone();
        onboardChoice_ = i;
        roomChoice_ = roomPresetIndex(kOnboardPresets[i]);
        roomNotice_.clear();
        roomStatus_.clear();
        repaint();
      }
      return;
    }
    return;
  }
  if (onboardStep_ == 2) {
    for (int i = 0; i < 3; ++i) {
      if (onboardEngineRect_[static_cast<size_t>(i)].contains(p)) {
        onboardEngineChoice_ = i;
        repaint();
        return;
      }
    }
    return;
  }
  if (onboardStep_ == 1) {
    if (onboardDeviceRect_.contains(p)) {
      stopRoomTone();
      outputDeviceMenuOpen_ = true;
      repaint();
      return;
    }
    const auto slots = roomSpeakerSlots(roomChoice_);
    for (int i = 0; i < 12; ++i) {
      if (!roomSpeakerRect_[i].contains(p)) continue;
      if (i >= static_cast<int>(slots.size())) return;
      const int slot = slots[static_cast<size_t>(i)];
      std::string reason;
      if (!engine_.canTestSpeakerSlot(slot, &reason)) {
        stopRoomTone();
        roomStatus_.clear();
        roomNotice_ = juce::String::fromUTF8(reason.c_str());
        repaint();
        return;
      }
      stopRoomTone();
      roomToneQueue_.assign(1, slot);
      roomToneQueueIdx_ = 0;
      roomToneRunning_ = true;
      beginRoomToneSlot(slot);
      return;
    }
    if (onboardToneStartRect_.contains(p)) {
      if (roomToneRunning_) {
        stopRoomTone();
        roomStatus_ = U8("已停止试音");
        roomNotice_.clear();
        repaint();
      } else {
        startRoomToneQueue(true);
      }
      return;
    }
  }
}

void MainComponent::paintOnboardDialog(juce::Graphics& g) {
  // 基准 1440×900 坐标系，居中 860×600 卡片（PRD §6.13 / §7.8 流程 3：三步首次引导）
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  const float sx = w / 1440.0f, sy = h / 900.0f;
  const float fs = juce::jmin(sx, sy);
  auto R = [=](float x, float y, float ww, float hh) { return juce::Rectangle<float>(x * sx, y * sy, ww * sx, hh * sy); };
  g.setColour(hex(0x000000, 0.64f));
  g.fillRect(getLocalBounds());
  const float dx = (1440.0f - 860.0f) * 0.5f, dy = (900.0f - 600.0f) * 0.5f;
  auto C = [=](float x, float y, float ww, float hh) { return R(dx + x, dy + y, ww, hh); };
  fillPanel(g, C(0, 0, 860, 600), 18.0f * fs, 0.97f);
  if (onboardStep_ != 1) onboardDeviceRect_ = {};

  // 顶部步骤条 + 跳过引导（适老化：步骤、说明与按钮字号整体上调）
  g.setColour(gold2);
  g.setFont(sans(fs * 15.0f, 0.04f));
  g.drawText(U8("初次引导 · 第 ") + juce::String(onboardStep_ + 1) + U8(" 步 / 共 3 步"),
             C(48, 32, 360, 26), juce::Justification::centredLeft, false);
  auto sk = C(704, 26, 104, 36);
  onboardSkipRect_ = sk.toNearestInt();
  g.setColour(textSecondary);
  g.setFont(sans(fs * 16.0f, 0.02f));
  g.drawText(U8("跳过引导"), sk, juce::Justification::centred, false);

  static const char* kStepTitles[3] = {"声音从哪里出来？", "逐只试音：听清每只音箱的位置", "设置完成"};
  static const char* kStepSubs[3] = {
      "选一个最接近的使用场景，我们会帮你预设房间布局；之后可随时在「声音从哪里出来」里细调。",
      "只播放 880 Hz 舒缓短音，音量适中；响一只、亮一只。",
      "确认一下设置并选择默认播放方式，就可以开始聆听空间音频了。"};
  g.setColour(textPrimary);
  g.setFont(serif(fs * 30.0f, 0.06f));
  g.drawText(U8(kStepTitles[onboardStep_]), C(48, 58, 720, 44), juce::Justification::centredLeft, false);
  g.setColour(textSecondary);
  g.setFont(sans(fs * 16.5f, 0.02f));
  g.drawText(U8(kStepSubs[onboardStep_]), C(48, 104, 764, 28), juce::Justification::centredLeft, true);

  // 细分隔线 + 进度金线
  g.setColour(hairline);
  g.fillRect(C(48, 142, 764, 1));
  g.setColour(hairline2);
  g.fillRect(C(48, 147, 764, 2));
  g.setColour(gold2);
  g.fillRect(C(48, 147, 764.0f * static_cast<float>(onboardStep_ + 1) / 3.0f, 2));

  auto drawPrimary = [&](juce::Rectangle<float> r, const juce::String& label) {
    juce::ColourGradient gold(gold1, r.getX(), r.getY(), gold3, r.getX(), r.getBottom(), false);
    gold.addColour(0.55, gold2);
    g.setGradientFill(gold);
    g.fillRoundedRectangle(r, 9.0f * fs);
    g.setColour(hex(0x1A1208));
    g.setFont(sans(fs * 16.5f, 0.04f));
    g.drawText(label, r, juce::Justification::centred, false);
  };
  auto drawGhost = [&](juce::Rectangle<float> r, const juce::String& label) {
    g.setColour(hex(0x120F0C, 0.7f));
    g.fillRoundedRectangle(r, 9.0f * fs);
    g.setColour(gold2.withAlpha(0.55f));
    g.drawRoundedRectangle(r.reduced(0.5f), 9.0f * fs, 1.0f);
    g.setColour(gold1);
    g.setFont(sans(fs * 16.5f, 0.03f));
    g.drawText(label, r, juce::Justification::centred, false);
  };

  const PlayerSnapshot s = engine_.snapshot();
  if (onboardStep_ == 0) {
    // ---- 三个「从哪出声音」场景卡 ----
    for (int i = 0; i < kOnboardCount; ++i) {
      const auto rr = C(48.0f + static_cast<float>(i) * 262.0f, 172.0f, 240.0f, 286.0f);
      onboardOptRect_[static_cast<size_t>(i)] = rr.toNearestInt();
      const bool sel = onboardChoice_ == i;
      const float rad = 14.0f * fs;
      if (sel) {
        juce::ColourGradient grad(hex(0x241A12), rr.getX(), rr.getY(), hex(0x151110), rr.getX(), rr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(rr, rad);
        juce::ColourGradient border(gold1.withAlpha(0.95f), rr.getX(), rr.getY(), gold3.withAlpha(0.75f),
                                    rr.getX(), rr.getBottom(), false);
        g.setGradientFill(border);
        g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.6f);
      } else {
        g.setColour(hex(0x151110));
        g.fillRoundedRectangle(rr, rad);
        g.setColour(hairline);
        g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.0f);
      }
      g.setColour(textPrimary);
      g.setFont(serif(fs * 22.0f, 0.05f));
      g.drawText(U8(kOnboardCards[i].title), juce::Rectangle<float>(rr.getX() + 20.0f * sx, rr.getY() + 20.0f * sy, rr.getWidth() - 40.0f * sx, 34.0f * sy),
                 juce::Justification::centredLeft, false);
      g.setColour(sel ? textGold : textMuted);
      g.setFont(sans(fs * 15.5f, 0.02f));
      g.drawText(U8(kOnboardCards[i].sub), juce::Rectangle<float>(rr.getX() + 20.0f * sx, rr.getY() + 58.0f * sy, rr.getWidth() - 40.0f * sx, 26.0f * sy),
                 juce::Justification::centredLeft, false);

      // 真实内置布局的方位/仰角声场示意
      const float cx = rr.getCentreX();
      const float cy = rr.getY() + 174.0f * sy;
      const float ringW = rr.getWidth() * 0.66f, ringH = 82.0f * sy;
      if (sel) {
        g.setColour(gold2.withAlpha(0.10f));
        g.fillEllipse(cx - ringW * 0.72f, cy - ringH * 0.72f, ringW * 1.44f, ringH * 1.44f);
      }
      g.setColour((sel ? gold2 : gold4).withAlpha(0.66f));
      g.drawEllipse(cx - ringW * 0.55f, cy - ringH * 0.55f, ringW * 1.1f, ringH * 1.1f, 1.0f * fs);
      const ic::LayoutTarget lay = ic::makeBuiltinLayout(kOnboardPresets[i]);
      for (const auto& sp : lay.speakers) {
        const double az = static_cast<double>(sp.azimuthDeg) * kPi / 180.0;
        const double el = static_cast<double>(sp.elevationDeg) * kPi / 180.0;
        const float px = cx + static_cast<float>(std::sin(az) * std::cos(el)) * ringW * 0.55f;
        const float py = cy - static_cast<float>(std::sin(el)) * ringH * 0.62f - static_cast<float>(std::cos(az) * std::cos(el)) * ringH * 0.08f;
        const float dotR = (sp.isLfe ? 2.4f : 3.4f) * fs;
        g.setColour((sel ? gold1 : gold2).withAlpha(sp.isLfe ? 0.55f : 0.96f));
        g.fillEllipse(px - dotR, py - dotR, dotR * 2.0f, dotR * 2.0f);
      }
      g.setColour(sel ? textGold : textMuted);
      g.setFont(mono(fs * 15.0f, 0.01f));
      g.drawText(juce::String(kOnboardPresets[i]) + U8(" · ") + juce::String(lay.channelCount()) + U8(" 只音箱"),
                 juce::Rectangle<float>(rr.getX() + 20.0f * sx, rr.getBottom() - 46.0f * sy, rr.getWidth() - 40.0f * sx, 26.0f * sy),
                 juce::Justification::centredLeft, false);

      if (sel) {
        const float cr = 13.0f * fs;
        const float ccx = rr.getRight() - 28.0f * fs, ccy = rr.getY() + 28.0f * fs;
        g.setColour(gold1);
        g.fillEllipse(ccx - cr, ccy - cr, cr * 2.0f, cr * 2.0f);
        g.setColour(hex(0x1A1208));
        juce::Path check;
        check.startNewSubPath(ccx - 5.5f * fs, ccy);
        check.lineTo(ccx - 1.5f * fs, ccy + 4.5f * fs);
        check.lineTo(ccx + 6.0f * fs, ccy - 5.0f * fs);
        g.strokePath(check, juce::PathStrokeType(1.9f * fs, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
      }
    }
    g.setColour(textMuted);
    g.setFont(sans(fs * 15.0f, 0.02f));
    g.drawText(U8("之后想改布局？播放页左下角「声音从哪里出来」里可以随时调整。"),
               C(48, 474, 764, 26), juce::Justification::centredLeft, true);
  } else if (onboardStep_ == 1) {
    // ---- 逐只试音 ----
    const int choice = std::clamp(onboardChoice_, 0, kOnboardCount - 1);
    const char* preset = kOnboardPresets[choice];
    const auto slots = roomSpeakerSlots(roomChoice_);
    int routableCount = 0;
    for (int slot : slots)
      if (slot >= 0 && slot < 12 && roomSlotRoutable_[slot]) ++routableCount;

    const auto dev = C(48, 160, 764, 74);
    g.setColour(hex(0x120F0C, 0.92f));
    g.fillRoundedRectangle(dev, 12.0f * fs);
    g.setColour(hairline);
    g.drawRoundedRectangle(dev.reduced(0.5f), 12.0f * fs, 1.0f);
    const juce::String devName = s.deviceName.empty() ? U8("未知输出设备") : juce::String::fromUTF8(s.deviceName.c_str());
    const int devCh = s.deviceChannels > 0 ? s.deviceChannels : 2;
    g.setColour(textSecondary);
    g.setFont(sans(fs * 16.5f, 0.03f));
    g.drawFittedText(U8("输出设备：") + devName, C(68, 168, 590, 28).toNearestInt(), juce::Justification::centredLeft, 1);
    // M13 输出设备选择（下拉列表，复用 A05 设备菜单）
    const auto db = C(668, 173, 128, 38);
    onboardDeviceRect_ = db.toNearestInt();
    g.setColour(outputDeviceMenuOpen_ ? hex(0x241A12) : hex(0x1A1511, 0.94f));
    g.fillRoundedRectangle(db, 8.0f * fs);
    g.setColour(outputDeviceMenuOpen_ ? gold1.withAlpha(0.9f) : gold2.withAlpha(0.6f));
    g.drawRoundedRectangle(db.reduced(0.5f), 8.0f * fs, 1.0f);
    g.setColour(gold1);
    g.setFont(sans(fs * 14.5f, 0.03f));
    g.drawText(U8("选择设备 ▾"), db, juce::Justification::centred, false);
    g.setColour(routableCount > 0 ? textGold : textMuted);
    g.setFont(mono(fs * 14.0f, 0.01f));
    g.drawText(juce::String(devCh) + U8(" ch · 可试 ") + juce::String(routableCount) + U8("/") +
                   juce::String(static_cast<int>(slots.size())),
               C(68, 200, 224, 24), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(sans(fs * 14.0f, 0.02f));
    const juce::String devLine = routableCount < static_cast<int>(slots.size())
        ? U8("未覆盖的声道显示为灰色，不会出声（不是故障）")
        : U8("当前设备已覆盖所选布局的全部声道");
    g.drawText(devLine, C(300, 200, 492, 24), juce::Justification::centredLeft, true);

    // 扬声器槽位（最多 12 个，6 列 × 2 行）
    for (int i = 0; i < 12; ++i) roomSpeakerRect_[i] = {};
    for (int i = 0; i < static_cast<int>(slots.size()) && i < 12; ++i) {
      const int slot = slots[static_cast<size_t>(i)];
      const auto rr = C(48.0f + static_cast<float>(i % 6) * 130.0f, 248.0f + static_cast<float>(i / 6) * 72.0f, 112.0f, 62.0f);
      roomSpeakerRect_[i] = rr.toNearestInt();
      const bool rout = slot >= 0 && slot < 12 && roomSlotRoutable_[slot];
      const bool active = slot == roomToneActiveSlot_ && roomToneRunning_;
      const float rad = 9.0f * fs;
      if (active) {
        juce::ColourGradient grad(gold2.withAlpha(0.46f), rr.getX(), rr.getY(), gold4.withAlpha(0.24f),
                                  rr.getX(), rr.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(rr, rad);
        g.setColour(gold1);
        g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.6f);
      } else {
        g.setColour(rout ? hex(0x100D0B) : hex(0x0E0B09));
        g.fillRoundedRectangle(rr, rad);
        g.setColour(rout ? hairline : hairline2.withAlpha(0.85f));
        g.drawRoundedRectangle(rr.reduced(0.5f), rad, 1.0f);
      }
      g.setColour(active ? gold1 : (rout ? textPrimary : textMuted.withAlpha(0.55f)));
      g.setFont(mono(fs * 17.0f, 0.01f));
      g.drawText(slot >= 0 ? kChName[slot] : "", juce::Rectangle<float>(rr.getX(), rr.getY() + 5.0f * sy, rr.getWidth(), 28.0f * sy),
                 juce::Justification::centred, false);
      g.setColour(active ? textGold : (rout ? textSecondary : textMuted.withAlpha(0.5f)));
      g.setFont(sans(fs * 13.5f, 0.01f));
      g.drawText(active ? U8("正在发声") : (rout ? U8("可试音") : U8("设备未覆盖")),
                 juce::Rectangle<float>(rr.getX(), rr.getY() + 32.0f * sy, rr.getWidth(), 22.0f * sy),
                 juce::Justification::centred, false);
    }

    // 试音按钮 + 状态
    const auto sb = C(48, 402, 188, 48);
    onboardToneStartRect_ = sb.toNearestInt();
    drawPrimary(sb, roomToneRunning_ ? U8("停止试音") : U8("开始逐只试音"));
    juce::String st = roomStatus_;
    if (roomToneRunning_ && roomToneActiveSlot_ >= 0) {
      const int total = static_cast<int>(roomToneQueue_.size());
      if (total > 1) {
        st = U8("正在试音 ") + juce::String(kChName[roomToneActiveSlot_]) + U8("（") +
             juce::String(static_cast<int>(roomToneQueueIdx_) + 1) + "/" + juce::String(total) + U8("）");
      } else {
        st = U8("正在试音 ") + juce::String(kChName[roomToneActiveSlot_]) + U8(" · 880 Hz");
      }
    } else if (st.isEmpty()) {
      if (routableCount > 0) {
        const int estSec = std::max(1, static_cast<int>(std::ceil(static_cast<double>(routableCount) * 1.2)));
        st = U8("预计约 ") + juce::String(estSec) + U8(" 秒 · 当前设备可试 ") + juce::String(routableCount) + U8(" 只");
      } else {
        st = U8("当前设备未覆盖该布局的任何声道，无法试音（不会假装出声）");
      }
    }
    g.setColour(roomToneRunning_ ? textGold : textSecondary);
    g.setFont(sans(fs * 16.0f, 0.02f));
    g.drawText(st, C(252, 402, 560, 48), juce::Justification::centredLeft, true);
    g.setColour(roomNotice_.isNotEmpty() ? textGold : textMuted);
    g.setFont(sans(fs * 14.5f, 0.02f));
    g.drawText(roomNotice_.isNotEmpty() ? roomNotice_
                                        : juce::String(U8("也可直接点任意可试音的声道单独试听；没声的声道会如实显示「设备未覆盖」。")),
               C(48, 462, 764, 26), juce::Justification::centredLeft, true);
  } else {
    // ---- 完成页 ----
    const int choice = std::clamp(onboardChoice_, 0, kOnboardCount - 1);
    const char* preset = kOnboardPresets[choice];
    const int cnt = ic::makeBuiltinLayout(preset).channelCount();
    const auto card = C(48, 162, 764, 282);
    g.setColour(hex(0x120F0C, 0.92f));
    g.fillRoundedRectangle(card, 14.0f * fs);
    g.setColour(hairline);
    g.drawRoundedRectangle(card.reduced(0.5f), 14.0f * fs, 1.0f);
    const juce::String devName = s.deviceName.empty() ? U8("未知输出设备") : juce::String::fromUTF8(s.deviceName.c_str());
    static const char* kEngSummary[3] = {"自动选择（推荐）", "沉浸渲染 Engine A", "系统渲染 Engine B"};
    struct Row { const char* label; juce::String value; };
    const Row rows[4] = {
        {"使用场景", U8(kOnboardCards[choice].title)},
        {"目标布局", juce::String(preset) + U8(" · ") + juce::String(cnt) + U8(" 只音箱")},
        {"播放方式", U8(kEngSummary[std::clamp(onboardEngineChoice_, 0, 2)])},
        {"输出设备", devName}};
    for (int i = 0; i < 4; ++i) {
      const float y = 184.0f + static_cast<float>(i) * 50.0f;
      g.setColour(textSecondary);
      g.setFont(sans(fs * 15.5f, 0.04f));
      g.drawText(U8(rows[i].label), C(76, y, 110, 30), juce::Justification::centredLeft, false);
      g.setColour(i == 1 ? textGold : textPrimary);
      g.setFont(i == 1 ? mono(fs * 19.5f, 0.02f) : sans(fs * 18.5f, 0.03f));
      g.drawText(rows[i].value, C(196, y, 584, 30), juce::Justification::centredLeft, true);
      if (i < 3) {
        g.setColour(hairline2);
        g.fillRect(C(76, y + 40, 708, 1));
      }
    }
    // ③ 选默认播放方式（自动 / 沉浸 Engine A / 系统 Engine B），随设置持久化
    static const char* kEngBtns[3] = {"自动（推荐）", "沉浸渲染", "系统渲染"};
    for (int i = 0; i < 3; ++i) {
      const auto br = C(196.0f + static_cast<float>(i) * 188.0f, 386.0f, 176.0f, 38.0f);
      onboardEngineRect_[static_cast<size_t>(i)] = br.toNearestInt();
      const bool sel = onboardEngineChoice_ == i;
      if (sel) {
        juce::ColourGradient gold(gold1, br.getX(), br.getY(), gold3, br.getX(), br.getBottom(), false);
        g.setGradientFill(gold);
        g.fillRoundedRectangle(br, 8.0f * fs);
        g.setColour(hex(0x1A1208));
      } else {
        g.setColour(hex(0x120F0C, 0.8f));
        g.fillRoundedRectangle(br, 8.0f * fs);
        g.setColour(gold2.withAlpha(0.55f));
        g.drawRoundedRectangle(br.reduced(0.5f), 8.0f * fs, 1.0f);
        g.setColour(gold1);
      }
      g.setFont(sans(fs * 15.5f, 0.03f));
      g.drawText(U8(kEngBtns[i]), br, juce::Justification::centred, false);
    }
    g.setColour(textMuted);
    g.setFont(sans(fs * 15.0f, 0.02f));
    g.drawText(U8("播放页左下角「声音从哪里出来」可随时改布局、逐只试音；顶栏 ⚙ 可切换播放方式。"),
               C(48, 462, 764, 26), juce::Justification::centredLeft, true);
  }

  // 底栏按钮
  g.setColour(hairline2);
  g.fillRect(C(48, 508, 764, 1));
  if (onboardStep_ > 0) {
    const auto pb = C(48, 532, 136, 46);
    onboardPrevRect_ = pb.toNearestInt();
    drawGhost(pb, U8("← 上一步"));
  } else {
    onboardPrevRect_ = {};
  }
  g.setColour(textMuted);
  g.setFont(sans(fs * 15.0f, 0.02f));
  g.drawText(U8("Enter 继续 · Esc 跳过"), C(196, 532, 420, 46), juce::Justification::centred, false);
  const auto nb = C(632, 532, 180, 46);
  onboardNextRect_ = nb.toNearestInt();
  static const char* kNextLabels[3] = {"下一步：试音 →", "下一步：完成 →", "开始聆听"};
  drawPrimary(nb, U8(kNextLabels[onboardStep_]));
  if (onboardStep_ == 1) paintOutputDeviceMenu(g, onboardDeviceRect_, fs, sx, sy);
}

void MainComponent::handleEngineeringClick(juce::Point<int> p) {
  if (engBackRect_.contains(p)) { exitEngineering(); return; }
  if (engTabAnalysisRect_.contains(p)) {
    if (engPage_ != 0) { engPage_ = 0; engToast_.clear(); repaint(); }
    return;
  }
  if (engTabMapRect_.contains(p)) {
    if (engPage_ != 1) { engPage_ = 1; engToast_.clear(); repaint(); }
    return;
  }
  if (engPage_ == 1) {
    if (engMapBackRect_.contains(p)) { engPage_ = 0; engToast_.clear(); repaint(); return; }
    if (engMapCsvRect_.contains(p)) { exportChannelMapCsv(); return; }
  }
  // A07 分析页不提供可见的报告导出按钮（PRD §16.5）；诊断日志导出为隐藏快捷键 Ctrl/Cmd+Alt+Shift+D
}

std::vector<MainComponent::EngCheck> MainComponent::computeEngineeringChecks(const ic::MeterFrame& m,
                                                                              const PlayerSnapshot& s) const {
  std::vector<EngCheck> rows;
  if (!s.hasSession) {
    rows.push_back({false, U8("未加载媒体"), U8("等待打开文件")});
    return rows;
  }
  const int n = 12;
  // 1) 有信号通道（RMS > -90 dBFS 视为有信号）
  juce::StringArray dead;
  for (int i = 0; i < n; ++i) {
    const float v = slotRms(m, i);
    if (!std::isfinite(v) || v < -90.0f) dead.add(kChName[i]);
  }
  if (dead.isEmpty()) rows.push_back({false, U8("12 通道全部有信号"), U8("全程")});
  else rows.push_back({true, juce::String(dead.size()) + U8(" 个通道无信号：") + dead.joinIntoString(" / "), U8("实时")});

  // 2) 相关矩阵：反相（r < -0.5）告警，仅统计双方都有信号的通道对
  float worst = 1.0f;
  int wa = -1, wb = -1;
  bool anyPair = false;
  for (int i = 0; i < n; ++i) {
    if (slotRms(m, i) < -90.0f) continue;
    for (int j = i + 1; j < n; ++j) {
      if (slotRms(m, j) < -90.0f) continue;
      const float r = m.correlation(i, j);
      if (!std::isfinite(r)) continue;
      anyPair = true;
      if (r < worst) { worst = r; wa = i; wb = j; }
    }
  }
  if (anyPair && wa >= 0 && wb >= 0) {
    if (worst < -0.5f) {
      rows.push_back({true, juce::String(kChName[wa]) + U8(" 与 ") + kChName[wb] + U8(" 相关系数偏低  ") +
                              juce::String(worst, 2),
                      U8("实时")});
    } else {
      if (std::fabs(worst) < 0.006f) worst = 0.0f; // 避免 “-0.00”
      rows.push_back({false, U8("未发现反相通道（最小 r=") + juce::String(worst, 2) + U8("）"), U8("全程")});
    }
  }

  // 3) 峰值余量（优先 True Peak，缺失时回退采样峰）
  float maxPeak = -200.0f, maxTp = -200.0f;
  for (int i = 0; i < n; ++i) {
    maxPeak = juce::jmax(maxPeak, slotPeak(m, i));
    maxTp = juce::jmax(maxTp, slotTruePeak(m, i));
  }
  const bool useTp = std::isfinite(maxTp) && maxTp > -100.0f;
  const float peakVal = useTp ? maxTp : maxPeak;
  const char* peakUnit = useTp ? " dBTP" : " dBFS";
  if (std::isfinite(peakVal) && peakVal > -100.0f) {
    const float margin = -peakVal;
    if (margin < 3.0f) {
      rows.push_back({true, U8("峰值 ") + juce::String(peakVal, 1) + peakUnit + U8("，动态余量 ") +
                              juce::String(margin, 1) + U8(" dB 偏小"),
                      U8("实时")});
    } else {
      rows.push_back({false, U8("峰值余量 ") + juce::String(margin, 1) + U8(" dB"), U8("全程")});
    }
  }

  // 4) 输出欠载
  if (s.underrunFrames > 0) {
    rows.push_back({true, U8("输出欠载 ") + juce::String(static_cast<juce::int64>(s.underrunFrames)) + U8(" 帧"), U8("全程")});
  } else {
    rows.push_back({false, U8("输出零欠载"), U8("全程")});
  }
  return rows;
}

void MainComponent::paintChannelMap(juce::Graphics& g) {
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  const float sx = w / 1440.0f, sy = h / 900.0f;
  const float fs = juce::jmin(sx, sy);
  auto X = [sx](float v) { return v * sx; };
  auto Y = [sy](float v) { return v * sy; };
  auto R = [=](float x, float y, float ww, float hh) { return juce::Rectangle<float>(X(x), Y(y), ww * sx, hh * sy); };
  const PlayerSnapshot s = engine_.snapshot();

  {
    juce::ColourGradient bg(bgBase, 0.0f, 0.0f, bgDeep, 0.0f, h, false);
    g.setGradientFill(bg);
    g.fillRect(getLocalBounds());
  }

  // ---- 顶栏（与分析页共用，页签切到「通道映射」）----
  {
    g.setColour(hex(0x0D0B09));
    g.fillRect(R(0, 0, 1440, 64));
    g.setColour(hairline);
    g.fillRect(R(0, 64, 1440, 1));
    g.setColour(textGold);
    g.setFont(serif(fs * 14.0f, 0.14f));
    g.drawText(U8("工程模式"), R(32, 14, 110, 36), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(mono(fs * 10.0f, 0.06f));
    juce::String sub = trackName_;
    if (layoutText_.isNotEmpty() && !sub.containsIgnoreCase(layoutText_)) sub += U8("  ·  ") + layoutText_;
    sub += U8("  ·  Engine ") + juce::String(s.engine);
    g.drawText(sub, R(120, 14, 660, 36), juce::Justification::centredLeft, true);
    auto tab = [&](juce::Rectangle<float> rr, const char* label, bool active) {
      g.setColour(active ? textGold : textMuted);
      g.setFont(serif(fs * 11.0f, 0.10f));
      g.drawText(U8(label), rr, juce::Justification::centred, false);
      if (active) {
        g.setColour(gold2);
        g.fillRect(rr.withHeight(2.0f * sy).withY(rr.getBottom() - 2.0f * sy).reduced(16.0f * sx, 0.0f));
      }
    };
    engTabAnalysisRect_ = R(800, 0, 84, 64).toNearestInt();
    engTabMapRect_ = R(884, 0, 112, 64).toNearestInt();
    tab(R(800, 0, 84, 64), "分析", false);
    tab(R(884, 0, 112, 64), "通道映射", true);
#if JUCE_MAC
    const juce::String backHint = U8("Cmd+Shift+E   返回");
#else
    const juce::String backHint = U8("Ctrl+Shift+E   返回");
#endif
    g.setColour(textMuted);
    g.setFont(mono(fs * 10.0f, 0.06f));
    g.drawText(backHint, R(1200, 14, 208, 36), juce::Justification::centredRight, false);
    engBackRect_ = R(1180, 0, 240, 64).toNearestInt();
  }

  // ---- 居中文档卡片（设计画板 A08 980×680，基准 1440×900 居中）----
  const float cx = 230.0f, cy = 110.0f;
  auto C = [=](float x, float y, float ww, float hh) { return R(cx + x, cy + y, ww, hh); };
  fillPanel(g, R(cx, cy, 980, 680), 14.0f * fs, 0.92f);

  g.setColour(textPrimary);
  g.setFont(serif(fs * 24.0f, 0.10f));
  g.drawText(U8("通道映射"), C(48, 56, 340, 34), juce::Justification::centredLeft, false);
  g.setColour(textMuted);
  g.setFont(sans(fs * 10.5f, 0.05f));
  g.drawText(U8("渲染布局 → 分析布局 → 设备输出，三层需一一对应（按规范通道名匹配，不隐式重混）"), C(48, 92, 760, 22),
             juce::Justification::centredLeft, true);
  g.setColour(hairline);
  g.fillRect(C(48, 108, 884, 1));

  // 列标题
  auto colHead = [&](float x, const juce::String& t) {
    g.setColour(textMuted);
    g.setFont(sans(fs * 9.0f, 0.12f));
    g.drawText(t, C(x, 146, 280, 16), juce::Justification::centredLeft, false);
  };
  colHead(48, U8("渲染输出  ") + juce::String(s.renderLayout.empty() ? "-" : s.renderLayout));
  colHead(360, U8("内部分析  ") + juce::String(s.isaLayout.empty() ? "-" : s.isaLayout));
  colHead(672, U8("设备通道  ") + juce::String(s.deviceLayout.empty() ? "-" : s.deviceLayout));

  if (!s.hasSession) {
    g.setColour(textMuted);
    g.setFont(sans(fs * 12.0f, 0.04f));
    g.drawText(U8("未加载媒体：打开文件或进入演示后，这里显示真实的三层通道映射"), C(48, 300, 884, 30),
               juce::Justification::centred, true);
  } else {
    const int rowsN = juce::jmin(12, static_cast<int>(s.renderChNames.size()));
    int unmapped = 0, offset = 0;
    juce::String firstOffset, unmappedNames;
    for (int i = 0; i < rowsN; ++i) {
      const float y = 178.0f + static_cast<float>(i) * 36.0f;
      if (i % 2 == 0) {
        g.setColour(hex(0x100D0B).withAlpha(0.7f));
        g.fillRoundedRectangle(C(40, y - 4, 900, 34), 6.0f * fs);
      }
      const juce::String rn(s.renderChNames[static_cast<size_t>(i)]);
      const int ri = i < static_cast<int>(s.renderToIsa.size()) ? s.renderToIsa[static_cast<size_t>(i)] : -1;
      const int dj = (ri >= 0 && ri < static_cast<int>(s.isaToDevice.size())) ? s.isaToDevice[static_cast<size_t>(ri)] : -1;
      const juce::String isaName = (ri >= 0 && ri < static_cast<int>(s.isaChNames.size()))
                                       ? juce::String(s.isaChNames[static_cast<size_t>(ri)])
                                       : juce::String();
      const juce::String devName = (dj >= 0 && dj < static_cast<int>(s.deviceChNames.size()))
                                       ? juce::String(s.deviceChNames[static_cast<size_t>(dj)])
                                       : juce::String();

      g.setColour(textSecondary);
      g.setFont(mono(fs * 10.0f, 0.04f));
      g.drawText(rn, C(48, y + 2, 44, 22), juce::Justification::centredLeft, false);

      const auto bar = C(96, y + 6, 190, 14);
      g.setColour(hex(0x0A0806));
      g.fillRoundedRectangle(bar, 4.0f * fs);
      if (ri >= 0) {
        g.setColour(channelColour(i % 12).withAlpha(0.24f));
        g.fillRoundedRectangle(bar, 4.0f * fs);
        g.setColour(hairline2);
        g.drawRoundedRectangle(bar.reduced(0.5f), 4.0f * fs, 1.0f);
      }

      g.setColour(gold3);
      g.setFont(mono(fs * 11.0f, 0.02f));
      g.drawText(U8("→"), C(358, y + 2, 18, 22), juce::Justification::centred, false);
      g.setColour(textSecondary);
      g.setFont(mono(fs * 10.0f, 0.04f));
      g.drawText(ri >= 0 ? (U8("ch") + juce::String(ri).paddedLeft('0', 2) + U8(" · ") + isaName)
                         : juce::String(U8("— 静音")),
                 C(388, y + 2, 240, 22), juce::Justification::centredLeft, false);

      g.setColour(gold3);
      g.setFont(mono(fs * 11.0f, 0.02f));
      g.drawText(U8("→"), C(666, y + 2, 18, 22), juce::Justification::centred, false);
      const auto outBox = C(700, y + 2, 120, 22);
      g.setColour(hex(0x141110));
      g.fillRoundedRectangle(outBox, 5.0f * fs);
      g.setColour(hairline);
      g.drawRoundedRectangle(outBox.reduced(0.5f), 5.0f * fs, 1.0f);
      g.setColour(textPrimary);
      g.setFont(mono(fs * 9.0f, 0.04f));
      g.drawText(dj >= 0 ? (U8("OUT ") + juce::String(dj + 1) + U8(" · ") + devName) : juce::String(U8("—")),
                 outBox, juce::Justification::centred, true);

      juce::String status;
      juce::Colour sc = sage;
      bool isWarn = false;
      if (dj < 0) {
        status = ri < 0 ? U8("静音") : U8("未输出");
        isWarn = ri >= 0;
        ++unmapped;
        if (!unmappedNames.isEmpty()) unmappedNames += " / ";
        unmappedNames += rn;
      } else if (devName == rn && dj == i) {
        status = U8("匹配");
      } else {
        status = devName == rn ? U8("偏移") : U8("名称不符");
        isWarn = true;
        ++offset;
        if (firstOffset.isEmpty()) {
          firstOffset = U8("第 ") + juce::String(i + 1) + U8(" 路（") + rn + U8("）映射到设备 ") +
                        juce::String(dj + 1) + U8(" 号口（") + devName + U8("）");
        }
      }
      if (isWarn) sc = hex(0xE0A050);
      g.setColour(sc);
      g.setFont(sans(fs * 9.5f, 0.05f));
      g.drawText(status, C(840, y + 2, 96, 22), juce::Justification::centredLeft, false);
    }

    g.setColour(hairline2.withAlpha(0.4f));
    g.fillRect(C(48, 626, 884, 1));
    juce::String msg;
    juce::Colour mc = sage;
    if (offset > 0) {
      mc = hex(0xE0A050);
      msg = firstOffset + U8("，建议检查通道顺序");
      if (unmapped > 0) msg += U8("；另有 ") + juce::String(unmapped) + U8(" 路未输出");
    } else if (unmapped > 0) {
      mc = hex(0xE0A050);
      msg = juce::String(unmapped) + U8(" 路渲染通道未到达设备（") + unmappedNames +
            U8("；设备布局 ") + juce::String(s.deviceLayout) + U8(" 仅 ") +
            juce::String(s.deviceChannels) + U8(" 通道）");
    } else {
      msg = U8("三层一一对应，全部渲染通道已路由到设备");
    }
    g.setColour(mc);
    g.setFont(sans(fs * 9.5f, 0.04f));
    g.drawText(msg, C(48, 646, 620, 22), juce::Justification::centredLeft, true);

    if (engToast_.isNotEmpty()) {
      g.setColour(gold2);
      g.setFont(mono(fs * 8.5f, 0.02f));
      g.drawText(engToast_, C(48, 600, 620, 20), juce::Justification::centredLeft, true);
    }
  }

  // 底部按钮：导出 CSV（金色）/ 返回分析（幽灵）——均为真实动作
  {
    const auto exp = C(812, 638, 120, 36);
    juce::ColourGradient goldGrad(gold1, exp.getX(), exp.getY(), gold3, exp.getX(), exp.getBottom(), false);
    goldGrad.addColour(0.55, gold2);
    g.setGradientFill(goldGrad);
    g.fillRoundedRectangle(exp, 7.0f * fs);
    g.setColour(hex(0x1A1208));
    g.setFont(sans(fs * 10.5f, 0.08f));
    g.drawText(U8("导出 CSV"), exp, juce::Justification::centred, false);
    engMapCsvRect_ = exp.toNearestInt();

    const auto back = C(690, 638, 110, 36);
    g.setColour(gold2.withAlpha(0.55f));
    g.drawRoundedRectangle(back.reduced(0.5f), 7.0f * fs, 1.0f);
    g.setColour(gold1);
    g.setFont(sans(fs * 10.5f, 0.08f));
    g.drawText(U8("返回分析"), back, juce::Justification::centred, false);
    engMapBackRect_ = back.toNearestInt();
  }
}

void MainComponent::exportChannelMapCsv() {
  const PlayerSnapshot s = engine_.snapshot();
  const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S");
  const auto file = reportDirectory().getChildFile("luminous_channelmap_" + stamp + ".csv");
  juce::String csv;
  csv << "render_index,render_name,isa_index,isa_name,device_index,device_name,status\r\n";
  const int rowsN = static_cast<int>(s.renderChNames.size());
  for (int i = 0; i < rowsN; ++i) {
    const juce::String rn(s.renderChNames[static_cast<size_t>(i)]);
    const int ri = i < static_cast<int>(s.renderToIsa.size()) ? s.renderToIsa[static_cast<size_t>(i)] : -1;
    const int dj = (ri >= 0 && ri < static_cast<int>(s.isaToDevice.size())) ? s.isaToDevice[static_cast<size_t>(ri)] : -1;
    const juce::String isaName = (ri >= 0 && ri < static_cast<int>(s.isaChNames.size()))
                                     ? juce::String(s.isaChNames[static_cast<size_t>(ri)])
                                     : juce::String();
    const juce::String devName = (dj >= 0 && dj < static_cast<int>(s.deviceChNames.size()))
                                     ? juce::String(s.deviceChNames[static_cast<size_t>(dj)])
                                     : juce::String();
    juce::String status;
    if (ri < 0) status = U8("静音");
    else if (dj < 0) status = U8("未输出");
    else if (devName == rn && dj == i) status = U8("匹配");
    else status = devName == rn ? U8("偏移") : U8("名称不符");
    csv << i << "," << csvQuoteFrame(rn) << "," << ri << "," << csvQuoteFrame(isaName) << "," << dj << ","
        << csvQuoteFrame(devName) << "," << csvQuoteFrame(status) << "\r\n";
  }
  if (!file.replaceWithText(csv)) {
    engToast_ = U8("通道映射导出失败：无法写入 ") + file.getFullPathName();
  } else {
    engToast_ = U8("已导出通道映射：") + file.getFileName();
  }
  repaint();
}

void MainComponent::paintEngineering(juce::Graphics& g) {
  if (engPage_ == 1) { paintChannelMap(g); return; }
  const float w = static_cast<float>(getWidth()), h = static_cast<float>(getHeight());
  const float sx = w / 1440.0f, sy = h / 900.0f;
  const float fs = juce::jmin(sx, sy);
  auto X = [sx](float v) { return v * sx; };
  auto Y = [sy](float v) { return v * sy; };
  auto R = [=](float x, float y, float ww, float hh) { return juce::Rectangle<float>(X(x), Y(y), ww * sx, hh * sy); };

  const PlayerSnapshot s = engine_.snapshot();
  const ic::MeterFrame m = engine_.latestSlotMeter();
  const bool live = s.hasSession;

  // 背景
  {
    juce::ColourGradient bg(bgBase, 0.0f, 0.0f, bgDeep, 0.0f, h, false);
    g.setGradientFill(bg);
    g.fillRect(getLocalBounds());
  }

  // ---- 顶栏 64 ----
  {
    g.setColour(hex(0x0D0B09));
    g.fillRect(R(0, 0, 1440, 64));
    g.setColour(hairline);
    g.fillRect(R(0, 64, 1440, 1));
    g.setColour(textGold);
    g.setFont(serif(fs * 14.0f, 0.14f));
    g.drawText(U8("工程模式"), R(32, 14, 110, 36), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.setFont(mono(fs * 10.0f, 0.06f));
    juce::String sub = trackName_;
    if (layoutText_.isNotEmpty() && !sub.containsIgnoreCase(layoutText_)) sub += U8("  ·  ") + layoutText_;
    sub += U8("  ·  Engine ") + juce::String(s.engine);
    g.drawText(sub, R(120, 14, 660, 36), juce::Justification::centredLeft, true);
    // A07/A08 页签
    auto tab = [&](juce::Rectangle<float> rr, const char* label, bool active) {
      g.setColour(active ? textGold : textMuted);
      g.setFont(serif(fs * 11.0f, 0.10f));
      g.drawText(U8(label), rr, juce::Justification::centred, false);
      if (active) {
        g.setColour(gold2);
        g.fillRect(rr.withHeight(2.0f * sy).withY(rr.getBottom() - 2.0f * sy).reduced(16.0f * sx, 0.0f));
      }
    };
    engTabAnalysisRect_ = R(800, 0, 84, 64).toNearestInt();
    engTabMapRect_ = R(884, 0, 112, 64).toNearestInt();
    tab(R(800, 0, 84, 64), "分析", true);
    tab(R(884, 0, 112, 64), "通道映射", false);
#if JUCE_MAC
    const juce::String backHint = U8("Cmd+Shift+E   返回");
#else
    const juce::String backHint = U8("Ctrl+Shift+E   返回");
#endif
    g.drawText(backHint, R(1200, 14, 208, 36), juce::Justification::centredRight, false);
    engBackRect_ = R(1180, 0, 240, 64).toNearestInt();
  }

  // ---- 左：通道电平 card(24,88,300,788) ----
  fillPanel(g, R(24, 88, 300, 788), fs * 12.0f, 0.55f);
  g.setColour(textPrimary);
  g.setFont(serif(fs * 13.0f, 0.10f));
  g.drawText(U8("通道电平"), R(48, 104, 240, 24), juce::Justification::centredLeft, false);
  for (int i = 0; i < 12; ++i) {
    const float y = 150.0f + static_cast<float>(i) * 56.0f;
    g.setColour(textSecondary);
    g.setFont(mono(fs * 10.0f, 0.02f));
    g.drawText(kChName[i], R(48, y, 34, 24), juce::Justification::centredLeft, false);
    const auto track = R(84, y + 4, 150, 10);
    g.setColour(hex(0x100D0B));
    g.fillRoundedRectangle(track, track.getHeight() * 0.5f);
    const float db = live ? rmsDb_[static_cast<size_t>(i)] : -60.0f;
    const float frac = juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 60.0f);
    if (frac > 0.001f) {
      g.setColour(channelColour(i).withAlpha(0.92f));
      g.fillRoundedRectangle(track.withWidth(track.getWidth() * frac), track.getHeight() * 0.5f);
    }
    // 参考线：-6 dBFS（映射区间的 90% 处）
    g.setColour(textPrimary.withAlpha(0.35f));
    g.fillRect(X(84.0f + 150.0f * 0.9f), Y(y + 1), 1.0f, Y(17) - Y(1));
    g.setColour(textMuted);
    g.setFont(mono(fs * 9.0f, 0.02f));
    g.drawText(live ? fmtDbValue(db) : juce::String(U8("−∞")), R(240, y, 76, 24), juce::Justification::centredRight, false);
  }

  // ---- 中上：通道相关矩阵 card(348,88,604,470) ----
  fillPanel(g, R(348, 88, 604, 470), fs * 12.0f, 0.55f);
  g.setColour(textPrimary);
  g.setFont(serif(fs * 13.0f, 0.10f));
  g.drawText(U8("通道相关矩阵"), R(372, 104, 300, 24), juce::Justification::centredLeft, false);
  {
    const float gx = 410.0f, gy = 150.0f, cell = 24.0f;
    g.setFont(mono(fs * 7.5f, 0.02f));
    for (int i = 0; i < 12; ++i) {
      g.setColour(textMuted);
      const juce::String nm(kChName[i]);
      g.drawText(nm, R(gx + static_cast<float>(i) * cell - 4.0f, gy - 16.0f, cell + 8.0f, 12.0f),
                 juce::Justification::centred, false);
      g.drawText(nm, R(gx - 38.0f, gy + static_cast<float>(i) * cell, 30.0f, cell - 3.0f),
                 juce::Justification::centredRight, false);
    }
    for (int i = 0; i < 12; ++i) {
      for (int j = 0; j < 12; ++j) {
        const auto cellRect = R(gx + static_cast<float>(j) * cell, gy + static_cast<float>(i) * cell, cell - 3.0f, cell - 3.0f);
        const float rad = juce::jmax(2.0f, 3.0f * fs);
        if (i == j) {
          juce::ColourGradient diag(gold1.withAlpha(0.95f), cellRect.getX(), cellRect.getY(), gold3.withAlpha(0.90f),
                                    cellRect.getX(), cellRect.getBottom(), false);
          g.setGradientFill(diag);
          g.fillRoundedRectangle(cellRect, rad);
        } else {
          const float r = live ? m.correlation(i, j) : 0.0f;
          juce::Colour c;
          if (live && r <= -0.5f) c = danger.withAlpha(0.80f);       // 反相告警
          else if (live && r >= 0.75f) c = hex(0x9A7442);
          else if (live && r >= 0.4f) c = hex(0x574327);
          else if (live && r < 0.0f) c = hex(0x241C15);
          else c = hex(0x2A2218);
          g.setColour(c);
          g.fillRoundedRectangle(cellRect, rad);
        }
      }
    }
    // 图例
    g.setColour(textMuted);
    g.setFont(sans(fs * 9.0f, 0.06f));
    g.drawText(U8("r < -0.5 反相告警   ·   对角线恒为 1   ·   暖色为同相"), R(372, 498, 556, 20),
               juce::Justification::centredLeft, false);
  }

  // ---- 中下：响度与声场 card(348,574,604,302) ----
  fillPanel(g, R(348, 574, 604, 302), fs * 12.0f, 0.55f);
  g.setColour(textPrimary);
  g.setFont(serif(fs * 13.0f, 0.10f));
  g.drawText(U8("响度与声场"), R(372, 590, 260, 24), juce::Justification::centredLeft, false);
  {
    float maxPeak = -200.0f;
    for (int i = 0; i < 12; ++i) maxPeak = juce::jmax(maxPeak, slotTruePeak(m, i));
    const bool lraOk = live && std::isfinite(m.lra);
    struct Row { const char* k; juce::String v; };
    const Row rows[5] = {
        {"Momentary", live ? fmtLufsValue(m.lufsM, "LUFS") : juce::String(U8("—"))},
        {"Short-term", live ? fmtLufsValue(m.lufsS, "LUFS") : juce::String(U8("—"))},
        {"Integrated", live ? fmtLufsValue(m.lufsI, "LUFS") : juce::String(U8("—"))},
        {"True Peak", (live && std::isfinite(maxPeak) && maxPeak > -100.0f) ? juce::String(maxPeak, 1) + " dBTP" : juce::String(U8("—"))},
        {"LRA", lraOk ? juce::String(m.lra, 1) + " LU" : juce::String(U8("—"))},
    };
    for (int i = 0; i < 5; ++i) {
      const float y = 638.0f + static_cast<float>(i) * 38.0f;
      g.setColour(textMuted);
      g.setFont(sans(fs * 10.0f, 0.06f));
      g.drawText(rows[i].k, R(372, y, 150, 24), juce::Justification::centredLeft, false);
      g.setColour(textPrimary);
      g.setFont(mono(fs * 12.0f, 0.02f));
      g.drawText(rows[i].v, R(430, y, 130, 24), juce::Justification::centredRight, false);
      if (i < 4) {
        g.setColour(hairline2.withAlpha(0.7f));
        g.fillRect(R(372, y + 24, 188, 1));
      }
    }

    // 右半：扩散度 + 声场重心方向
    const float diff = live ? m.diffuseness : 0.0f;
    g.setColour(textMuted);
    g.setFont(sans(fs * 10.0f, 0.06f));
    g.drawText(U8("扩散度"), R(700, 636, 160, 20), juce::Justification::centredLeft, false);
    g.setColour(gold1);
    g.setFont(mono(fs * 38.0f, 0.02f));
    g.drawText(live ? juce::String(diff, 2) : juce::String(U8("—")), R(700, 656, 220, 50), juce::Justification::centredLeft, false);

    juce::String dirText = U8("方位 — / 仰角 —");
    const float ex = m.energy[0], ey = m.energy[1], ez = m.energy[2];
    if (live) {
      const float mag = std::sqrt(ex * ex + ey * ey + ez * ez);
      if (mag > 1e-4f) { // 避免静音/数值噪声时把 1e-6° 当成方向显示
        const float horiz = std::sqrt(ex * ex + ey * ey);
        const float az = std::atan2(ex, ey) * 180.0f / kPi; // x=右, y=前 → 0° 正前，正右为正
        const float el = std::atan2(ez, horiz) * 180.0f / kPi;
        const int azDeg = static_cast<int>(std::lround(az));
        const int elDeg = static_cast<int>(std::lround(el));
        dirText = U8("方位 ") + juce::String(azDeg) + U8("° / 仰角 ") + (elDeg >= 0 ? "+" : "") + juce::String(elDeg) + U8("°");
      }
    }
    g.setColour(textSecondary);
    g.setFont(mono(fs * 10.0f, 0.02f));
    g.drawText(dirText, R(700, 716, 240, 20), juce::Justification::centredLeft, false);

    juce::String feel;
    juce::Colour feelColour = textMuted;
    if (!live) { feel = U8("等待播放数据"); }
    else if (diff >= 0.6f) { feel = U8("空间扩散充分，包围感强"); feelColour = sage; }
    else if (diff >= 0.3f) { feel = U8("立体感良好，前后层次清晰"); feelColour = sage; }
    else if (diff > 0.05f) { feel = U8("声场偏集中，离散度较低"); feelColour = gold2; }
    else { feel = U8("近乎单点声源或静音"); feelColour = textMuted; }
    g.setColour(feelColour);
    g.setFont(sans(fs * 10.0f, 0.04f));
    g.drawText(feel, R(700, 742, 240, 20), juce::Justification::centredLeft, false);

    // M4：二阶 HOA 9 系数（ACN/N3D；不越过 ic::MeterFrame 契约）
    {
      g.setColour(textMuted);
      g.setFont(sans(fs * 9.0f, 0.04f));
      g.drawText(U8("HOA 二阶（ACN/N3D）"), R(700, 764, 240, 16), juce::Justification::centredLeft, false);
      const bool hoaNonZero = live && [&] {
        for (int i = 0; i < 9; ++i) if (std::fabs(m.hoa[i]) > 1e-6f) return true;
        return false;
      }();
      auto f3 = [](float v) {
        if (std::fabs(v) < 0.0005f) v = 0.0f; // 避免显示 -0.000
        return juce::String::formatted("%.3f", static_cast<double>(v));
      };
      g.setColour(textSecondary);
      g.setFont(mono(fs * 8.5f, 0.01f));
      if (hoaNonZero) {
        g.drawText("W " + f3(m.hoa[0]) + "  Y " + f3(m.hoa[1]) + "  Z " + f3(m.hoa[2]),
                   R(700, 780, 244, 14), juce::Justification::centredLeft, true);
        g.drawText("X " + f3(m.hoa[3]) + "  XY " + f3(m.hoa[4]) + "  YZ " + f3(m.hoa[5]),
                   R(700, 793, 244, 14), juce::Justification::centredLeft, true);
        g.drawText("Z2 " + f3(m.hoa[6]) + "  XZ " + f3(m.hoa[7]) + "  X2-Y2 " + f3(m.hoa[8]),
                   R(700, 806, 244, 14), juce::Justification::centredLeft, true);
        g.setColour(textMuted);
        g.drawText(U8("坐标：X 前 / Y 左 / Z 上"), R(700, 820, 244, 14), juce::Justification::centredLeft, true);
      } else {
        g.drawText(U8("— 等待声场数据"), R(700, 780, 244, 14), juce::Justification::centredLeft, false);
      }
    }

    // 诊断报告导出为隐藏调试功能（Ctrl/Cmd+Alt+Shift+D），不在此绘制面向用户的导出按钮（PRD §16.5）
    if (engToast_.isNotEmpty()) {
      g.setColour(gold2);
      g.setFont(mono(fs * 9.0f, 0.02f));
      g.drawText(engToast_, R(372, 842, 556, 20), juce::Justification::centredRight, true);
    }
  }

  // ---- 右栏 card(976,88,440,788)：检查结果 / 内容信息 / 处理状态 ----
  fillPanel(g, R(976, 88, 440, 788), fs * 12.0f, 0.55f);
  g.setColour(textPrimary);
  g.setFont(serif(fs * 13.0f, 0.10f));
  g.drawText(U8("检查结果"), R(1000, 104, 260, 24), juce::Justification::centredLeft, false);
  {
    const auto checks = computeEngineeringChecks(m, s);
    const float rowH = 72.0f, stride = 82.0f;
    const int maxRows = 5; // 下方 440 处开始「内容信息」，最多显示 5 条
    for (int i = 0; i < juce::jmin(static_cast<int>(checks.size()), maxRows); ++i) {
      const float y = 140.0f + static_cast<float>(i) * stride;
      const auto rr = R(1000, y, 392, rowH);
      g.setColour(hex(0x141110));
      g.fillRoundedRectangle(rr, 10.0f * fs);
      g.setColour(hairline);
      g.drawRoundedRectangle(rr.reduced(0.5f), 10.0f * fs, 1.0f);
      g.setColour(checks[static_cast<size_t>(i)].warn ? hex(0xE0A050) : hex(0x7FB07A));
      g.fillEllipse(X(1024) - 4.0f * fs, Y(y + 36.0f) - 4.0f * fs, 8.0f * fs, 8.0f * fs);
      g.setColour(textPrimary);
      g.setFont(sans(fs * 11.0f, 0.03f));
      g.drawText(checks[static_cast<size_t>(i)].text, R(1042, y + 14, 334, 24), juce::Justification::centredLeft, true);
      g.setColour(textMuted);
      g.setFont(mono(fs * 9.0f, 0.02f));
      g.drawText(checks[static_cast<size_t>(i)].ts, R(1042, y + 40, 334, 18), juce::Justification::centredLeft, false);
    }
  }
  // 内容信息
  {
    g.setColour(textMuted);
    g.setFont(sans(fs * 11.0f, 0.14f));
    g.drawText(U8("内容信息"), R(1000, 556, 260, 20), juce::Justification::centredLeft, false);
    struct Pair { juce::String k; juce::String v; };
    const Pair pairs[5] = {
        {U8("容器"), containerText_},
        {U8("音频"), codecText_},
        {U8("布局"), layoutText_},
        {U8("时长"), fmtTime(durSec_)},
        {U8("位置"), fmtTime(posSec_) + U8(" / ") + fmtTime(durSec_)},
    };
    for (int i = 0; i < 5; ++i) {
      const float y = 586.0f + static_cast<float>(i) * 32.0f;
      g.setColour(textMuted);
      g.setFont(sans(fs * 10.0f, 0.02f));
      g.drawText(pairs[i].k, R(1000, y, 80, 20), juce::Justification::centredLeft, false);
      g.setColour(textSecondary);
      g.setFont(mono(fs * 10.0f, 0.02f));
      g.drawText(pairs[i].v, R(1076, y, 320, 20), juce::Justification::centredLeft, true);
    }
    g.setColour(hairline.withAlpha(0.55f));
    g.fillRect(R(1000, 752, 392, 1));
    g.setColour(textMuted);
    g.setFont(sans(fs * 11.0f, 0.14f));
    g.drawText(U8("处理状态"), R(1000, 766, 260, 20), juce::Justification::centredLeft, false);
    g.setColour(s.underrunFrames == 0 ? sage : gold2);
    g.setFont(mono(fs * 10.0f, 0.02f));
    g.drawText(U8("ISA 10 ms 帧  ·  欠载 ") + juce::String(static_cast<juce::int64>(s.underrunFrames)) + U8(" 帧"),
               R(1000, 794, 392, 18), juce::Justification::centredLeft, false);
    g.setColour(textMuted);
    g.drawText(U8("会话 ") + stateText_ + U8("  ·  ") + juce::String(s.renderChannels) + U8("ch 渲染 → ") +
                   juce::String(s.deviceChannels) + U8("ch 设备  ·  延迟 ") +
                   juce::String(s.latencyFrames * 1000.0 / (s.deviceSampleRate > 0 ? s.deviceSampleRate : 48000), 1) +
                   U8(" ms"),
               R(1000, 816, 392, 18), juce::Justification::centredLeft, false);
    g.drawText(U8("置信度 · 实时指标来自 Session 分析线程"), R(1000, 838, 392, 16), juce::Justification::centredLeft, false);
  }

  // ---- 底部状态条 32 ----
  {
    g.setColour(hex(0x0D0B09));
    g.fillRect(R(0, 868, 1440, 32));
    g.setColour(hairline.withAlpha(0.8f));
    g.fillRect(R(0, 868, 1440, 1));
    g.setColour(textMuted);
    g.setFont(mono(fs * 10.0f, 0.02f));
    juce::String left = U8("Engine ") + juce::String(s.engine) + U8("  ·  ") + layoutText_ + U8("  ·  ") +
                        juce::String::fromUTF8(s.deviceName.c_str());
    g.drawText(left, R(24, 874, 900, 22), juce::Justification::centredLeft, false);
    g.drawText(U8("指标 100 fps"), R(1100, 874, 316, 22), juce::Justification::centredRight, false);
  }
}

juce::File MainComponent::reportDirectory() const {
  auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                 .getChildFile("LuminousPlayer")
                 .getChildFile("reports");
  dir.createDirectory();
  return dir;
}

void MainComponent::exportDiagnosticReport() {
  const PlayerSnapshot s = engine_.snapshot();
  const ic::MeterFrame m = engine_.latestSlotMeter();
  const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S");
  const auto file = reportDirectory().getChildFile("luminous_diagnostics_" + stamp + ".json");

  auto str = [](const std::string& v) { return juce::String::fromUTF8(v.c_str()); };
  auto numOrNull = [](float v) -> juce::var {
    if (!std::isfinite(v) || v <= -200.0f) return juce::var();
    return juce::var(static_cast<double>(v));
  };

  juce::var root(new juce::DynamicObject());
  auto* o = root.getDynamicObject();
  o->setProperty("generator", "Luminous Player (Windows dev build)");
  o->setProperty("reportType", "diagnostic-log");
  o->setProperty("exportedAt", juce::Time::getCurrentTime().toISO8601(true));
  o->setProperty("trigger", "A07 hidden shortcut Ctrl/Cmd+Alt+Shift+D");

  // ---- 文件解析/探针信息 ----
  {
    juce::var media(new juce::DynamicObject());
    auto* md = media.getDynamicObject();
    md->setProperty("track", str(s.trackName));
    md->setProperty("path", str(s.mediaPath));
    md->setProperty("container", str(s.containerText));
    md->setProperty("formatName", str(s.formatName));
    md->setProperty("formatLongName", str(s.formatLongName));
    md->setProperty("codec", str(s.codecText));
    md->setProperty("codecName", str(s.audioCodecName));
    md->setProperty("profile", str(s.audioProfile));
    md->setProperty("codecTag", str(s.audioCodecTag));
    md->setProperty("layoutName", str(s.sourceLayout));
    md->setProperty("audioStreamIndex", s.audioStreamIndex);
    md->setProperty("sampleRate", s.sourceSampleRate);
    md->setProperty("channels", s.sourceChannels);
    md->setProperty("durationSec", s.durationSec);
    md->setProperty("hasJOC", s.hasJOC);
    md->setProperty("jocComplexityIndex", s.jocComplexityIndex);
    juce::var jocEvidence(new juce::DynamicObject());
    auto* je = jocEvidence.getDynamicObject();
    je->setProperty("bitstreamChecked", s.jocBitstreamChecked);
    je->setProperty("bitstreamJoc", s.jocBitstreamJoc);
    je->setProperty("dec3Present", s.jocDec3Present);
    je->setProperty("dec3Joc", s.jocDec3Joc);
    je->setProperty("crossVerified", s.jocCrossVerified);
    md->setProperty("jocEvidence", jocEvidence);
    o->setProperty("media", media);
  }

  // ---- 解码器/JOC 渲染日志 ----
  {
    juce::var joc(new juce::DynamicObject());
    auto* jd = joc.getDynamicObject();
    juce::String backend = "none";
    if (s.demo) backend = "mock-signal";
    else if (s.jocMode == "openjoc") backend = "openjoc";
    else if (s.jocMode == "bed-fallback") backend = "ffmpeg-bed-fallback";
    else if (s.hasSession) backend = "ffmpeg";
    jd->setProperty("mode", str(s.jocMode));
    jd->setProperty("message", str(s.jocMessage));
    jd->setProperty("backend", backend);
    jd->setProperty("openjocExe", str(s.jocOpenjocExe));
    jd->setProperty("ffmpegExe", str(s.jocFfmpegExe));
    jd->setProperty("renderMode", str(s.jocRenderMode));
    jd->setProperty("renderSummary", str(s.jocRenderSummary));
    jd->setProperty("cachePath", str(s.jocCachePath));
    jd->setProperty("fromCache", s.jocFromCache);
    jd->setProperty("sanitized", s.jocSanitized);
    jd->setProperty("realtime", s.jocRealtime);
    jd->setProperty("skippedAccessUnits", s.jocSkippedAccessUnits);
    jd->setProperty("error", str(s.jocError));
    jd->setProperty("renderLog", str(s.jocRenderLog));
    o->setProperty("joc", joc);
  }

  // ---- 播放/引擎/输出设备状态 ----
  {
    juce::var pb(new juce::DynamicObject());
    auto* pd = pb.getDynamicObject();
    const char* pref = s.enginePref == ic::EnginePreference::Auto
                           ? "auto"
                           : (s.enginePref == ic::EnginePreference::Immersive ? "immersive" : "system");
    pd->setProperty("hasSession", s.hasSession);
    pd->setProperty("demo", s.demo);
    pd->setProperty("state", str(s.stateText));
    pd->setProperty("engine", str(s.engine));
    pd->setProperty("engineReason", str(s.engineReason));
    pd->setProperty("enginePreference", pref);
    pd->setProperty("renderLayout", str(s.renderLayout));
    pd->setProperty("renderChannels", s.renderChannels);
    pd->setProperty("deviceName", str(s.deviceName));
    pd->setProperty("deviceLayout", str(s.deviceLayout));
    pd->setProperty("deviceChannels", s.deviceChannels);
    pd->setProperty("deviceSampleRate", s.deviceSampleRate);
    pd->setProperty("latencyFrames", s.latencyFrames);
    pd->setProperty("underrunFrames", static_cast<juce::int64>(s.underrunFrames));
    pd->setProperty("allRouted", s.allRouted);
    pd->setProperty("positionSec", posSec_);
    pd->setProperty("durationSec", durSec_);
    pd->setProperty("error", str(s.error));
    pd->setProperty("hint", str(s.hint));
    o->setProperty("playback", pb);
  }

  // ---- M9 工程文件与标记 ----
  {
    juce::var proj(new juce::DynamicObject());
    auto* pj = proj.getDynamicObject();
    pj->setProperty("hasProject", hasProject_);
    pj->setProperty("projectPath", projectPath_);
    pj->setProperty("name", juce::String::fromUTF8(project_.name.c_str()));
    pj->setProperty("mediaHash", juce::String::fromUTF8(project_.mediaHash.c_str()));
    pj->setProperty("warning", projectWarning_);
    juce::Array<juce::var> markersArr;
    for (const auto& mk : projectMarkers_) {
      juce::var mv(new juce::DynamicObject());
      mv.getDynamicObject()->setProperty("t", mk.t);
      mv.getDynamicObject()->setProperty("note", juce::String::fromUTF8(mk.note.c_str()));
      markersArr.add(mv);
    }
    pj->setProperty("markers", juce::var(markersArr));
    o->setProperty("project", proj);
  }

  // ---- 当前帧指标（附录，不是本报告的主体）----
  {
    juce::var metrics(new juce::DynamicObject());
    juce::var loud(new juce::DynamicObject());
    loud.getDynamicObject()->setProperty("momentaryLufs", numOrNull(m.lufsM));
    loud.getDynamicObject()->setProperty("shortTermLufs", numOrNull(m.lufsS));
    loud.getDynamicObject()->setProperty("integratedLufs", numOrNull(m.lufsI));
    float maxPeak = -200.0f, maxTp = -200.0f;
    for (int i = 0; i < 12; ++i) {
      maxPeak = juce::jmax(maxPeak, slotPeak(m, i));
      maxTp = juce::jmax(maxTp, slotTruePeak(m, i));
    }
    loud.getDynamicObject()->setProperty("maxPeakDb", numOrNull(maxPeak));
    loud.getDynamicObject()->setProperty("truePeakDb", numOrNull(maxTp));
    loud.getDynamicObject()->setProperty("lraLu", std::isfinite(m.lra) ? juce::var(static_cast<double>(m.lra)) : juce::var());
    metrics.getDynamicObject()->setProperty("loudness", loud);

    juce::var spatial(new juce::DynamicObject());
    spatial.getDynamicObject()->setProperty("diffuseness",
                                            s.hasSession ? juce::var(static_cast<double>(m.diffuseness)) : juce::var());
    juce::Array<juce::var> energyArr;
    for (int a = 0; a < 3; ++a) energyArr.add(static_cast<double>(m.energy[a]));
    spatial.getDynamicObject()->setProperty("energy", juce::var(energyArr));
    const float ex = m.energy[0], ey = m.energy[1], ez = m.energy[2];
    const float horiz = std::sqrt(ex * ex + ey * ey);
    if (s.hasSession && (horiz > 1e-9f || std::fabs(ez) > 1e-9f)) {
      spatial.getDynamicObject()->setProperty("azimuthDeg", std::atan2(ex, ey) * 180.0 / static_cast<double>(kPi));
      spatial.getDynamicObject()->setProperty("elevationDeg",
                                              std::atan2(ez, horiz) * 180.0 / static_cast<double>(kPi));
    }
    juce::Array<juce::var> hoaArr;
    hoaArr.add("W"); hoaArr.add("Y"); hoaArr.add("Z"); hoaArr.add("X");
    hoaArr.add("XY"); hoaArr.add("YZ"); hoaArr.add("Z2"); hoaArr.add("XZ"); hoaArr.add("X2-Y2");
    juce::Array<juce::var> hoaValArr;
    for (int i = 0; i < 9; ++i) hoaValArr.add(static_cast<double>(m.hoa[i]));
    juce::var hoaObj(new juce::DynamicObject());
    hoaObj.getDynamicObject()->setProperty("order", 2);
    hoaObj.getDynamicObject()->setProperty("normalization", "N3D");
    hoaObj.getDynamicObject()->setProperty("orderLabels", juce::var(hoaArr));
    hoaObj.getDynamicObject()->setProperty("values", juce::var(hoaValArr));
    spatial.getDynamicObject()->setProperty("hoa", hoaObj);
    metrics.getDynamicObject()->setProperty("spatial", spatial);

    juce::Array<juce::var> chArr;
    for (int i = 0; i < 12; ++i) {
      juce::var ch(new juce::DynamicObject());
      ch.getDynamicObject()->setProperty("slot", i);
      ch.getDynamicObject()->setProperty("name", juce::String(kChName[i]));
      ch.getDynamicObject()->setProperty("rmsDb", numOrNull(slotRms(m, i)));
      ch.getDynamicObject()->setProperty("peakDb", numOrNull(slotPeak(m, i)));
      ch.getDynamicObject()->setProperty("truePeakDb", numOrNull(slotTruePeak(m, i)));
      chArr.add(ch);
    }
    metrics.getDynamicObject()->setProperty("channels", juce::var(chArr));

    juce::Array<juce::var> matArr;
    for (int i = 0; i < 12; ++i) {
      juce::Array<juce::var> rowArr;
      for (int j = 0; j < 12; ++j) rowArr.add(s.hasSession ? static_cast<double>(m.correlation(i, j)) : 0.0);
      matArr.add(juce::var(rowArr));
    }
    metrics.getDynamicObject()->setProperty("correlationMatrix", juce::var(matArr));

    juce::Array<juce::var> checksArr;
    for (const auto& c : computeEngineeringChecks(m, s)) {
      juce::var cv(new juce::DynamicObject());
      cv.getDynamicObject()->setProperty("level", c.warn ? "warn" : "ok");
      cv.getDynamicObject()->setProperty("text", c.text);
      cv.getDynamicObject()->setProperty("scope", c.ts);
      checksArr.add(cv);
    }
    metrics.getDynamicObject()->setProperty("checks", juce::var(checksArr));
    o->setProperty("metrics", metrics);
  }

  if (!file.replaceWithText(juce::JSON::toString(root, false))) { // false = 多行缩进
    engToast_ = U8("诊断报告导出失败：无法写入 ") + file.getFullPathName();
  } else {
    engToast_ = U8("已导出诊断报告：") + file.getFileName();
    appendLog(U8("诊断"), U8("导出诊断 JSON：") + file.getFileName());
  }
  repaint();
}

// ---------------- M14 诊断：本地滚动日志 / 一键打包 zip ----------------
juce::File MainComponent::logsDirectory() const {
#if JUCE_MAC
  auto dir = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Library/Logs/LuminousPlayer");
#else
  auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                 .getChildFile("LuminousPlayer").getChildFile("logs");
#endif
  dir.createDirectory();
  return dir;
}

void MainComponent::appendLog(const juce::String& module, const juce::String& event) {
  // PRD §6.14：本地按天滚动，保留 7 天，默认 info；严禁记录文件内容、严禁联网上传
  const auto dir = logsDirectory();
  const auto now = juce::Time::getCurrentTime();
  // 清理超过 7 天的旧日志
  for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "luminous_*.log")) {
    if (now.toMilliseconds() - f.getLastModificationTime().toMilliseconds() > 7LL * 24 * 3600 * 1000)
      f.deleteFile();
  }
  const auto file = dir.getChildFile("luminous_" + now.formatted("%Y-%m-%d") + ".log");
  const juce::String line = "[" + now.formatted("%Y-%m-%d %H:%M:%S") + "] " + module + "|ui|" +
                            (durSec_ > 0.0 ? fmtTime(posSec_) : juce::String("-")) + "|" + event + "\n";
  file.appendText(line);
}

juce::File MainComponent::exportDiagnosticZip() {
  // 先导出最新 JSON 诊断（含探针/解码/渲染日志）
  exportDiagnosticReport();
  const auto stamp = juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S");
  const auto zipFile = reportDirectory().getChildFile("luminous_diag_bundle_" + stamp + ".zip");
  const auto s = engine_.snapshot();
  const auto snapFile = reportDirectory().getChildFile("luminous_snapshot_" + stamp + ".txt");

  juce::String snap;
  snap << "Luminous Player diagnostic snapshot\n";
  snap << "generatedAt: " << juce::Time::getCurrentTime().toISO8601(true) << "\n";
  snap << "os: " << juce::SystemStats::getOperatingSystemName() << "\n";
  snap << "deviceName: " << juce::String::fromUTF8(s.deviceName.c_str()) << "\n";
  snap << "deviceUid: " << juce::String::fromUTF8(s.deviceUid.c_str()) << "\n";
  snap << "deviceChannels: " << s.deviceChannels << " sampleRate: " << s.deviceSampleRate << "\n";
  snap << "renderLayout: " << juce::String::fromUTF8(s.renderLayout.c_str()) << " renderChannels: " << s.renderChannels << "\n";
  snap << "targetLayout: " << juce::String::fromUTF8(s.targetLayout.c_str()) << " targetChannels: " << s.targetChannels << "\n";
  const auto ep = engine_.enginePreference();
  snap << "engine: " << juce::String(s.engine) << " enginePref: "
       << (ep == ic::EnginePreference::Immersive ? "immersive" : (ep == ic::EnginePreference::System ? "system" : "auto")) << "\n";
  snap << "targetLayoutPreset: " << juce::String(engine_.targetLayoutPreset()) << "\n";
  snap << "state: " << juce::String(s.stateText) << " error: " << juce::String::fromUTF8(s.error.c_str()) << "\n";
  snap << "jocMode: " << juce::String(s.jocMode) << " renderMode: " << juce::String(s.jocRenderMode) << "\n";
  snap << "jocSummary: " << juce::String::fromUTF8(s.jocRenderSummary.c_str()) << "\n";
  snap << "underrunFrames: " << static_cast<juce::int64>(s.underrunFrames) << "\n";
  snapFile.replaceWithText(snap);

  juce::ZipFile::Builder zip;
  int count = 0;
  for (const auto& f : logsDirectory().findChildFiles(juce::File::findFiles, false, "luminous_*.log")) {
    zip.addFile(f, 6, "logs/" + f.getFileName());
    ++count;
  }
  // 附上最近一次诊断 JSON（本次 exportDiagnosticReport 已写入 reports 目录，取最新修改的一个）
  auto reports = reportDirectory().findChildFiles(juce::File::findFiles, false, "luminous_diagnostics_*.json");
  reports.sort();
  if (!reports.isEmpty()) {
    auto latest = reports[0];
    for (const auto& r : reports)
      if (r.getLastModificationTime() > latest.getLastModificationTime()) latest = r;
    zip.addFile(latest, 6, "diagnostics/" + latest.getFileName());
    ++count;
  }
  zip.addFile(snapFile, 6, "snapshot/" + snapFile.getFileName());
  ++count;

  juce::FileOutputStream out(zipFile);
  if (!out.openedOk()) {
    engToast_ = U8("诊断打包失败：无法写入 ") + zipFile.getFullPathName();
    repaint();
    return {};
  }
  const bool ok = zip.writeToStream(out, nullptr);
  out.flush();
  if (ok) {
    engToast_ = U8("已打包诊断：") + zipFile.getFileName() + U8("（") + juce::String(count) + U8(" 项）");
    appendLog(U8("诊断"), U8("导出诊断 zip：") + zipFile.getFileName());
  } else {
    engToast_ = U8("诊断打包失败：") + zipFile.getFileName();
  }
  repaint();
  return ok ? zipFile : juce::File{};
}

void MainComponent::paintSphere(juce::Graphics& g, juce::Rectangle<float> area) {
  const float w = area.getWidth(), h = area.getHeight();
  const float cx = area.getCentreX(), cy = area.getCentreY() - h * 0.02f;
  const float r = juce::jmin(w, h) * 0.29f; // PRD §7.6：min(中区宽, 可用高) × 0.29

  // 外发光（径向渐变叠层）
  {
    const float gr = r * 1.9f;
    juce::ColourGradient glow(gold2.withAlpha(0.16f), cx, cy, gold2.withAlpha(0.0f), cx, cy + gr, true);
    glow.addColour(0.45, gold3.withAlpha(0.07f));
    g.setGradientFill(glow);
    g.fillEllipse(cx - gr, cy - gr, gr * 2, gr * 2);
  }

  // 地面倒影椭圆 ry = r × 0.10
  {
    const float ry = r * 0.10f;
    const float footY = cy + r * 1.06f;
    juce::ColourGradient shadow(gold2.withAlpha(0.20f), cx, footY, gold2.withAlpha(0.0f), cx + r * 1.15f, footY, false);
    shadow.addColour(0.4, gold3.withAlpha(0.06f));
    g.setColour(hex(0x000000, 0.35f));
    g.fillEllipse(cx - r * 1.10f, footY - ry, r * 2.20f, ry * 2.0f);
    g.setGradientFill(shadow);
    g.fillEllipse(cx - r * 1.10f, footY - ry, r * 2.20f, ry * 2.0f);
    g.setColour(gold3.withAlpha(0.25f));
    g.drawEllipse(cx - r * 1.10f, footY - ry, r * 2.20f, ry * 2.0f, 1.0f);
  }

  // 球体本体：左上高光 → 暗部
  {
    juce::ColourGradient body(gold2.withAlpha(0.42f), cx - r * 0.35f, cy - r * 0.42f, hex(0x0B0907), cx + r * 0.25f, cy + r * 0.55f, true);
    body.addColour(0.35, gold4.withAlpha(0.55f));
    body.addColour(0.72, hex(0x120E0B));
    g.setGradientFill(body);
    g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
    g.setColour(gold1.withAlpha(0.55f));
    g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 1.0f);
    // 经纬参考线
    g.setColour(gold1.withAlpha(0.08f));
    g.drawEllipse(cx - r, cy - r * 0.42f, r * 2.0f, r * 0.84f, 1.0f);
    g.drawEllipse(cx - r * 0.42f, cy - r, r * 0.84f, r * 2.0f, 1.0f);
    // 核心光点
    juce::ColourGradient core(gold1.withAlpha(0.85f), cx, cy - r * 0.18f, gold1.withAlpha(0.0f), cx, cy - r * 0.18f + r * 0.55f, true);
    g.setGradientFill(core);
    g.fillEllipse(cx - r * 0.5f, cy - r * 0.18f - r * 0.5f, r, r);
  }

  // 12 条射线：长度按通道 RMS 映射（-60…0 dB → 0…1）
  g.saveState();
  g.reduceClipRegion(area.toNearestInt());
  for (int i = 0; i < 12; ++i) {
    const RayDir& d = kRay[i];
    const float az = d.az * kPi / 180.0f;
    const float el = d.el * kPi / 180.0f;
    const float dx = std::sin(az) * std::cos(el);
    const float dy = -std::sin(el) - std::cos(az) * std::cos(el) * 0.42f; // 伪透视：前方(cos az)投影向下
    float norm = juce::jlimit(0.0f, 1.0f, (rmsDb_[static_cast<size_t>(i)] + 60.0f) / 60.0f);
    const float breath = 0.92f + 0.08f * std::sin(static_cast<float>(phase_) * 2.0f + static_cast<float>(i));
    const float len = r * (0.28f + 0.82f * norm * breath);
    const juce::Point<float> p0(cx + dx * r * 0.92f, cy + dy * r * 0.92f);
    const juce::Point<float> p1(cx + dx * (r + len), cy + dy * (r + len));
    const juce::Colour cc = channelColour(i);
    juce::ColourGradient lg(cc.withAlpha(0.95f * (0.35f + 0.65f * norm)), p0.x, p0.y, cc.withAlpha(0.0f), p1.x, p1.y, false);
    g.setGradientFill(lg);
    g.drawLine({p0, p1}, 1.6f);
    // 端点光点
    const float dotR = 2.2f + 3.2f * norm;
    juce::ColourGradient dg(cc.withAlpha(0.85f), p1.x, p1.y, cc.withAlpha(0.0f), p1.x, p1.y + dotR * 3.0f, true);
    g.setGradientFill(dg);
    g.fillEllipse(p1.x - dotR, p1.y - dotR, dotR * 2.0f, dotR * 2.0f);
  }
  g.restoreState();

  // 对象掠过提示（居中 11px，位于球下；演示模式由 A03 覆盖层负责文字，不画提示）
  if (!presentation_) {
    g.setColour(textMuted);
    g.setFont(sans(11.0f, 0.08f));
    const juce::String hint = playing_ ? (demo_ ? (U8("Mock ") + layoutText_ + U8(" · 经典金球（对照）· 整体能量/扩散参照"))
                                                : U8("经典金球（对照）· 整体能量/扩散参照 · 拖动环绕 / 滚轮缩放 / 双击复位"))
                                       : (stateText_ == "ENDED" ? U8("播放完毕 · 按 ▶ 重播")
                                                                : (durSec_ > 0.0 ? U8("已暂停 · 按 ▶ 继续") : U8("已停止")));
    g.drawText(hint, juce::Rectangle<float>(area.getX(), cy + r + 36.0f, w, 18.0f), juce::Justification::centred, false);
  }
}