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
      bool exact = false;
      if (!overflowed) for (const auto& entry : devices) {
        if (!entry.device || !entry.device->IsConnected() || entry.id != id) continue;
        if (exact) { match = nullptr; break; }
        exact = true;
        match = entry.device;
      }
      if (!overflowed && !exact) match = MovedRouteLocked(id, false);
      if (match && (match == ffb_selected_device || !(match->GetSupportedRumbleMotors() & 3u) ||
          (di_product && LOWORD(di_product) == match->GetVendorId() &&
           HIWORD(di_product) == match->GetProductId()))) match = nullptr;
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
    if (!dest.device || !IsGameInputRumbleId(id)) continue;
    const auto f = routing::For(id);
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
