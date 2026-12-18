#include "ic/event.h"

namespace ic {

const char* toString(EventType t) noexcept {
  switch (t) {
    case EventType::Opened: return "Opened";
    case EventType::ProbeReady: return "ProbeReady";
    case EventType::Playing: return "Playing";
    case EventType::Paused: return "Paused";
    case EventType::Ended: return "Ended";
    case EventType::WarningRaised: return "WarningRaised";
    case EventType::ErrorRaised: return "ErrorRaised";
    case EventType::EngineSwitched: return "EngineSwitched";
    case EventType::Seeked: return "Seeked";
    case EventType::StateChanged: return "StateChanged";
  }
  return "Unknown";
}

} // namespace ic