#include "edtrace/bindings_triggers.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace edtrace {
namespace {

char AsciiLower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (AsciiLower(a[i]) != AsciiLower(b[i])) return false;
  }
  return true;
}

bool StartsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept {
  return text.size() >= prefix.size() && EqualsIgnoreCase(text.substr(0, prefix.size()), prefix);
}

bool EndsWithIgnoreCase(std::string_view text, std::string_view suffix) noexcept {
  return text.size() >= suffix.size() &&
         EqualsIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}

bool IsXmlSpace(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view Trim(std::string_view text) noexcept {
  while (!text.empty() && IsXmlSpace(text.front())) text.remove_prefix(1);
  while (!text.empty() && IsXmlSpace(text.back())) text.remove_suffix(1);
  return text;
}

std::string_view StripUtf8Bom(std::string_view text) noexcept {
  if (text.size() >= 3 &&
      static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB &&
      static_cast<unsigned char>(text[2]) == 0xBF) {
    text.remove_prefix(3);
  }
  return text;
}

bool ParseSmallUint(std::string_view text, std::uint32_t& out) noexcept {
  if (text.empty() || text.size() > 6) return false;
  std::uint32_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
    value = value * 10u + static_cast<std::uint32_t>(c - '0');
  }
  out = value;
  return true;
}

void CopySafeName(std::string_view name, std::array<char, kPresetNameCapacity>& dest) noexcept {
  dest.fill('\0');
  if (!IsSafePresetName(name)) return;
  const std::size_t n = std::min(name.size(), dest.size() - 1);
  for (std::size_t i = 0; i < n; ++i) dest[i] = name[i];
  dest[n] = '\0';
}

bool IsSonyGamepadDevice(std::string_view device) noexcept {
  if (EqualsIgnoreCase(device, "DualShock4") ||
      EqualsIgnoreCase(device, "DualSense")) {
    return true;
  }
  // Elite encodes DirectInput HID devices as 8 hex chars (VID + PID).
  // Restrict strictly to Sony DualShock 4 / DualSense PIDs so generic sticks never match.
  if (device.size() == 8 && StartsWithIgnoreCase(device, "054c")) {
    const std::string_view pid = device.substr(4, 4);
    return EqualsIgnoreCase(pid, "05c4") ||  // DualShock 4 v1
           EqualsIgnoreCase(pid, "09cc") ||  // DualShock 4 v2
           EqualsIgnoreCase(pid, "0ba0") ||  // DualShock 4 USB wireless adaptor
           EqualsIgnoreCase(pid, "0ce6") ||  // DualSense
           EqualsIgnoreCase(pid, "0df2");    // DualSense Edge
  }
  return false;
}

struct XmlTag {
  std::string_view name{};
  std::string_view attrs{};
  bool is_closing = false;
  bool is_self_closing = false;
};

