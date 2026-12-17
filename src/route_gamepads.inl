// Included in gameinput_output.cpp. Only the control worker owns these references.
namespace {
struct RouteDevice {
  gi::IGameInputDevice* device = nullptr;
  bool running = false;

  void Reset() {
    if (device) {
      if (running) {
        const gi::GameInputRumbleParams zero{};
        device->SetRumbleState(&zero);
      }
      device->Release();
    }
    *this = {};
  }
};
RouteDevice routed[FeedbackRoutes::capacity];
}

bool GameInputRouteConnected(unsigned index) noexcept {
  return index < FeedbackRoutes::capacity && routed[index].device;
}

bool GameInputPollRoutes(bool active, DWORD di_product) noexcept {
  bool connected = false;
  const auto& plan = routing::plan;
  for (unsigned i=0; i<plan.count; ++i) {
    auto& dest = routed[i];
    const std::string_view id(plan.rows[i].id);
    if (!IsGameInputRumbleId(id)) continue;
    gi::IGameInputDevice* match = nullptr;
    if (active && input && initialized.load()) {
      AcquireSRWLockShared(&cache_lock);
      if (!overflowed) for (const auto& entry : devices) {
        auto* dev = entry.device;
        if (!dev || !dev->IsConnected()) continue;
        const auto vid = dev->GetVendorId(), pid = dev->GetProductId();
        const bool di = di_product && LOWORD(di_product) == vid && HIWORD(di_product) == pid;
        if (entry.id != id || di || dev == ffb_selected_device || !(dev->GetSupportedRumbleMotors() & 3u)) continue;
        if (match) { match = nullptr; break; }
        match = dev;
      }
      if (match) match->AddRef();
      ReleaseSRWLockShared(&cache_lock);
    }
    if (match != dest.device) {
      dest.Reset();
      dest.device = match;
    } else if (match) match->Release();
    if (match) connected = true;
  }
  return connected;
}

void GameInputRouteOutputs() noexcept {
  for (unsigned i=0;i<routing::plan.count;++i) {
    const std::string_view id(routing::plan.rows[i].id);
    auto& dest = routed[i];
    const auto f = routing::frames[i];
    if (IsGameInputFfbId(id)) { GameInputOutputPublishFfb(f); continue; }
    if (!dest.device || !IsGameInputRumbleId(id)) continue;
    const auto motors = dest.device->GetSupportedRumbleMotors();
    const bool left = motors & gi::GameInputRumbleLeftTrigger;
    const bool right = motors & gi::GameInputRumbleRightTrigger;
    const gi::GameInputRumbleParams output{
      !(motors & 1u) ? 0.f : f.low || left ? f.low : HapticTriggerFallback(f.left),
      !(motors & 2u) ? 0.f : f.high || right ? f.high : HapticTriggerFallback(f.right),
      left ? f.left : 0.f, right ? f.right : 0.f};
    if (dest.running || HapticNonzero(f)) dest.device->SetRumbleState(&output);
    dest.running = HapticNonzero(f);
  }
}