// Scans the next element tag starting at or after `pos`, skipping XML comments
// (`<!-- ... -->`) and declarations/processing instructions (`<!...>`, `<?...?>`).
bool NextXmlTag(std::string_view xml, std::size_t& pos, XmlTag& out) noexcept {
  out = {};
  const std::size_t len = xml.size();
  while (pos < len) {
    const std::size_t lt = xml.find('<', pos);
    if (lt == std::string_view::npos || lt + 1 >= len) {
      pos = len;
      return false;
    }
    const char next = xml[lt + 1];
    // Comment: <!-- ... -->
    if (next == '!' && lt + 3 < len && xml[lt + 2] == '-' && xml[lt + 3] == '-') {
      const std::size_t close = xml.find("-->", lt + 4);
      if (close == std::string_view::npos) {
        pos = len;
        return false;
      }
      pos = close + 3;
      continue;
    }
    // CDATA: <![CDATA[ ... ]]>
    if (next == '!' && lt + 8 < len && xml.substr(lt, 9) == "<![CDATA[") {
      const std::size_t close = xml.find("]]>", lt + 9);
      if (close == std::string_view::npos) {
        pos = len;
        return false;
      }
      pos = close + 3;
      continue;
    }
    // Processing instruction or declaration: <?...?> or <!...>
    if (next == '?' || next == '!') {
      const char* term = (next == '?') ? "?>" : ">";
      const std::size_t close = xml.find(term, lt + 2);
      if (close == std::string_view::npos) {
        pos = len;
        return false;
      }
      pos = close + (next == '?' ? 2u : 1u);
      continue;
    }

    // Regular element tag: <Tag ...>, </Tag>, or <Tag .../>
    std::size_t i = lt + 1;
    bool closing = false;
    if (xml[i] == '/') {
      closing = true;
      ++i;
    }
    while (i < len && IsXmlSpace(xml[i])) ++i;
    const std::size_t name_start = i;
    while (i < len && !IsXmlSpace(xml[i]) && xml[i] != '>' && xml[i] != '/') ++i;
    const std::string_view name = xml.substr(name_start, i - name_start);
    const std::size_t attrs_start = i;

    char quote = '\0';
    std::size_t gt = std::string_view::npos;
    for (; i < len; ++i) {
      const char ch = xml[i];
      if (quote != '\0') {
        if (ch == quote) quote = '\0';
      } else {
        if (ch == '"' || ch == '\'') {
          quote = ch;
        } else if (ch == '>') {
          gt = i;
          break;
        }
      }
    }
    if (gt == std::string_view::npos) {
      pos = len;
      return false;
    }
    pos = gt + 1;
    if (name.empty()) continue;

    std::size_t attrs_end = gt;
    bool self_closing = false;
    if (!closing) {
      std::size_t tail = attrs_end;
      while (tail > attrs_start && IsXmlSpace(xml[tail - 1])) --tail;
      if (tail > attrs_start && xml[tail - 1] == '/') {
        self_closing = true;
        attrs_end = tail - 1;
      }
    }
    out.name = name;
    out.attrs = xml.substr(attrs_start, attrs_end - attrs_start);
    out.is_closing = closing;
    out.is_self_closing = self_closing;
    return true;
  }
  return false;
}

bool ExtractXmlAttribute(std::string_view attrs, std::string_view target, std::string_view& out) noexcept {
  std::size_t pos = 0;
  const std::size_t len = attrs.size();
  while (pos < len) {
    while (pos < len && IsXmlSpace(attrs[pos])) ++pos;
    if (pos >= len) break;
    const std::size_t key_start = pos;
    while (pos < len && !IsXmlSpace(attrs[pos]) && attrs[pos] != '=' && attrs[pos] != '/') ++pos;
    const std::string_view key = attrs.substr(key_start, pos - key_start);
    while (pos < len && IsXmlSpace(attrs[pos])) ++pos;
    if (pos >= len || attrs[pos] != '=') {
      // Skip malformed token or stray '/' without '='
      if (pos == key_start && pos < len) ++pos;
      continue;
    }
    ++pos;  // consume '='
    while (pos < len && IsXmlSpace(attrs[pos])) ++pos;
    if (pos >= len) break;
    std::string_view val{};
    if (attrs[pos] == '"' || attrs[pos] == '\'') {
      const char quote = attrs[pos++];
      const std::size_t val_start = pos;
      const std::size_t close = attrs.find(quote, val_start);
      if (close == std::string_view::npos) break;
      val = attrs.substr(val_start, close - val_start);
      pos = close + 1;
    } else {
      const std::size_t val_start = pos;
      while (pos < len && !IsXmlSpace(attrs[pos])) ++pos;
      val = attrs.substr(val_start, pos - val_start);
    }
    if (EqualsIgnoreCase(key, target)) {
      out = val;
      return true;
    }
  }
  return false;
}

enum class TrackedAction : std::uint8_t {
  None = 0,
  OnFootPrimary,
  OnFootAds,
  OnFootGrenade,
  OnFootMelee,
  OnFootReload,
  SrvPrimary,
  SrvSecondary,
  ShipPrimary,
};

TrackedAction MatchTrackedAction(std::string_view tag, std::uint8_t category_mask) noexcept {
  if ((category_mask & kBindsCategoryOnFoot) != 0) {
    if (tag == "HumanoidPrimaryFireButton") return TrackedAction::OnFootPrimary;
    if (tag == "HumanoidZoomButton") return TrackedAction::OnFootAds;
    if (tag == "HumanoidThrowGrenadeButton") return TrackedAction::OnFootGrenade;
    if (tag == "HumanoidMeleeButton") return TrackedAction::OnFootMelee;
    if (tag == "HumanoidReloadButton") return TrackedAction::OnFootReload;
  }
  if ((category_mask & kBindsCategorySrv) != 0) {
    if (tag == "BuggyPrimaryFireButton") return TrackedAction::SrvPrimary;
    if (tag == "BuggySecondaryFireButton") return TrackedAction::SrvSecondary;
  }
  if ((category_mask & kBindsCategoryShip) != 0) {
    if (tag == "PrimaryFire") return TrackedAction::ShipPrimary;
  }
  return TrackedAction::None;
}

void CommitActionSide(TrackedAction action, TriggerSide side, ParsedBindingSides& out) noexcept {
  switch (action) {
    case TrackedAction::OnFootPrimary: out.onfoot_primary_fire = side; break;
    case TrackedAction::OnFootAds: out.onfoot_ads = side; break;
    case TrackedAction::OnFootGrenade: out.onfoot_grenade = side; break;
    case TrackedAction::OnFootMelee: out.onfoot_melee = side; break;
    case TrackedAction::OnFootReload: out.onfoot_reload = side; break;
    case TrackedAction::SrvPrimary: out.srv_primary_fire = side; break;
    case TrackedAction::SrvSecondary: out.srv_secondary_fire = side; break;
    case TrackedAction::ShipPrimary: out.ship_primary_fire = side; break;
    case TrackedAction::None:
    default:
      break;
  }
}

}  // namespace

bool IsSafePresetName(std::string_view name) noexcept {
  if (name.empty() || name.size() >= kPresetNameCapacity) return false;
  if (name == "." || name == "..") return false;
  for (std::size_t i = 0; i < name.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    if (c < 0x20 || c == 0x7F) return false;
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|') {
      return false;
    }
    if (c == '.' && i + 1 < name.size() && name[i + 1] == '.') return false;
  }
  return true;
}

StartPresetNames ParseStartPresetText(std::string_view text) noexcept {
  StartPresetNames out{};
  text = StripUtf8Bom(text);
  // Strip trailing CR/LF only so a trailing newline on a 1-line file does not
  // create a phantom second line, while preserving blank interior positional lines.
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.remove_suffix(1);
  }
  if (text.empty()) return out;

  std::array<std::string_view, 4> lines{};
  std::size_t count = 0;
  std::size_t pos = 0;
  while (pos <= text.size() && count < lines.size()) {
    const std::size_t end = text.find('\n', pos);
    const std::string_view raw =
        (end == std::string_view::npos) ? text.substr(pos) : text.substr(pos, end - pos);
    lines[count++] = Trim(raw);
    if (end == std::string_view::npos) break;
    pos = end + 1;
  }
  if (count == 0) return out;
  CopySafeName(lines[0], out.general);
  if (count == 1) {
    out.ship = out.general;
    out.srv = out.general;
    out.onfoot = out.general;
    return out;
  }
  CopySafeName(lines[1], out.ship);
  CopySafeName(count > 2 ? lines[2] : std::string_view{}, out.srv);
  CopySafeName(count > 3 ? lines[3] : std::string_view{}, out.onfoot);
  if (out.ship[0] == '\0') out.ship = out.general;
  if (out.srv[0] == '\0') out.srv = out.general;
  if (out.onfoot[0] == '\0') out.onfoot = out.general;
  return out;
}

BindsFileVersion MatchPresetBindsFilename(std::string_view preset_name,
                                          std::string_view filename) noexcept {
  BindsFileVersion out{};
  constexpr std::string_view kExt = ".binds";
  if (!IsSafePresetName(preset_name) ||
      filename.size() < preset_name.size() + kExt.size()) {
    return out;
  }
  if (!StartsWithIgnoreCase(filename, preset_name) ||
      !EndsWithIgnoreCase(filename, kExt)) {
    return out;
  }
  const std::string_view middle =
      filename.substr(preset_name.size(), filename.size() - preset_name.size() - kExt.size());
  if (middle.empty()) {
    out.matches = true;
    out.versioned = false;
    return out;
  }
  if (middle.front() != '.') return out;
  const std::string_view version_part = middle.substr(1);
  const std::size_t dot = version_part.find('.');
  if (dot == std::string_view::npos) return out;
  const std::string_view major_sv = version_part.substr(0, dot);
  const std::string_view minor_sv = version_part.substr(dot + 1);
  if (minor_sv.find('.') != std::string_view::npos) return out;
  std::uint32_t major = 0, minor = 0;
  if (!ParseSmallUint(major_sv, major) || !ParseSmallUint(minor_sv, minor)) return out;
  out.matches = true;
  out.versioned = true;
  out.major = major;
  out.minor = minor;
  return out;
}

bool BetterPresetBindsVersion(const BindsFileVersion& candidate,
                              const BindsFileVersion& current) noexcept {
  if (!candidate.matches) return false;
  if (!current.matches) return true;
  if (candidate.versioned != current.versioned) return candidate.versioned;
  if (candidate.major != current.major) return candidate.major > current.major;
  return candidate.minor > current.minor;
}

bool ParseBindsRootHeader(std::string_view xml_prefix,
                          std::array<char, kPresetNameCapacity>& preset_name_out,
                          BindsFileVersion& version_out) noexcept {
  preset_name_out.fill('\0');
  version_out = {};
  xml_prefix = StripUtf8Bom(xml_prefix);
  std::size_t pos = 0;
  XmlTag tag{};
  while (NextXmlTag(xml_prefix, pos, tag)) {
    if (tag.is_closing) continue;
    if (tag.name == "Root") {
      std::string_view name_attr{}, major_attr{}, minor_attr{};
      if (!ExtractXmlAttribute(tag.attrs, "PresetName", name_attr)) return false;
      name_attr = Trim(name_attr);
      if (!IsSafePresetName(name_attr)) return false;
      CopySafeName(name_attr, preset_name_out);
      version_out.matches = true;
      std::uint32_t major = 0, minor = 0;
      if (ExtractXmlAttribute(tag.attrs, "MajorVersion", major_attr) &&
          ExtractXmlAttribute(tag.attrs, "MinorVersion", minor_attr) &&
          ParseSmallUint(Trim(major_attr), major) &&
          ParseSmallUint(Trim(minor_attr), minor)) {
        version_out.versioned = true;
        version_out.major = major;
        version_out.minor = minor;
      }
      return true;
    }
    // Root must be the very first element in a valid Elite .binds file.
    return false;
  }
  return false;
}

TriggerSide ClassifyBindingKey(std::string_view device, std::string_view key,
                               bool include_thumbsticks) noexcept {
  key = Trim(key);
  device = Trim(device);
  if (key.empty() || EqualsIgnoreCase(device, "{NoDevice}") ||
      EqualsIgnoreCase(device, "Keyboard") || EqualsIgnoreCase(device, "Mouse")) {
    return TriggerSide::Unknown;
  }

  // Standard XInput / Xbox / Steam Input / Proton / macOS gamepad trigger & bumper keys,
  // plus legacy ControlPad ("Pad_*") and VR OculusTouch trigger keys.
  if (EqualsIgnoreCase(key, "Pos_GamePad_LTrigger") ||
      EqualsIgnoreCase(key, "Neg_GamePad_LTrigger") ||
      EqualsIgnoreCase(key, "GamePad_LTrigger") ||
      EqualsIgnoreCase(key, "GamePad_LBumper") ||
      EqualsIgnoreCase(key, "Pos_Pad_LTrigger") ||
      EqualsIgnoreCase(key, "Neg_Pad_LTrigger") ||
      EqualsIgnoreCase(key, "Pad_LTrigger") ||
      EqualsIgnoreCase(key, "Pad_LBumper") ||
      EqualsIgnoreCase(key, "Pos_OculusTouch_IndexTriggerLeft") ||
      EqualsIgnoreCase(key, "OculusTouch_IndexTriggerLeft") ||
      EqualsIgnoreCase(key, "Pos_OculusTouch_HandTriggerLeft") ||
      EqualsIgnoreCase(key, "OculusTouch_HandTriggerLeft")) {
    return TriggerSide::Left;
  }
  if (EqualsIgnoreCase(key, "Pos_GamePad_RTrigger") ||
      EqualsIgnoreCase(key, "Neg_GamePad_RTrigger") ||
      EqualsIgnoreCase(key, "GamePad_RTrigger") ||
      EqualsIgnoreCase(key, "GamePad_RBumper") ||
      EqualsIgnoreCase(key, "Pos_Pad_RTrigger") ||
      EqualsIgnoreCase(key, "Neg_Pad_RTrigger") ||
      EqualsIgnoreCase(key, "Pad_RTrigger") ||
      EqualsIgnoreCase(key, "Pad_RBumper") ||
      EqualsIgnoreCase(key, "Pos_OculusTouch_IndexTriggerRight") ||
      EqualsIgnoreCase(key, "OculusTouch_IndexTriggerRight") ||
      EqualsIgnoreCase(key, "Pos_OculusTouch_HandTriggerRight") ||
      EqualsIgnoreCase(key, "OculusTouch_HandTriggerRight")) {
    return TriggerSide::Right;
  }

  if (include_thumbsticks) {
    if (EqualsIgnoreCase(key, "GamePad_LThumb") ||
        EqualsIgnoreCase(key, "Pad_LThumb") ||
        EqualsIgnoreCase(key, "OculusTouch_ThumbstickLeft")) {
      return TriggerSide::Left;
    }
    if (EqualsIgnoreCase(key, "GamePad_RThumb") ||
        EqualsIgnoreCase(key, "Pad_RThumb") ||
        EqualsIgnoreCase(key, "OculusTouch_ThumbstickRight")) {
      return TriggerSide::Right;
    }
  }

  // Sony DualShock 4 / DualSense DirectInput HID layouts (only when Device explicitly
  // identifies a Sony gamepad so generic HOTAS Joy_5..8 / RX / RY axes never misclassify).
  if (IsSonyGamepadDevice(device)) {
    if (EqualsIgnoreCase(key, "Joy_5") ||
        EqualsIgnoreCase(key, "Joy_7") ||
        EqualsIgnoreCase(key, "Pos_Joy_RXAxis")) {
      return TriggerSide::Left;
    }
    if (EqualsIgnoreCase(key, "Joy_6") ||
        EqualsIgnoreCase(key, "Joy_8") ||
        EqualsIgnoreCase(key, "Pos_Joy_RYAxis")) {
      return TriggerSide::Right;
    }
    if (include_thumbsticks) {
      if (EqualsIgnoreCase(key, "Joy_11")) return TriggerSide::Left;
      if (EqualsIgnoreCase(key, "Joy_12")) return TriggerSide::Right;
    }
  }

  return TriggerSide::Unknown;
}

bool ParseBindsXmlSides(std::string_view xml, ParsedBindingSides& out,
                        std::uint8_t category_mask) noexcept {
  xml = StripUtf8Bom(xml);
  std::size_t pos = 0;
  XmlTag tag{};
  bool saw_structure = false;
  TrackedAction active_action = TrackedAction::None;
  int action_depth = 0;
  TriggerSide primary_side = TriggerSide::Unknown;
  TriggerSide secondary_side = TriggerSide::Unknown;

  while (NextXmlTag(xml, pos, tag)) {
    if (tag.name == "Root") saw_structure = true;

    if (active_action == TrackedAction::None) {
      if (tag.is_closing || tag.is_self_closing) continue;
      const TrackedAction matched = MatchTrackedAction(tag.name, category_mask);
      if (matched != TrackedAction::None) {
        saw_structure = true;
        active_action = matched;
        action_depth = 1;
        primary_side = TriggerSide::Unknown;
        secondary_side = TriggerSide::Unknown;
      }
      continue;
    }

    if (tag.is_closing) {
      if (action_depth > 0) --action_depth;
      if (action_depth == 0) {
        const TriggerSide effective =
            primary_side != TriggerSide::Unknown ? primary_side : secondary_side;
        CommitActionSide(active_action, effective, out);
        active_action = TrackedAction::None;
      }
      continue;
    }

    // Only inspect direct children (<Primary> / <Secondary>) of the tracked action,
    // ignoring nested <Modifier> elements at depth >= 2.
    if (action_depth == 1 && (tag.name == "Primary" || tag.name == "Secondary")) {
      std::string_view device{}, key{};
      ExtractXmlAttribute(tag.attrs, "Device", device);
      ExtractXmlAttribute(tag.attrs, "Key", key);
      const bool include_thumbs = (active_action == TrackedAction::OnFootMelee);
      const TriggerSide side = ClassifyBindingKey(device, key, include_thumbs);
      if (tag.name == "Primary") primary_side = side;
      else secondary_side = side;
    }
    if (!tag.is_self_closing) {
      ++action_depth;
    }
  }
  return saw_structure;
}

}  // namespace edtrace
