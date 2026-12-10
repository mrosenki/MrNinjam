#include "mrninjam/ui/visage/mixer_editor.h"
#include "server_directory.h"
#include "tutorial_content.h"

#include "embedded/mrninjam_visage_fonts.h"
#include "mrninjam/ui/visage/layout_preferences.h"
#include "mrninjam/ui/visage/peak_meter_ballistics.h"

#include <visage_ui/scroll_bar.h>
#include <visage_ui/popup_menu.h>
#include <visage_widgets/text_editor.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <span>
#include <utility>

namespace mrninjam::ui::mixer {
namespace {

using namespace visage::dimension;

constexpr bool kNativeRack = MRNINJAM_EXPERIMENTAL_NATIVE_RACK;

float EaseOut(float fraction) {
  const float remaining = 1.0f - std::clamp(fraction, 0.0f, 1.0f);
  return 1.0f - remaining * remaining * remaining;
}

using RackTime = std::chrono::steady_clock;
constexpr auto kPanelAnimationDuration = std::chrono::milliseconds(150);

float RackWidthAt(float from, float to, RackTime::duration elapsed) {
  return std::lerp(from, to, EaseOut(std::chrono::duration<float>(elapsed) /
                                    std::chrono::duration<float>(kPanelAnimationDuration)));
}

struct RackDisclosure {
  float from = 1;
  float target = 1;
  RackTime::time_point start{};

  float value(RackTime::time_point now) const {
    return active(now) ? RackWidthAt(from, target, now - start) : target;
  }

  bool active(RackTime::time_point now) const {
    return from != target && now - start < kPanelAnimationDuration;
  }

  void setOpen(bool open) {
    const auto now = RackTime::now();
    from = value(now);
    target = open ? 1.0f : 0.0f;
    start = now;
  }
};

void TrackSurfaceHover(visage::Frame& frame, bool& hovered) {
  frame.onMouseEnter() += [&frame, &hovered](const auto&) { hovered = true; frame.redraw(); };
  frame.onMouseExit() += [&frame, &hovered](const auto&) { hovered = false; frame.redraw(); };
}

unsigned int BlendColor(unsigned int from, unsigned int to, float amount);

constexpr unsigned int kPage = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xff0b1319 : 0xff111820;
constexpr unsigned int kPageGlow = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xff14232c : 0xff182731;
constexpr unsigned int kPanel = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xff14232c : 0xff1d2832;
constexpr unsigned int kPanelRaised = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xff1c303b : 0xff24333e;
constexpr unsigned int kBorder = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xff46646e : 0xff3b4b56;
constexpr unsigned int kText = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xffeaf2f4 : 0xfff2f0e9;
constexpr unsigned int kTextMuted = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xffa5bbc3 : 0xffaab5bb;
constexpr unsigned int kCyan = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xff56c7d0 : 0xff45c2d3;
constexpr unsigned int kAmber = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xfff2aa4d : 0xfff2ad4f;
constexpr unsigned int kTrack = MRNINJAM_EXPERIMENTAL_NATIVE_RACK ? 0xff102029 : 0xff10171d;
constexpr unsigned int kGreen = 0xff54c58a;
constexpr unsigned int kRed = 0xffef6262;
constexpr unsigned int kYellow = 0xffe5cf62;
constexpr unsigned int kMeterBlue = 0xff3188c8;
constexpr unsigned int kMeterGreen = 0xff4fca78;
constexpr unsigned int kMeterOrange = 0xfff28a3c;
constexpr unsigned int kOverlay = 0xee121a21;
constexpr float kMaximumFaderDb = 6.0f;
constexpr double kMaximumFaderGain = 1.9952623149688795;

enum class TextWeight { Regular, Bold };

visage::Font Font(float size, TextWeight weight = TextWeight::Regular) {
  return weight == TextWeight::Bold ? visage::Font(size, fonts::Lato_Bold_ttf)
                                    : visage::Font(size, fonts::Lato_Regular_ttf);
}

void StyleTextField(visage::TextEditor& field, float font_size,
                    float horizontal_margin = 9, float vertical_margin = 3) {
  field.setFont(Font(font_size));
  field.setJustification(visage::Font::kLeft);
  field.setMargin(horizontal_margin, vertical_margin);
  field.setMultiLine(false);
}

std::string FormatLevel(float level) {
  const float db = 20.0f * std::log10(std::max(level, 0.00001f));
  std::ostringstream text;
  text << std::showpos << std::fixed << std::setprecision(1) << db << " dB";
  return text.str();
}

float SliderPositionForGain(float gain, float maximum_db) {
  if (gain <= 0.00001f)
    return 0.0f;
  const float db = std::clamp(20.0f * std::log10(gain), -60.0f, maximum_db);
  return (db + 60.0f) / (maximum_db + 60.0f);
}

float GainForSliderPosition(float position, float maximum_db) {
  const float normalized = std::clamp(position, 0.0f, 1.0f);
  if (normalized <= 0.0f)
    return 0.0f;
  const float db = -60.0f + normalized * (maximum_db + 60.0f);
  return std::pow(10.0f, db / 20.0f);
}

void DrawText(visage::Canvas& canvas, const std::string& text, float size,
              unsigned int color, float x, float y, float width, float height,
              visage::Font::Justification justification = visage::Font::kLeft) {
  canvas.setColor(color);
  canvas.text(text, Font(size), justification, x, y, width, height);
}

void DrawHeading(visage::Canvas& canvas, const std::string& text, float size,
                 unsigned int color, float x, float y, float width, float height,
                 visage::Font::Justification justification = visage::Font::kLeft) {
  if (width <= 0 || height <= 0) return;
  canvas.saveState();
  canvas.trimClampBounds(x, y, width, height);
  canvas.setColor(color);
  canvas.text(text, Font(size, TextWeight::Bold), justification, x, y, width, height);
  canvas.restoreState();
}

void DrawFittedHeading(visage::Canvas& canvas, std::string_view text, float size,
                       float minimum, float scale, unsigned int color,
                       const visage::Bounds& bounds) {
  if (!bounds.hasArea()) return;
  const auto characters = visage::String(std::string(text)).toUtf32();
  const auto fontAt = [scale](float points) {
    return Font(points, TextWeight::Bold).withDpiScale(scale);
  };
  auto font = fontAt(size);
  while (size > minimum && font.stringWidth(characters) > bounds.width()) {
    size = std::max(minimum, size - 0.5f);
    font = fontAt(size);
  }
  auto displayed = characters;
  if (font.stringWidth(characters) > bounds.width()) {
    const float available = std::max(0.0f, bounds.width() - font.stringWidth(U"…"));
    const int end = font.widthOverflowIndex(characters.data(), static_cast<int>(characters.size()), available);
    displayed = characters.substr(0, end) + U"…";
  }
  DrawHeading(canvas, visage::String(std::move(displayed)).toUtf8(), size, color,
              bounds.x(), bounds.y(), bounds.width(), bounds.height());
}

void DrawSlider(visage::Canvas& canvas, float x, float y, float width, float value,
                unsigned int accent, float zero_db_position = -1.0f) {
  const float clamped = std::clamp(value, 0.0f, 1.0f);
  canvas.setColor(kTrack);
  canvas.roundedRectangle(x, y, width, 6.0f, 3.0f);
  canvas.setColor(accent);
  canvas.roundedRectangle(x, y, width * clamped, 6.0f, 3.0f);
  if (zero_db_position >= 0.0f) {
    const float marker_x =
        x + width * std::clamp(zero_db_position, 0.0f, 1.0f);
    canvas.setColor(kTextMuted);
    canvas.roundedRectangle(marker_x - 0.75f, y - 2.0f, 1.5f, 10.0f, 0.75f);
  }
  canvas.setColor(kText);
  canvas.circle(x + width * clamped - 7.0f, y - 4.0f, 14.0f);
}

void DrawPanSlider(visage::Canvas& canvas, float x, float y, float width, float pan,
                   unsigned int accent) {
  const float clamped = std::clamp(pan, -1.0f, 1.0f);
  const float center = x + width * 0.5f;
  const float knob = center + width * 0.5f * clamped;
  if (kNativeRack) {
    canvas.setColor(0xff243d47);
    canvas.roundedRectangle(x, y, width, 7, 3.5f);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(x, y, width, 7, 3.5f, 1);
    canvas.setColor(accent);
    canvas.circle(knob - 7, y - 3.5f, 14);
    canvas.setColor(BlendColor(accent, kText, 0.56f));
    canvas.roundedRectangleBorder(knob - 7, y - 3.5f, 14, 14, 7, 1);
    return;
  }
  canvas.setColor(kTrack);
  canvas.roundedRectangle(x, y, width, 6.0f, 3.0f);
  if (std::abs(knob - center) > 0.5f) {
    canvas.setColor(accent);
    canvas.roundedRectangle(std::min(center, knob), y,
                            std::abs(knob - center), 6.0f, 3.0f);
  }
  canvas.setColor(kTextMuted);
  canvas.roundedRectangle(center - 1.0f, y - 3.0f, 2.0f, 12.0f, 1.0f);
  canvas.setColor(kText);
  canvas.circle(knob - 7.0f, y - 4.0f, 14.0f);
}

void DrawRackFader(visage::Canvas& canvas, float x, float top, float bottom,
                   float gain, unsigned int accent) {
  const float travel = std::max(1.0f, bottom - top);
  const float thumb_y = top + travel * (1 - SliderPositionForGain(gain, kMaximumFaderDb));
  const float size = std::clamp((travel - 55) / 125, 0.0f, 1.0f);
  const float thumb_width = 20 + 7 * size;
  const float thumb_height = 10 + 8 * size;
  canvas.setColor(0xff435c66);
  canvas.roundedRectangle(x - 3.5f, top, 7, travel, 3.5f);
  canvas.setColor(accent);
  if (thumb_y < bottom)
    canvas.roundedRectangle(x - 3.5f, thumb_y, 7, bottom - thumb_y, 3.5f);
  const float left = x - thumb_width / 2;
  const float y = thumb_y - thumb_height / 2;
  canvas.setColor(0xa009171d);
  canvas.roundedRectangle(left - 1, y + 2, thumb_width + 2, thumb_height + 1, thumb_height / 2);
  canvas.setColor(visage::Brush::vertical(BlendColor(accent, kText, 0.23f), accent));
  canvas.roundedRectangle(left, y, thumb_width, thumb_height, thumb_height / 2);
  canvas.setColor(BlendColor(accent, kText, 0.31f));
  canvas.roundedRectangleBorder(left + 0.5f, y + 0.5f, thumb_width - 1, thumb_height - 1,
                                thumb_height / 2, 1);
}

std::string FormatPan(float pan) {
  const int amount = static_cast<int>(std::lround(std::abs(std::clamp(pan, -1.0f, 1.0f)) * 100.0f));
  if (amount == 0)
    return "C";
  return std::string(pan < 0.0f ? "L " : "R ") + std::to_string(amount);
}

std::string FormatLevelCompact(float level) {
  const float db = 20.0f * std::log10(std::max(level, 0.00001f));
  std::ostringstream text;
  text << std::showpos << std::fixed << std::setprecision(1) << db;
  return text.str();
}

std::optional<float> ParseGain(const std::string& value) {
  std::string text;
  text.reserve(value.size());
  for (const char raw_character : value) {
    const auto character = static_cast<unsigned char>(raw_character);
    if (!std::isspace(character))
      text.push_back(static_cast<char>(std::toupper(character)));
  }
  if (text == "-INF" || text == "-INFINITY")
    return 0.0f;
  if (text.size() >= 2 && text.substr(text.size() - 2) == "DB")
    text.resize(text.size() - 2);
  if (text.empty())
    return std::nullopt;
  char* end = nullptr;
  const float db = std::strtof(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0' || !std::isfinite(db))
    return std::nullopt;
  const float clamped = std::clamp(db, -60.0f, kMaximumFaderDb);
  return clamped <= -60.0f ? 0.0f : std::pow(10.0f, clamped / 20.0f);
}

std::optional<float> ParsePan(const std::string& value) {
  std::string text;
  text.reserve(value.size());
  for (const char raw_character : value) {
    const auto character = static_cast<unsigned char>(raw_character);
    if (!std::isspace(character))
      text.push_back(static_cast<char>(std::toupper(character)));
  }
  if (text == "C" || text == "CENTER" || text == "CENTRE")
    return 0.0f;
  float sign = 1.0f;
  if (!text.empty() && (text.front() == 'L' || text.front() == 'R')) {
    sign = text.front() == 'L' ? -1.0f : 1.0f;
    text.erase(text.begin());
  }
  if (text.empty())
    return std::nullopt;
  char* end = nullptr;
  const float amount = std::strtof(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0' || !std::isfinite(amount))
    return std::nullopt;
  if (sign < 0.0f || value.find_first_of("Rr") != std::string::npos)
    return sign * std::clamp(std::abs(amount), 0.0f, 100.0f) / 100.0f;
  return std::clamp(amount, -100.0f, 100.0f) / 100.0f;
}

enum class DisclosureDirection { Left, Right, Down };

class InlineEditorCoordinator {
 public:
  void begin(const void* owner, std::function<void()> commit) {
    if (active_owner_ == owner) {
      active_commit_ = std::move(commit);
      return;
    }

    auto previous = std::move(active_commit_);
    active_owner_ = nullptr;
    active_commit_ = {};
    if (previous)
      previous();

    active_owner_ = owner;
    active_commit_ = std::move(commit);
  }

  void end(const void* owner) {
    if (active_owner_ == owner) {
      active_owner_ = nullptr;
      active_commit_ = {};
    }
  }

  void commitActive() {
    auto commit = std::move(active_commit_);
    active_owner_ = nullptr;
    active_commit_ = {};
    if (commit)
      commit();
  }

 private:
  const void* active_owner_ = nullptr;
  std::function<void()> active_commit_;
};

void DrawDisclosureArrow(visage::Canvas& canvas, float center_x, float center_y,
                         DisclosureDirection direction, float extent = 5.5f) {
  const float half = extent * 0.58f;
  if (direction == DisclosureDirection::Down) {
    canvas.roundedTriangle(center_x - extent, center_y - half,
                           center_x + extent, center_y - half,
                           center_x, center_y + extent, 0.8f);
  }
  else if (direction == DisclosureDirection::Right) {
    canvas.roundedTriangle(center_x - half, center_y - extent,
                           center_x - half, center_y + extent,
                           center_x + extent, center_y, 0.8f);
  }
  else {
    canvas.roundedTriangle(center_x + half, center_y - extent,
                           center_x + half, center_y + extent,
                           center_x - extent, center_y, 0.8f);
  }
}

void DrawDisclosureTriangle(visage::Canvas& canvas, float center_x, float center_y,
                            bool expanded, float extent = 5.5f) {
  DrawDisclosureArrow(canvas, center_x, center_y,
                      expanded ? DisclosureDirection::Down
                               : DisclosureDirection::Right,
                      extent);
}

std::string FormatSampleRate(double sample_rate) {
  if (!std::isfinite(sample_rate) || sample_rate <= 0.0)
    return "Unavailable";
  std::ostringstream text;
  text << std::fixed << std::setprecision(1) << sample_rate / 1000.0 << " kHz";
  return text.str();
}

void DrawToggle(visage::Canvas& canvas, bool enabled, float x, float y,
                bool available = true) {
  const bool hovered = available && canvas.pointerHoveredIn({x, y, 34, 18});
  const auto fill = available && enabled ? kGreen : kTrack;
  canvas.setColor(BlendColor(fill, kText, hovered ? 0.18f : 0.0f));
  canvas.roundedRectangle(x, y, 34.0f, 18.0f, 9.0f);
  canvas.setColor(available ? kText : kTextMuted);
  canvas.circle(x + (enabled ? 19.0f : 3.0f), y + 2.0f, 14.0f);
}

std::string InputRouteLabel(int first, int count) {
  auto label = "INPUT " + std::to_string(first + 1);
  if (count == 2) label += "/" + std::to_string(first + 2);
  return label;
}

std::string OutputRouteLabel(int route) {
  if (route >= 8) return "OUT " + std::to_string(route - 7);
  return "OUT " + std::to_string(route * 2 + 1) + "/" + std::to_string(route * 2 + 2);
}

std::string OutputMenuLabel(int route) {
  return OutputRouteLabel(route) + (route == 0 ? " (Main Output)" : "");
}

unsigned int ActiveButtonBorder(unsigned int accent) { return BlendColor(kBorder, accent, 0.68f); }

void DrawConnectionIcon(visage::Canvas& canvas, float cx, float cy, float scale = 1) {
  canvas.segment(cx - 6 * scale, cy - scale, cx, cy + 2 * scale, 2.5f * scale, true);
  canvas.segment(cx, cy + 2 * scale, cx, cy - 2 * scale, 2.5f * scale, true);
  canvas.segment(cx, cy - 2 * scale, cx + 6 * scale, cy + scale, 2.5f * scale, true);
}

void DrawButton(visage::Canvas& canvas, const std::string& label, float x, float y,
                float width, float height, bool active = false,
                unsigned int accent = kCyan, bool enabled = true,
                bool accent_outline = false) {
  const float radius = kNativeRack ? 6.0f : 8.0f;
  const auto fill = active ? (kNativeRack ? BlendColor(kPanelRaised, accent, 0.20f) : accent)
                           : kPanelRaised;
  const bool pressed = kNativeRack && enabled && canvas.pointerPressedIn({x, y, width, height});
  const bool hovered = kNativeRack && enabled && canvas.pointerHoveredIn({x, y, width, height});
  canvas.setColor(enabled ? BlendColor(fill, accent, pressed ? 0.32f : hovered ? 0.14f : 0.0f)
                          : kTrack);
  canvas.roundedRectangle(x, y, width, height, radius);
  canvas.setColor(enabled ? ((active || accent_outline || pressed || hovered) ? ActiveButtonBorder(accent) : kBorder)
                          : kPanelRaised);
  canvas.roundedRectangleBorder(x + 0.5f, y + 0.5f, width - 1.0f, height - 1.0f,
                                radius, 1.0f);
  const auto text = active ? (kNativeRack ? BlendColor(accent, kText, 0.28f) : kPage) : kText;
  DrawText(canvas, label, 11.0f, enabled ? text : kTextMuted, x, y, width, height,
           visage::Font::kCenter);
}

void DrawDropdown(visage::Canvas& canvas, const std::string& label, float x, float y,
                  float width, float height) {
  constexpr float radius = 5;
  constexpr float inset = 7;
  const float label_width = width - 2 * inset - 11;
  if (label_width <= 0 || height <= 0)
    return;
  const bool pressed = canvas.pointerPressedIn({x, y, width, height});
  const bool hovered = canvas.pointerHoveredIn({x, y, width, height});
  canvas.setColor(BlendColor(kTrack, kCyan, pressed ? 0.20f : hovered ? 0.10f : 0.0f));
  canvas.roundedRectangle(x, y, width, height, radius);
  canvas.setColor(pressed || hovered ? kCyan : kBorder);
  canvas.roundedRectangleBorder(x + 0.5f, y + 0.5f, width - 1, height - 1, radius, 1);
  const float cx = x + width - inset - 3;
  const float cy = y + height / 2;
  canvas.setColor(kTextMuted);
  canvas.segment(cx - 3, cy - 1.5f, cx, cy + 1.5f, 1.3f, true);
  canvas.segment(cx, cy + 1.5f, cx + 3, cy - 1.5f, 1.3f, true);
  canvas.saveState();
  canvas.trimClampBounds(x + inset, y, label_width, height);
  DrawText(canvas, label, width < 75 ? 10 : 11, kText, x + inset, y, label_width, height);
  canvas.restoreState();
}

void DrawVisibilityEye(visage::Canvas& canvas, float cx, float cy, bool visible) {
  canvas.setColor(visible ? kCyan : kTextMuted);
  if (visible) {
    canvas.quadratic(cx - 7, cy, cx, cy - 9, cx + 7, cy, 1.3f);
    canvas.quadratic(cx - 7, cy, cx, cy + 9, cx + 7, cy, 1.3f);
    canvas.circle(cx - 1.8f, cy - 1.8f, 3.6f);
    return;
  }
  canvas.quadratic(cx - 7, cy - 2, cx, cy + 7, cx + 7, cy - 2, 1.3f);
  for (float offset : {-5.0f, 0.0f, 5.0f})
    canvas.segment(cx + offset, cy + (offset == 0 ? 2 : 1),
                   cx + offset * 1.24f, cy + 5, 1.2f, true);
}

void DrawZoomButton(visage::Canvas& canvas, const visage::Bounds& bounds,
                    bool increase, bool enabled) {
  const float x = bounds.xCenter();
  const float y = bounds.yCenter();
  const float radius = bounds.width() / 2;
  const bool pressed = enabled && canvas.pointerPressedIn(bounds);
  const bool hovered = enabled && canvas.pointerHoveredIn(bounds);
  canvas.setColor(enabled ? BlendColor(kPanelRaised, kCyan, pressed ? 0.32f : hovered ? 0.14f : 0.0f)
                          : kTrack);
  canvas.circle(bounds.x(), bounds.y(), bounds.width());
  canvas.setColor(kBorder);
  canvas.roundedRectangleBorder(bounds.x() + 0.5f, bounds.y() + 0.5f, bounds.width() - 1,
                                bounds.height() - 1, radius - 0.5f, 1);
  canvas.setColor(enabled ? kText : kTextMuted);
  canvas.segment(x - 4, y, x + 4, y, 1.6f, true);
  if (increase) canvas.segment(x, y - 4, x, y + 4, 1.6f, true);
}

float ChatFontSize(int index) {
  constexpr std::array<float, 3> sizes{11.0f, 13.0f, 15.0f};
  return sizes[static_cast<std::size_t>(std::clamp(index, 0, 2))];
}

void DrawFolderButton(visage::Canvas& canvas, float x, float y, float width, float height,
                      bool outlined = false) {
  DrawButton(canvas, "", x, y, width, height);
  const float icon_x = x + (width - 18.0f) * 0.5f;
  const float icon_y = y + (height - 13.0f) * 0.5f + 1.0f;
  canvas.setColor(kText);
  if (outlined) {
    canvas.roundedRectangleBorder(icon_x, icon_y + 3, 18, 11, 2, 1.3f);
    canvas.segment(icon_x + 1, icon_y + 4, icon_x + 1, icon_y, 1.3f, true);
    canvas.segment(icon_x + 1, icon_y, icon_x + 7, icon_y, 1.3f, true);
    canvas.segment(icon_x + 7, icon_y, icon_x + 10, icon_y + 3, 1.3f, true);
  } else {
    canvas.roundedRectangle(icon_x, icon_y + 3, 18, 11, 2);
    canvas.roundedRectangle(icon_x + 1, icon_y, 8, 6, 2);
  }
}

float MeterPosition(float amplitude) {
  if (amplitude <= 0.00001f)
    return 0.0f;
  const float db = 20.0f * std::log10(amplitude);
  return std::clamp((db + 54.0f) / 54.0f, 0.0f, 1.0f);
}

unsigned int BlendColor(unsigned int from, unsigned int to, float amount) {
  const float t = std::clamp(amount, 0.0f, 1.0f);
  auto channel = [t](unsigned int a, unsigned int b) {
    return static_cast<unsigned int>(std::lround(
        static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t));
  };
  const unsigned int alpha = channel((from >> 24U) & 0xffU, (to >> 24U) & 0xffU);
  const unsigned int red = channel((from >> 16U) & 0xffU, (to >> 16U) & 0xffU);
  const unsigned int green = channel((from >> 8U) & 0xffU, (to >> 8U) & 0xffU);
  const unsigned int blue = channel(from & 0xffU, to & 0xffU);
  return (alpha << 24U) | (red << 16U) | (green << 8U) | blue;
}

unsigned int MeterColor(float position) {
  struct Stop {
    float position;
    unsigned int color;
  };
  static constexpr Stop stops[] = {
      {0.0f, kMeterBlue},
      {0.78f, kCyan},
      {0.89f, kMeterGreen},
      {0.945f, kMeterGreen},
      {0.982f, kYellow},
      {0.997f, kMeterOrange},
      {1.0f, kRed},
  };
  const float clamped = std::clamp(position, 0.0f, 1.0f);
  for (std::size_t index = 1; index < std::size(stops); ++index) {
    if (clamped <= stops[index].position) {
      const float span = stops[index].position - stops[index - 1].position;
      return BlendColor(stops[index - 1].color, stops[index].color,
                        span > 0.0f ? (clamped - stops[index - 1].position) / span : 1.0f);
    }
  }
  return kRed;
}

void DrawMeterFill(visage::Canvas& canvas, float x, float y, float width, float height,
                   float level, bool vertical) {
  const float clamped = std::clamp(level, 0.0f, 1.0f);
  if (clamped <= 0.0f) return;
  canvas.setColor(MeterColor(clamped));
  if (vertical)
    canvas.roundedRectangle(x, y + height * (1.0f - clamped), width,
                            std::max(1.0f, height * clamped), 1.0f);
  else
    canvas.roundedRectangle(x, y, std::max(1.0f, width * clamped),
                            height, 1.0f);
}

void DrawStereoMeter(visage::Canvas& canvas, float x, float y, float width, float height,
                     float left, float right, bool vertical) {
  const float levels[2] = { MeterPosition(left), MeterPosition(right) };
  canvas.setColor(kTrack);
  canvas.roundedRectangle(x, y, width, height, 3.0f);
  for (int channel = 0; channel < 2; ++channel) {
    const float level = levels[channel];
    if (vertical) {
      const float lane_width = (width - 3.0f) * 0.5f;
      const float lane_x = x + 1.0f + channel * (lane_width + 1.0f);
      DrawMeterFill(canvas, lane_x, y + 1.0f, lane_width, height - 2.0f, level, true);
    }
    else {
      const float lane_height = (height - 3.0f) * 0.5f;
      const float lane_y = y + 1.0f + channel * (lane_height + 1.0f);
      DrawMeterFill(canvas, x + 1.0f, lane_y, width - 2.0f, lane_height, level, false);
    }
  }
  canvas.setColor(BlendColor(kTextMuted, kRed, 0.55f));
  if (vertical)
    canvas.roundedRectangle(x + 1.0f, y + 1.0f, width - 2.0f, 1.0f, 0.5f);
  else
    canvas.roundedRectangle(x + width - 2.0f, y + 1.0f, 1.0f, height - 2.0f, 0.5f);
}

void DrawMonoMeter(visage::Canvas& canvas, float x, float y, float width, float height,
                   float level, bool vertical) {
  const float position = MeterPosition(level);
  canvas.setColor(kTrack);
  canvas.roundedRectangle(x, y, width, height, 3.0f);
  if (vertical) {
    DrawMeterFill(canvas, x + 1.0f, y + 1.0f, width - 2.0f, height - 2.0f,
                  position, true);
  } else {
    DrawMeterFill(canvas, x + 1.0f, y + 1.0f, width - 2.0f, height - 2.0f,
                  position, false);
  }
  canvas.setColor(BlendColor(kTextMuted, kRed, 0.55f));
  if (vertical)
    canvas.roundedRectangle(x + 1.0f, y + 1.0f, width - 2.0f, 1.0f, 0.5f);
  else
    canvas.roundedRectangle(x + width - 2.0f, y + 1.0f, 1.0f, height - 2.0f, 0.5f);
}

constexpr float kRackStripWidth = 135.0f;
constexpr float kRackStripMinHeight = 380.0f;
constexpr float kRackStripRadius = 10.0f;
constexpr float kRackStripBorderInset = 1.5f;
constexpr float kSettingsTabHeight = 16.0f;
constexpr float kSettingsButtonGap = 7.0f;
constexpr float kRackFaderMaxLength = 323.0f;
enum class RackMonitorMode { Slider, Rotary, Fader };

struct RackMonitorPresentation {
  RackMonitorMode mode = RackMonitorMode::Slider;
  float diameter = 48;
  float compact_slot = 20;

  static RackMonitorPresentation forHeight(float height, RackMonitorMode previous) {
    const float threshold = previous == RackMonitorMode::Fader ? 770 : 790;
    const auto mode = height >= threshold ? RackMonitorMode::Fader :
                      height >= 535 ? RackMonitorMode::Rotary : RackMonitorMode::Slider;
    const float diameter = std::round(std::clamp((height - 260) * 0.14f + 38, 48.0f, 65.0f));
    const float room = std::clamp((height - kRackStripMinHeight) /
                                  (535 - kRackStripMinHeight), 0.0f, 1.0f);
    return {mode, diameter, std::lerp(20.0f, diameter, room)};
  }
};

constexpr float kRackGap = 6.0f;

visage::Bounds BoundsInWindow(const visage::Frame& frame) {
  return frame.localBounds() * frame.windowScale() + frame.positionInWindow();
}

// Scrolled children remain logically visible in Visage even outside their clip.
bool CanPaintMeter(const visage::Frame& frame) {
  if (!frame.isDrawing() || frame.width() <= 0 || frame.height() <= 0)
    return false;
  auto visible = BoundsInWindow(frame);
  for (auto* parent = frame.parent(); parent; parent = parent->parent()) {
    visible = visible.intersection(BoundsInWindow(*parent));
    if (visible.width() <= 0 || visible.height() <= 0) return false;
  }
  return true;
}

constexpr float kRackMeterFloorDb = -60.0f;

float RackMeterDb(float amplitude) {
  return 20.0f * std::log10(std::max(amplitude, 0.001f));
}

float RackMeterPosition(float amplitude) {
  return std::clamp(1.0f - RackMeterDb(amplitude) / kRackMeterFloorDb, 0.0f, 1.0f);
}

std::string FormatRackPeak(float amplitude) {
  if (amplitude <= 0.001f)
    return "PK −∞ dBFS";
  std::ostringstream label;
  label << "PK ";
  if (amplitude > 1.0f) label << '+';
  label << std::fixed << std::setprecision(1) << RackMeterDb(amplitude) << " dBFS";
  return label.str();
}

struct RackMeterGeometry {
  static constexpr float kWidth = 41.0f;
  float x;
  float top;
  float height;

  bool hit(visage::Point point, const visage::Bounds& readout) const {
    return visage::Bounds(x, top, kWidth, height).contains(point) ||
           readout.contains(point);
  }
};

void DrawRackMeter(visage::Canvas& canvas, const RackMeterGeometry& meter, int channels,
                   const std::array<float, 2>& levels, const std::array<float, 2>& markers,
                   std::string_view overload_label) {
  const auto [x, y, height] = meter;
  constexpr float width = RackMeterGeometry::kWidth;
  if (height <= 4)
    return;
  static const auto fill = [] {
    visage::Gradient gradient;
    const auto stop = [&](unsigned int color, float db) {
      gradient.addColorStop(color, db / kRackMeterFloorDb);
    };
    stop(0xfff36b76, 0.0f);
    stop(0xfff36b76, -3.0f);
    stop(0xffedc266, -3.5f);
    stop(0xffedc266, -8.0f);
    stop(0xff69d4aa, -12.0f);
    stop(0xff2c9e9e, kRackMeterFloorDb);
    return visage::Brush::vertical(std::move(gradient));
  }();
  canvas.setColor(0xff0d1c24);
  canvas.roundedRectangle(x, y, width, height, 3);
  const float lane_width = (width - static_cast<float>(channels + 1) * 2.0f) /
                           static_cast<float>(channels);
  const float inner_height = std::max(0.0f, height - 4.0f);
  for (int index = 0; index < channels; ++index) {
    const auto channel = static_cast<std::size_t>(index);
    const float lane_x = x + 2 + static_cast<float>(index) * (lane_width + 2);
    const float fill_height = RackMeterPosition(levels[channel]) * inner_height;
    canvas.setColor(0xff213941);
    canvas.roundedRectangle(lane_x, y + 2, lane_width, inner_height, 1);
    if (fill_height >= 1.0f) {
      canvas.saveState();
      canvas.trimClampBounds(lane_x, y + 2 + inner_height - fill_height,
                             lane_width, fill_height);
      canvas.setColor(fill);
      canvas.roundedRectangle(lane_x, y + 2, lane_width, inner_height, 1);
      canvas.restoreState();
    }
    if (markers[channel] > 0.001f) {
      const float position = RackMeterPosition(markers[channel]);
      canvas.setColor(0xffeaf2f4);
      canvas.fill(lane_x, y + 2 + (inner_height - 1) * (1 - position), lane_width, 1);
    }
  }

  if (!overload_label.empty()) {
    const float badge_height = std::min(12.0f, inner_height);
    const float badge_width = overload_label == "INPUT OVER" ? 56.0f : width - 4;
    const float badge_left = x + (width - badge_width) / 2;
    canvas.setColor(0xff48252e);
    canvas.roundedRectangle(badge_left, y + 2, badge_width, badge_height, 2);
    DrawHeading(canvas, std::string(overload_label), 8, kRed,
                badge_left, y + 2, badge_width, badge_height, visage::Font::kCenter);
  }

  // Keep tick text apart as the monitor lane changes height.
  const int step = height >= 120 ? 6 : height >= 66 ? 12 : height >= 40 ? 20 : 60;
  for (int db = 0; db <= 60; db += step) {
    const float tick_y = y + 2 + inner_height * static_cast<float>(db) / 60.0f;
    DrawText(canvas, db ? "−" + std::to_string(db) : "0", 9, 0xff91a9b3,
             x + width + 3, tick_y - 6, 24, 12);
  }
}

bool IsHorizontalWheel(const visage::MouseEvent& event) {
  return event.isShiftDown() ||
         std::abs(event.precise_wheel_delta_x) > std::abs(event.precise_wheel_delta_y);
}

class RackVerticalScroll : public visage::ScrollableFrame {
public:
  using ScrollableFrame::ScrollableFrame;

  void resized() override {
    ScrollableFrame::resized();
    if (kNativeRack) {
      constexpr float inset = 8;
      constexpr float bar_width = 8;
      setScrollBarBounds(std::max(0.0f, width() - bar_width - 1), inset, bar_width,
                         std::max(0.0f, height() - 2 * inset));
    }
  }

  bool mouseWheel(const visage::MouseEvent& event) override {
    if (kNativeRack && IsHorizontalWheel(event))
      return false;
    return ScrollableFrame::mouseWheel(event);
  }
};

class ControlHelp {
public:
  virtual ~ControlHelp() = default;
  virtual std::string_view helpAt(visage::Point point) const = 0;
};

struct HelpRegion {
  visage::Bounds bounds;
  std::string_view message;
};

std::string_view HelpAt(visage::Point point, std::initializer_list<HelpRegion> regions) {
  for (const auto& region : regions)
    if (region.bounds.contains(point))
      return region.message;
  return {};
}

class ChannelStrip : public visage::Frame, public ControlHelp {
public:
  enum class Kind { Local, Remote };
  enum class Readout { PrimaryGain, MonitorGain, PrimaryPan, MonitorPan };

  ChannelStrip(LocalInputState state, int index)
      : Frame("local-strip-" + std::to_string(index)), kind_(Kind::Local),
        index_(state.route_index >= 0 ? state.route_index : index),
        title_(std::move(state.source_pair)), detail_("Track input"),
        enabled_(state.send_enabled), primary_level_(state.send_level),
        monitor_level_(state.monitor_level),
        send_pan_(state.send_pan), send_muted_(state.send_muted),
        send_solo_(state.send_solo), overload_(state.overload),
        pan_(state.monitor_pan), muted_(state.monitor_muted),
        solo_(state.monitor_solo), audition_send_(state.audition_send),
        output_pair_index_(state.output_pair_index),
        channel_mode_(state.channel_mode), bitrate_(state.bitrate),
        source_choices_(std::move(state.source_choices)),
        source_menu_choices_(std::move(state.source_menu_choices)),
        source_channel_index_(state.source_channel_index),
        selected_source_index_(state.selected_source_index), available_(state.available),
        uses_live_meter_(state.uses_live_backend),
        source_channel_count_(state.source_channel_count), meter_left_(state.activity_left),
        meter_right_(state.activity_right),
        monitor_meter_left_(state.monitor_activity_left),
        monitor_meter_right_(state.monitor_activity_right) {
    configureLayout();
    configureTrackNameEditor(state.custom_name);
    configureValueEditors();
  }

  ChannelStrip(RemoteChannelState state, int index)
      : Frame("remote-strip-" + std::to_string(index)), kind_(Kind::Remote),
        index_(state.choice_index >= 0 ? state.choice_index : index),
        title_(std::move(state.channel)), detail_(std::move(state.participant)),
        enabled_(state.receive_enabled), primary_level_(state.mix_level),
        monitor_level_(state.monitor_level), send_pan_(state.pan),
        send_muted_(state.muted), send_solo_(state.solo),
        pan_(state.monitor_pan), muted_(state.monitor_muted),
        solo_(state.monitor_solo), audition_send_(state.audition_record),
        output_pair_index_(state.output_pair_index), channel_mode_(state.channel_mode),
        available_(state.controls_enabled),
        uses_live_meter_(state.choice_index >= 0),
        source_channel_count_(state.channel_count), meter_left_(state.activity_left),
        meter_right_(state.activity_right),
        monitor_meter_left_(state.monitor_activity_left),
        monitor_meter_right_(state.monitor_activity_right) {
    configureLayout();
    if (kNativeRack) configureTrackNameEditor({});
    configureValueEditors();
  }

  void setRackMonitorPresentation(RackMonitorPresentation presentation) {
    if (rack_drag_ == Readout::MonitorGain) {
      pending_monitor_presentation_ = presentation;
      return;
    }
    const bool mode_changed = rack_monitor_.mode != presentation.mode;
    const bool size_changed = rack_monitor_.diameter != presentation.diameter ||
                              rack_monitor_.compact_slot != presentation.compact_slot;
    if (!mode_changed && !size_changed) {
      monitor_presentation_initialized_ = true;
      return;
    }
    if (mode_changed && monitor_presentation_initialized_) {
      const auto before = rackLane(false);
      const auto after = monitorLaneFor(presentation);
      monitor_split_offset_ = before.top - after.top;
      monitor_bottom_offset_ = before.bottom - after.bottom;
      monitor_transition_ = 0;
    }
    monitor_presentation_initialized_ = true;
    rack_monitor_ = presentation;
    positionValueEditors();
    redraw();
  }

  const std::string& rackOrderName() const { return title_; }
  const std::string& rackDragCaption() const { return rack_track_name_.empty() ? title_ : rack_track_name_; }

  visage::Bounds guideSettingsDrawer() const {
    const auto tab = relativeBounds(&settings_tab_);
    const float bottom = std::min(height(), relativeBounds(&settings_scroll_).bottom());
    return {tab.x(), tab.y(), tab.width(), std::max(tab.height(), bottom - tab.y())};
  }
  visage::Bounds guideSettingsInput() const { return settingsLayout().input; }

  void setSettingsViewportHeight(float height) {
    if (settings_viewport_height_ == height) return;
    settings_viewport_height_ = height;
    if (rack_settings_visible_) layoutSettingsBoard();
  }

  void revealSettingsInput() {
    const auto target = settingsLayout().input;
    const float view_height = settings_scroll_.height();
    const float max_scroll = std::max(0.0f, settings_board_.height() - view_height);
    settings_scroll_.setYPosition(std::clamp(target.bottom() - view_height, 0.0f, max_scroll));
  }

  void setRackParticipant(unsigned int accent) { rack_accent_ = accent; }

  bool rackSettingsOpen() const { return rack_settings_visible_; }
  std::function<void()> onSettingsTabToggled;

  void setRackSettingsVisible(bool visible) {
    if (onGroupDisclosure || rack_settings_visible_ == visible)
      return;
    rack_settings_visible_ = visible;
    if (!visible && name_editor_.hasKeyboardFocus()) requestKeyboardFocus();
    settings_scroll_.setIgnoresMouseEvents(!visible, visible);
    if (visible) {
      settings_scroll_.setVisible(true);
      settings_scroll_.setYPosition(0);
    }
    layoutSettingsBoard();
    settings_tab_.redraw();
    redraw();
  }

  void setRackTrackName(const std::string& name) {
    if (rack_track_name_ == name) return;
    rack_track_name_ = name;
    if (!name_editor_.hasKeyboardFocus())
      name_editor_.setText(name);
    redraw();
  }

  void setRackGroup(std::string detail, bool collapsed, bool all_sends = false) {
    detail_ = std::move(detail);
    group_collapsed_ = collapsed;
    all_sends_group_ = all_sends;
    if (settings_tab_.isVisible()) settings_tab_.setVisible(false);
    redraw();
  }

  std::function<void()> onGroupDisclosure;

  void setInlineEditorCoordinator(InlineEditorCoordinator* coordinator) {
    inline_editor_coordinator_ = coordinator;
  }

  std::function<void(int, bool)> onEnabledChanged;
  std::function<void(int, int)> onSourceChanged;
  std::function<void(int, int, int)> onSourceMappingChanged;
  std::function<void(int, const std::string&)> onNameChanged;
  std::function<void(int, double)> onPrimaryLevelChanged;
  std::function<void(int, double)> onSendPanChanged;
  std::function<void(int, bool)> onSendMutedChanged;
  std::function<void(int, bool)> onSendSoloChanged;
  std::function<void(int)> onClipResetRequested;
  std::function<void(int, double)> onMonitorLevelChanged;
  std::function<void(int, bool)> onMutedChanged;
  std::function<void(int, bool)> onSoloChanged;
  std::function<void(int, double)> onPanChanged;
  std::function<void(int, bool)> onAuditionSendChanged;
  std::function<void(int, int)> onOutputPairChanged;
  std::function<void(int, int)> onChannelModeChanged;
  std::function<void(int, int)> onBitrateChanged;
  std::function<void(int)> onRemoveRequested;

  int routeIndex() const { return index_; }
  int meterChannelCount() const { return source_channel_count_; }
  void setActiveOutputChannelCount(int count) {
    count = std::clamp(count, 2, 16);
    if (active_output_channel_count_ == count) return;
    active_output_channel_count_ = count;
    redraw();
  }

  void setLocalState(const LocalInputState& state) {
    if (kind_ != Kind::Local)
      return;
    title_ = state.source_pair;
    name_editor_.setDefaultText(state.source_pair);
    setRackTrackName(state.custom_name);
    source_choices_ = state.source_choices;
    source_menu_choices_ = state.source_menu_choices;
    source_channel_index_ = state.source_channel_index;
    selected_source_index_ = state.selected_source_index;
    available_ = state.available;
    server_limited_ = state.server_limited;
    source_channel_count_ = state.source_channel_count;
    uses_live_meter_ = state.uses_live_backend;
    enabled_ = state.send_enabled;
    if (!primary_drag_active_ && rack_drag_ != Readout::PrimaryGain && !isEditing(Readout::PrimaryGain))
      primary_level_ = state.send_level;
    if (rack_drag_ != Readout::PrimaryPan && !isEditing(Readout::PrimaryPan))
      send_pan_ = state.send_pan;
    send_muted_ = state.send_muted;
    send_solo_ = state.send_solo;
    overload_ = state.overload;
    if (!monitor_drag_active_ && rack_drag_ != Readout::MonitorGain && !isEditing(Readout::MonitorGain))
      monitor_level_ = state.monitor_level;
    if (rack_drag_ != Readout::MonitorPan && !isEditing(Readout::MonitorPan))
      pan_ = state.monitor_pan;
    muted_ = state.monitor_muted;
    solo_ = state.monitor_solo;
    audition_send_ = state.audition_send;
    output_pair_index_ = state.output_pair_index;
    channel_mode_ = state.channel_mode;
    bitrate_ = state.bitrate;
    meter_left_.Push(state.activity_left);
    meter_right_.Push(state.activity_right);
    monitor_meter_left_.Push(state.monitor_activity_left);
    monitor_meter_right_.Push(state.monitor_activity_right);
    if (isVisible() != available_) setVisible(available_);
    if (!kNativeRack) {
      layout().setHeight(available_ ? 178_px : 0_px);
      layout().setMarginBottom(available_ ? 10_px : 0_px);
    }
    refreshStripVisuals();
  }

  void setRemoteState(const RemoteChannelState& state) {
    if (kind_ != Kind::Remote)
      return;
    enabled_ = state.receive_enabled;
    if (onGroupDisclosure)
      uses_live_meter_ = state.participant_user_index >= 0;
    if (rack_drag_ != Readout::PrimaryGain && !isEditing(Readout::PrimaryGain))
      primary_level_ = state.mix_level;
    if (rack_drag_ != Readout::PrimaryPan && !isEditing(Readout::PrimaryPan))
      send_pan_ = state.pan;
    send_muted_ = state.muted;
    send_solo_ = state.solo;
    if (rack_drag_ != Readout::MonitorGain && !isEditing(Readout::MonitorGain))
      monitor_level_ = state.monitor_level;
    if (rack_drag_ != Readout::MonitorPan && !isEditing(Readout::MonitorPan))
      pan_ = state.monitor_pan;
    muted_ = state.monitor_muted;
    solo_ = state.monitor_solo;
    audition_send_ = state.audition_record;
    output_pair_index_ = state.output_pair_index;
    channel_mode_ = state.channel_mode;
    source_channel_count_ = state.channel_count;
    meter_left_.Push(state.activity_left);
    meter_right_.Push(state.activity_right);
    monitor_meter_left_.Push(state.monitor_activity_left);
    monitor_meter_right_.Push(state.monitor_activity_right);
    refreshStripVisuals();
  }

  void refreshStripVisuals() {
    if (kNativeRack && !CanPaintMeter(*this)) {
      settings_refresh_pending_ = true;
      return;
    }
    if (rack_settings_visible_) settings_board_.redraw();
    settings_refresh_pending_ = false;
    redraw();
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(rack_accent_ ? BlendColor(kPanelRaised, rack_accent_, 0.10f)
                                : kPanelRaised);
    canvas.roundedRectangle(0.0f, 0.0f, width(), height(), kRackStripRadius);
    canvas.setColor(rack_accent_ ? BlendColor(kBorder, rack_accent_, 0.46f) : kBorder);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1.0f, height() - 1.0f,
                                  kNativeRack ? kRackStripRadius : 12.0f, 1.0f);

    if (kNativeRack) {
      drawRackStrip(canvas);
      if (settings_scroll_.isVisible() && settings_progress_ > 0) {
        const float edge = settings_tab_.y();
        canvas.setColor(visage::Brush::vertical(0x00101e27, 0xb0101e27));
        canvas.fill(2, edge - 17, width() - 4, 17);
        canvas.saveState();
        canvas.trimClampBounds(0, settings_tab_.bottom(), width(), height() - settings_tab_.bottom());
        canvas.setColor(visage::Brush::vertical(0xff2b4953, 0xff1c333d));
        drawRackStripInterior(canvas);
        canvas.restoreState();
      }
      return;
    }

    if (kind_ == Kind::Local) {
      std::string source_label = "Choose DAW input  ▾";
      for (const auto& choice : source_menu_choices_)
        if (choice.selected) { source_label = choice.label + "  ▾"; break; }
      DrawButton(canvas, source_label, 16.0f, 42.0f, 142.0f, 20.0f);
      DrawButton(canvas, channelModeLabel() + "  ▾", 16.0f, 68.0f, 86.0f, 20.0f);
      DrawButton(canvas, bitrateLabel() + "  ▾", 106.0f, 68.0f, 52.0f, 20.0f);
    }
    else {
      DrawText(canvas, title_, 17.0f, kText, 16.0f, 13.0f, 150.0f, 24.0f);
      DrawText(canvas, detail_, 12.0f, kTextMuted, 16.0f, 36.0f, 150.0f, 18.0f);
    }
    const float action_y = 140.0f;
    DrawToggle(canvas, enabled_, 16.0f, action_y);
    DrawText(canvas, server_limited_ ? "SERVER LIMIT" : (enabled_ ? "ON" : "OFF"),
             11.0f, server_limited_ ? kAmber : kTextMuted, 57.0f, action_y - 1.0f,
             server_limited_ ? 100.0f : 45.0f, 20.0f);
    if (kind_ == Kind::Local)
      DrawButton(canvas, "REMOVE", 98.0f, 138.0f, 60.0f, 24.0f);

    const float control_x = kind_ == Kind::Remote ? 172.0f : 190.0f;
    const float available = std::max(0.0f, width() - control_x - 18.0f);
    constexpr float lane_gap = 42.0f;
    const float group_width = (available - lane_gap) * 0.5f;
    const float monitor_x = control_x + group_width + lane_gap;
    const float pulse = 0.58f + 0.28f * std::sin(activity_phase_);
    const float meter_left =
        uses_live_meter_ ? meter_left_.level() : primary_level_ * pulse;
    const float meter_right = uses_live_meter_
                                  ? meter_right_.level()
                                  : primary_level_ *
                                        (0.72f + 0.20f * std::sin(activity_phase_ + 1.3f));
    const float meter_height = 140.0f;
    if (source_channel_count_ == 1)
      DrawMonoMeter(canvas, control_x - 22.0f, 18.0f, 8.0f, meter_height, meter_left, true);
    else
      DrawStereoMeter(canvas, control_x - 25.0f, 18.0f, 12.0f, meter_height,
                      meter_left, meter_right, true);
    if (kind_ == Kind::Local && overload_.any()) {
      canvas.setColor(kRed);
      canvas.roundedRectangle(control_x - 27.0f, 8.0f, 16.0f, 7.0f, 2.0f);
    }
    const float monitor_meter_left =
        uses_live_meter_ ? monitor_meter_left_.level() : monitor_level_ * pulse;
    const float monitor_meter_right =
        uses_live_meter_
            ? monitor_meter_right_.level()
            : monitor_level_ *
                  (0.72f + 0.20f * std::sin(activity_phase_ + 1.3f));
    if (source_channel_count_ == 1)
      DrawMonoMeter(canvas, monitor_x - 22.0f, 18.0f, 8.0f,
                    meter_height, monitor_meter_left, true);
    else
      DrawStereoMeter(canvas, monitor_x - 25.0f, 18.0f, 12.0f,
                      meter_height, monitor_meter_left,
                      monitor_meter_right, true);
    drawControlGroup(canvas, kind_ == Kind::Remote ? "RECORD" : "SEND",
                     primary_level_, control_x, group_width, kAmber);
    drawControlGroup(canvas, "MONITOR", monitor_level_, monitor_x,
                     group_width, kCyan);
    drawLocalPanMuteSoloAndRouting(canvas, control_x, group_width);
  }

  void mouseDown(const visage::MouseEvent& event) override {
    primary_drag_active_ = false;
    monitor_drag_active_ = false;
    rack_drag_.reset();
    if (!event.isLeftButton())
      return;

    if (event.repeatClickCount() == 2 && openReadoutEditor(event.position))
      return;
    if (inline_editor_coordinator_)
      inline_editor_coordinator_->commitActive();
    if (kNativeRack) {
      rackMouseDown(event);
      return;
    }
    if (event.repeatClickCount() == 2 && resetContinuousControl(event.position))
      return;

    if (kind_ == Kind::Local && event.position.x >= 155.0f &&
        event.position.x <= 184.0f && event.position.y >= 4.0f &&
        event.position.y <= 166.0f) {
      if (onClipResetRequested) onClipResetRequested(index_);
      overload_ = {};
      redraw();
      return;
    }

    if (kind_ == Kind::Local && event.position.x < 170.0f &&
        event.position.y >= 38.0f && event.position.y < 65.0f) {
      showSourceMenu(16.0f, 45.0f);
      return;
    }
    if (kind_ == Kind::Local && event.position.x < 170.0f &&
        event.position.y >= 65.0f && event.position.y < 96.0f) {
      if (event.position.x < 104.0f)
        showModeMenu();
      else
        showBitrateMenu();
      return;
    }
    if (kind_ == Kind::Local && event.position.x >= 92.0f &&
        event.position.x < 170.0f && event.position.y > 132.0f) {
      if (onRemoveRequested) onRemoveRequested(index_);
      return;
    }
    if (event.position.x < 92.0f && event.position.y > 132.0f) {
      enabled_ = !enabled_;
      if (onEnabledChanged)
        onEnabledChanged(index_, enabled_);
      redraw();
      return;
    }
    if (handleLowerControls(event.position)) return;
    updateLevels(event.position);
  }

  void mouseDrag(const visage::MouseEvent& event) override {
    if (kNativeRack) {
      if (rack_drag_)
        updateRackControl(*rack_drag_, event.position, false);
    } else if (primary_drag_active_ || monitor_drag_active_ || pan_drag_active_ ||
               send_pan_drag_active_) {
      updateLevels(event.position);
    }
  }

  void mouseUp(const visage::MouseEvent&) override {
    primary_drag_active_ = false;
    monitor_drag_active_ = false;
    pan_drag_active_ = false;
    send_pan_drag_active_ = false;
    rack_drag_.reset();
    if (pending_monitor_presentation_) {
      setRackMonitorPresentation(*pending_monitor_presentation_);
      pending_monitor_presentation_.reset();
    }
  }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Pointing);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

  void advanceMeterAnimation(float seconds) {
    if (kNativeRack) {
      if (monitor_transition_ < 1) {
        monitor_transition_ = std::min(1.0f, monitor_transition_ + seconds / 0.16f);
        positionValueEditors();
      }
      const auto target = rack_settings_visible_ ? 1.0f : 0.0f;
      if (settings_progress_ != target) {
        const float step = std::clamp(seconds / 0.22f, 0.0f, 1.0f);
        settings_progress_ += std::clamp(target - settings_progress_, -step, step);
        layoutSettingsBoard();
        if (settings_progress_ <= 0.0f) {
          settings_scroll_.setVisible(false);
          settings_tab_.redraw();
        }
      }
    }
    activity_phase_ += 0.37f;
    if (activity_phase_ > 6.2831853f)
      activity_phase_ -= 6.2831853f;
    if (uses_live_meter_) {
      meter_left_.Advance(seconds);
      meter_right_.Advance(seconds);
      monitor_meter_left_.Advance(seconds);
      monitor_meter_right_.Advance(seconds);
    }
    if (!kNativeRack || CanPaintMeter(*this)) {
      if (settings_refresh_pending_) refreshStripVisuals();
      else redraw();
    }
  }

  std::array<float, 6> rackControlYInWindow() const {
    const auto primary = rackLane(true);
    const auto monitor = rackLane(false);
    const auto y = [&](float position) {
      return positionInWindow().y + position * windowScale();
    };
    return {y(primary.faderTop()), y(primary.faderBottom()), y(primary.bottom - 28),
            y(monitor.top), y(monitor.bottom - 44), y(monitor.bottom - 28)};
  }

  bool settingsFooterHasClearance() const {
    const float gap = std::round(height() - kSettingsTabHeight) -
                      (rackLane(false).bottom - 6);
    return gap + 0.5f >= kSettingsButtonGap;
  }

  std::vector<std::string> validateSettingsOverlay() {
    std::vector<std::string> errors;
    if (!kNativeRack || width() <= 0 || height() <= 0)
      return errors;
    advanceMeterAnimation(0.25f);
    const auto original_name = rack_track_name_;
    const auto original_name_callback = onNameChanged;
    const bool original_open = rack_settings_visible_;
    const auto original_primary = rackLane(true);
    const auto original_monitor = rackLane(false);
    setRackSettingsVisible(false);
    advanceMeterAnimation(0.25f);
    const float closed_tab_y = settings_tab_.y();
    visage::MouseEvent click;
    click.button_id = visage::kMouseButtonLeft;
    click.button_state = visage::kMouseButtonLeft;
    click.position = {settings_tab_.width() / 2, settings_tab_.height() / 2};
    const auto click_tab = [&] {
      const auto tab_bounds = relativeBounds(&settings_tab_);
      if (frameAtPoint({tab_bounds.xCenter(), tab_bounds.yCenter()}) != &settings_tab_)
        errors.emplace_back(name() + " settings tab did not receive pointer input");
      settings_tab_.processMouseDown(click);
      settings_tab_.processMouseUp(click);
    };
    click_tab();
    advanceMeterAnimation(0.11f);
    if (!rack_settings_visible_ || settings_tab_.y() >= closed_tab_y)
      errors.emplace_back(name() + " settings tab did not start opening the drawer");
    const float mid_tab_y = settings_tab_.y();
    advanceMeterAnimation(0.25f);
    if (settings_tab_.y() >= mid_tab_y)
      errors.emplace_back(name() + " settings tab skipped the slide animation");
    const auto field = relativeBounds(&name_editor_);
    const visage::Point name_position(field.xCenter(), field.yCenter());
    if (frameAtPoint(name_position) != &name_editor_)
      errors.emplace_back(name() + " settings overlay did not route clicks to the name field");
    const auto primary = rackLane(true);
    const auto monitor = rackLane(false);
    if (primary.top != original_primary.top || primary.bottom != original_primary.bottom ||
        monitor.top != original_monitor.top || monitor.bottom != original_monitor.bottom)
      errors.emplace_back(name() + " settings overlay shifted the mixer controls");
    int changes = 0;
    onNameChanged = [&](int route, const std::string& value) {
      if (route == index_ && value == "Overlay test") ++changes;
    };
    name_editor_.setText("Overlay test");
    commitTrackName();
    if (changes != 1)
      errors.emplace_back(name() + " settings name edit did not reach its callback");
    if (kind_ == Kind::Local) {
      const float original_viewport_height = settings_viewport_height_;
      setSettingsViewportHeight(105);
      revealSettingsInput();
      const auto target = guideSettingsInput();
      if (settings_scroll_.yPosition() <= 0 ||
          target.bottom() > settings_scroll_.yPosition() + settings_scroll_.height() + 1)
        errors.emplace_back(name() + " short settings overlay did not reveal its DAW input");
      setSettingsViewportHeight(original_viewport_height);
      settings_scroll_.setYPosition(0);
    }
    onNameChanged = original_name_callback;
    setRackTrackName(original_name);
    click_tab();
    advanceMeterAnimation(0.25f);
    if (rack_settings_visible_ || settings_tab_.y() != closed_tab_y ||
        frameAtPoint(name_position) == &name_editor_)
      errors.emplace_back(name() + " settings tab did not close or release its overlay");
    setRackSettingsVisible(original_open);
    advanceMeterAnimation(0.25f);
    return errors;
  }

  bool validateAllSendsButtons() {
    const auto press = [this](bool primary, float x, bool& flag,
                              std::function<void(int, bool)>& callback) {
      const auto saved = callback;
      const bool before = flag;
      bool called = false;
      callback = [&](int, bool value) { called = value != before; };
      visage::MouseEvent event;
      event.button_id = visage::kMouseButtonLeft;
      event.button_state = visage::kMouseButtonLeft;
      event.position = {x, rackLane(primary).bottom - 17};
      rackMouseDown(event);
      const bool changed = flag != before;
      flag = before;
      callback = saved;
      redraw();
      return called && changed;
    };
    return press(true, 65, enabled_, onEnabledChanged) &&
           press(false, 25, muted_, onMutedChanged) &&
           press(false, 64, solo_, onSoloChanged) &&
           press(false, 105, audition_send_, onAuditionSendChanged);
  }

  std::vector<std::string> validateInteractions() {
    std::vector<std::string> errors;
    const bool original_enabled = enabled_;
    const float original_primary = primary_level_;
    const float original_monitor = monitor_level_;
    const float original_send_pan = send_pan_;
    const float original_pan = pan_;
    const int original_source_index = selected_source_index_;
    const std::string original_title = title_;

    visage::MouseEvent event;
    event.button_id = visage::kMouseButtonLeft;
    event.button_state = visage::kMouseButtonLeft;
    event.relative_position = { 0.0f, 0.0f };

    // Source selection now opens an explicit popup; it intentionally does not
    // mutate until a menu item is selected.

    const auto faderPoint = [this](bool primary, float fraction, float legacy_x) {
      if (!kNativeRack)
        return visage::Point{legacy_x, 50.0f};
      const auto lane = rackLane(primary);
      if (!primary && rack_monitor_.mode != RackMonitorMode::Fader) {
        const float x = rack_monitor_.mode == RackMonitorMode::Slider
                            ? std::lerp(15.0f, 120.0f, fraction)
                            : std::lerp(42.0f, 93.0f, fraction);
        return visage::Point{x, rackMonitorControlY()};
      }
      return visage::Point{36.0f, std::lerp(lane.faderBottom(), lane.faderTop(), fraction)};
    };
    const auto panPoint = [this](bool primary, float legacy_x) {
      if (!kNativeRack)
        return visage::Point{legacy_x, 108.0f};
      return visage::Point{41.25f, rackLane(primary).bottom - 42.0f};
    };
    event.position = kNativeRack ? visage::Point{105.0f, rackLane(true).bottom - 17.0f}
                                 : visage::Point{30.0f, 146.0f};
    mouseDown(event);
    if (enabled_ == original_enabled)
      errors.emplace_back(name() + " does not respond to a zero-delta toggle click");

    const float control_x = kind_ == Kind::Remote ? 172.0f : 190.0f;
    const float available = std::max(0.0f, width() - control_x - 18.0f);
    const float group_width = (available - 42.0f) * 0.5f;

    const float primary_width = group_width;
    event.position = faderPoint(true, 0.25f, control_x + primary_width * 0.25f);
    mouseDown(event);
    const float expected_primary = GainForSliderPosition(0.25f, kMaximumFaderDb);
    if (std::abs(primary_level_ - expected_primary) > 0.001f)
      errors.emplace_back(name() + " primary fader does not respond to a zero-delta click");

    {
      const float monitor_x = control_x + group_width + 42.0f;
      const bool rotary = kNativeRack && rack_monitor_.mode == RackMonitorMode::Rotary;
      if (rotary) {
        mouseUp(event);
        monitor_level_ = GainForSliderPosition(0.25f, kMaximumFaderDb);
        event.position = {kRackStripWidth / 2, rackMonitorControlY()};
        mouseDown(event);
        if (std::abs(monitor_level_ - GainForSliderPosition(0.25f, kMaximumFaderDb)) > 0.001f)
          errors.emplace_back(name() + " monitor rotary jumped on mouse-down");
        event.position.y -= 55;
        mouseDrag(event);
        mouseUp(event);
      } else {
        event.position = faderPoint(false, 0.75f, monitor_x + group_width * 0.75f);
        mouseDown(event);
      }
      if (std::abs(monitor_level_ -
                   GainForSliderPosition(0.75f, kMaximumFaderDb)) > 0.001f)
        errors.emplace_back(name() + " monitor fader does not respond to a zero-delta click");
    }

    event.repeat_click_count = 2;
    event.position = faderPoint(true, 0.35f, control_x + primary_width * 0.35f);
    mouseDown(event);
    if (std::abs(primary_level_ - 1.0f) > 0.001f)
      errors.emplace_back(name() + " primary fader does not reset to 0 dB on double click");

    {
      monitor_level_ = 0.25f;
      const float monitor_x = control_x + group_width + 42.0f;
      event.position = faderPoint(false, 0.35f, monitor_x + group_width * 0.35f);
      mouseDown(event);
      if (std::abs(monitor_level_ - 1.0f) > 0.001f)
        errors.emplace_back(name() + " monitor fader does not reset to 0 dB on double click");
    }

    {
      const float local_pan_width = std::max(20.0f, group_width - 70.0f);
      send_pan_ = 0.75f;
      event.position = panPoint(true, control_x + local_pan_width * 0.25f);
      mouseDown(event);
      if (std::abs(send_pan_) > 0.001f)
        errors.emplace_back(name() + " send pan fader does not reset to center on double click");

      pan_ = 0.75f;
      const float monitor_x = control_x + group_width + 42.0f;
      event.position = panPoint(false, monitor_x + local_pan_width * 0.25f);
      mouseDown(event);
      if (std::abs(pan_) > 0.001f)
        errors.emplace_back(name() + " monitor pan fader does not reset to center on double click");
    }

    enabled_ = original_enabled;
    primary_level_ = original_primary;
    monitor_level_ = original_monitor;
    send_pan_ = original_send_pan;
    pan_ = original_pan;
    selected_source_index_ = original_source_index;
    title_ = original_title;
    primary_drag_active_ = false;
    monitor_drag_active_ = false;
    redraw();
    return errors;
  }

private:
  void resized() override {
    if (kNativeRack) layoutSettingsBoard();
    else if (kind_ == Kind::Local) name_editor_.setBounds(16.0f, 8.0f, 142.0f, 30.0f);
    positionValueEditors();
  }

  void configureTrackNameEditor(const std::string& name) {
    name_editor_.setDefaultText(title_);
    name_editor_.setText(name);
    rack_track_name_ = name;
    StyleTextField(name_editor_, 11, 7, 4);
    name_editor_.onEnterKey() += [this] {
      commitTrackName();
      requestKeyboardFocus();
    };
    name_editor_.onFocusChange() += [this](bool focused, bool) {
      if (!focused) commitTrackName();
    };
    if (!kNativeRack) {
      addChild(name_editor_);
      return;
    }
    addChild(settings_scroll_, false);
    settings_scroll_.setOnTop(true);
    addChild(settings_tab_);
    settings_tab_.setOnTop(true);
    settings_tab_.setCursorStyle(visage::MouseCursor::Pointing);
    settings_tab_.onDraw() = [this](visage::Canvas& canvas) { drawSettingsTab(canvas); };
    settings_tab_.onMouseDown() += [this](const visage::MouseEvent& event) {
      if (!event.isLeftButton()) return;
      setRackSettingsVisible(!rack_settings_visible_);
      if (onSettingsTabToggled) onSettingsTabToggled();
    };
    settings_scroll_.setScrollBarRounding(3);
    settings_scroll_.setIgnoresMouseEvents(true, false);
    settings_scroll_.addScrolledChild(settings_board_);
    settings_board_.addChild(name_editor_);
    settings_board_.onDraw() = [this](visage::Canvas& canvas) { drawSettingsBoard(canvas); };
    settings_board_.onMouseDown() += [this](const visage::MouseEvent& event) {
      if (event.isLeftButton()) settingsMouseDown(event.position);
    };
  }

  void commitTrackName() {
    const auto entered_name = name_editor_.text().toUtf8();
    if (entered_name == rack_track_name_)
      return;
    rack_track_name_ = entered_name;
    if (onNameChanged) onNameChanged(index_, entered_name);
    redraw();
  }

  struct SettingsLayout {
    visage::Bounds name;
    visage::Bounds input;
    visage::Bounds output;
    visage::Bounds mode;
    visage::Bounds bitrate;
    visage::Bounds remove;
    float height;
  };

  SettingsLayout settingsLayout() const {
    constexpr float inset = 10;
    constexpr float gap = 5;
    const bool local = kind_ == Kind::Local;
    const float w = std::max(0.0f, width() - inset * 2);
    const float mode_width = std::floor((w - gap) * 0.57f);
    return {{inset, 39 - kSettingsTabHeight, w, 25},
            local ? visage::Bounds(inset, 81 - kSettingsTabHeight, w, 24) : visage::Bounds{},
            {inset, (local ? 163.0f : 81.0f) - kSettingsTabHeight, w, 24},
            {inset, 122 - kSettingsTabHeight, mode_width, 23},
            {inset + mode_width + gap, 122 - kSettingsTabHeight, w - mode_width - gap, 23},
            {inset, 194 - kSettingsTabHeight, w, 25},
            (local ? 229.0f : 115.0f) - kSettingsTabHeight};
  }

  void layoutSettingsBoard() {
    if (!settings_tab_.isVisible()) return;
    const auto geometry = settingsLayout();
    const float available = settings_viewport_height_ > 0
        ? std::min(height() - 50, settings_viewport_height_ - 12) : height() - 50;
    const float view_height = std::clamp(available - kSettingsTabHeight, 0.0f, geometry.height);
    const float tab_top = std::round(height() - kSettingsTabHeight -
                                     view_height * settings_progress_);
    settings_tab_.setBounds(0, tab_top, width(), kSettingsTabHeight);
    if (view_height <= 0) return;
    settings_scroll_.setBounds(0, tab_top + kSettingsTabHeight, width(), view_height);
    settings_board_.setBounds(0, 0, width(), geometry.height);
    settings_scroll_.setScrollableHeight(geometry.height, view_height);
    settings_scroll_.setScrollBarBounds(width() - 8, 1, 5, std::max(0.0f, view_height - 9));
    name_editor_.setBounds(geometry.name);
  }

  void drawRackStripInterior(visage::Canvas& canvas, float y_offset = 0) const {
    constexpr float inset = kRackStripBorderInset;
    canvas.roundedRectangle(inset, inset - y_offset, width() - 2 * inset,
                            height() - 2 * inset, kRackStripRadius - inset);
  }

  void drawSettingsTab(visage::Canvas& canvas) {
    const auto bounds = settings_tab_.localBounds();
    const float w = bounds.width();
    const bool hovered = canvas.pointerHoveredIn(bounds);
    const bool pressed = canvas.pointerPressedIn(bounds);
    canvas.setColor(BlendColor(kPanelRaised, kCyan, pressed ? 0.26f : hovered ? 0.16f : 0.06f));
    drawRackStripInterior(canvas, settings_tab_.y());
    canvas.setColor(hovered || rack_settings_visible_ ? ActiveButtonBorder(kCyan) : kBorder);
    canvas.fill(kRackStripBorderInset, 0, w - 2 * kRackStripBorderInset, 1);
    if (w < 24) return;
    const char* label = rack_settings_visible_ || settings_progress_ > 0
        ? (kind_ == Kind::Local ? "SEND SETTINGS" : "REMOTE CHANNEL SETTINGS")
        : (kind_ == Kind::Local ? "SEND SETTINGS" : "REMOTE SETTINGS");
    DrawFittedHeading(canvas, label, 8, 7, dpiScale(), hovered ? kText : 0xffa6cbd1,
                      {6, 0, w - 21, kSettingsTabHeight});
    const float x = w - 9;
    const float y = kSettingsTabHeight / 2;
    const float direction = rack_settings_visible_ ? -1.0f : 1.0f;
    canvas.setColor(hovered ? kText : kTextMuted);
    canvas.segment(x - 3, y + direction * 1.5f, x, y - direction * 1.5f, 1.2f, true);
    canvas.segment(x, y - direction * 1.5f, x + 3, y + direction * 1.5f, 1.2f, true);
  }

  void drawSettingsBoard(visage::Canvas& canvas) {
    const bool local = kind_ == Kind::Local;
    const auto geometry = settingsLayout();
    const auto label = [&](const char* text, const visage::Bounds& field) {
      DrawText(canvas, text, 9, kTextMuted, field.x(), field.y() - 15, field.width(), 14);
    };
    const auto selector = [&](const std::string& text, const visage::Bounds& bounds) {
      DrawDropdown(canvas, text, bounds.x(), bounds.y(), bounds.width(), bounds.height());
    };
    label("CUSTOM TRACK NAME", geometry.name);
    if (local) {
      label("DAW INPUT", geometry.input);
      selector(InputRouteLabel(source_channel_index_, source_channel_count_), geometry.input);
      label("MODE", geometry.mode);
      label("BITRATE", geometry.bitrate);
      selector(channelModeLabel(), geometry.mode);
      selector(bitrateLabel(), geometry.bitrate);
    }
    label("MON OUT", geometry.output);
    selector(outputRouteLabel(), geometry.output);
    if (local) {
      const auto& remove = geometry.remove;
      DrawButton(canvas, "REMOVE SEND", remove.x(), remove.y(), remove.width(), remove.height());
    }
  }

  void settingsMouseDown(visage::Point point) {
    if (!rack_settings_visible_)
      return;
    const bool local = kind_ == Kind::Local;
    const auto geometry = settingsLayout();
    if (geometry.output.contains(point))
      showOutputMenu(geometry.output.x(), geometry.output.bottom());
    else if (local && geometry.input.contains(point))
      showSourceMenu(geometry.input.x(), geometry.input.bottom());
    else if (local && geometry.mode.contains(point))
      showModeMenu();
    else if (local && geometry.bitrate.contains(point))
      showBitrateMenu();
    else if (local && geometry.remove.contains(point) && onRemoveRequested)
      onRemoveRequested(index_);
  }

  visage::Point settingsPopupAnchor(const visage::Bounds& field, visage::Point legacy) const {
    return kNativeRack ? visage::Point{field.x(), field.bottom()} : legacy;
  }

  visage::Frame* settingsMenuAnchor() {
    return kNativeRack && rack_settings_visible_ ? &settings_board_ : this;
  }

  void configureValueEditors() {
    configureValueEditor(primary_gain_editor_, Readout::PrimaryGain);
    configureValueEditor(monitor_gain_editor_, Readout::MonitorGain);
    configureValueEditor(primary_pan_editor_, Readout::PrimaryPan);
    configureValueEditor(monitor_pan_editor_, Readout::MonitorPan);
  }

  void configureValueEditor(visage::TextEditor& editor, Readout readout) {
    editor.setFont(Font(10.0f));
    editor.setJustification(kNativeRack ? visage::Font::kLeft : visage::Font::kRight);
    editor.setMargin(4.0f, 2.0f);
    editor.setMultiLine(false);
    editor.setSelectOnFocus(true);
    editor.setVisible(false);
    editor.setActive(false);
    editor.onEnterKey() += [this, readout] { commitReadout(readout); };
    editor.onEscapeKey() += [this, readout] { closeReadout(readout); };
    editor.onFocusChange() += [this, readout](bool focused, bool) {
      if (!focused && isEditing(readout) && !closing_readout_)
        commitReadout(readout);
    };
    addChild(editor);
  }

  visage::TextEditor& editorFor(Readout readout) {
    switch (readout) {
      case Readout::PrimaryGain: return primary_gain_editor_;
      case Readout::MonitorGain: return monitor_gain_editor_;
      case Readout::PrimaryPan: return primary_pan_editor_;
      case Readout::MonitorPan: return monitor_pan_editor_;
    }
    return primary_gain_editor_;
  }

  const visage::TextEditor& editorFor(Readout readout) const {
    return const_cast<ChannelStrip*>(this)->editorFor(readout);
  }

  bool isEditing(Readout readout) const {
    return editorFor(readout).isVisible();
  }

  void positionValueEditors() {
    if (kNativeRack) {
      for (bool primary : {true, false}) {
        const auto lane = rackLane(primary);
        editorFor(primary ? Readout::PrimaryGain : Readout::MonitorGain)
            .setBounds(rackGainBounds(primary));
        editorFor(primary ? Readout::PrimaryPan : Readout::MonitorPan)
            .setBounds(72.0f, lane.bottom - 67.0f, 55.0f, 16.0f);
      }
      return;
    }
    const float control_x = kind_ == Kind::Remote ? 172.0f : 190.0f;
    const float available = std::max(0.0f, width() - control_x - 18.0f);
    const float group_width = std::max(0.0f, (available - 42.0f) * 0.5f);
    const float monitor_x = control_x + group_width + 42.0f;
    const float pan_width = std::max(20.0f, group_width - 70.0f);
    primary_gain_editor_.setBounds(control_x + group_width * 0.5f, 11.0f,
                                   group_width * 0.5f, 24.0f);
    monitor_gain_editor_.setBounds(monitor_x + group_width * 0.5f, 11.0f,
                                   group_width * 0.5f, 24.0f);
    primary_pan_editor_.setBounds(control_x + pan_width * 0.5f, 74.0f,
                                  pan_width * 0.5f, 24.0f);
    monitor_pan_editor_.setBounds(monitor_x + pan_width * 0.5f, 74.0f,
                                  pan_width * 0.5f, 24.0f);
  }

  bool openReadoutEditor(visage::Point position) {
    const float control_x = kind_ == Kind::Remote ? 172.0f : 190.0f;
    const float available = std::max(0.0f, width() - control_x - 18.0f);
    const float group_width = std::max(0.0f, (available - 42.0f) * 0.5f);
    const float monitor_x = control_x + group_width + 42.0f;
    const float pan_width = std::max(20.0f, group_width - 70.0f);
    std::optional<Readout> readout;
    if (kNativeRack) {
      for (Readout control : {Readout::PrimaryGain, Readout::MonitorGain,
                              Readout::PrimaryPan, Readout::MonitorPan}) {
        if (editorFor(control).bounds().contains(position))
          readout = control;
      }
    } else if (position.y >= 8.0f && position.y <= 36.0f) {
      if (position.x >= control_x + group_width * 0.5f &&
          position.x <= control_x + group_width)
        readout = Readout::PrimaryGain;
      else if (position.x >= monitor_x + group_width * 0.5f &&
               position.x <= monitor_x + group_width)
        readout = Readout::MonitorGain;
    }
    else if (position.y >= 72.0f && position.y <= 101.0f) {
      if (position.x >= control_x + pan_width * 0.5f &&
          position.x <= control_x + pan_width)
        readout = Readout::PrimaryPan;
      else if (position.x >= monitor_x + pan_width * 0.5f &&
               position.x <= monitor_x + pan_width)
        readout = Readout::MonitorPan;
    }
    if (!readout)
      return false;
    for (Readout other : {Readout::PrimaryGain, Readout::MonitorGain,
                          Readout::PrimaryPan, Readout::MonitorPan})
      if (other != *readout)
        closeReadout(other);
    positionValueEditors();
    auto& editor = editorFor(*readout);
    if (inline_editor_coordinator_) {
      inline_editor_coordinator_->begin(
          &editor, [this, selected = *readout] { commitReadout(selected); });
    }
    const bool gain = *readout == Readout::PrimaryGain ||
                      *readout == Readout::MonitorGain;
    const float value =
        *readout == Readout::PrimaryGain ? primary_level_ :
        *readout == Readout::MonitorGain ? monitor_level_ :
        *readout == Readout::PrimaryPan ? send_pan_ : pan_;
    editor.setText(gain ? FormatLevelCompact(value) : FormatPan(value));
    editor.setActive(true);
    editor.setVisible(true);
    editor.requestKeyboardFocus();
    editor.selectAll();
    redraw();
    return true;
  }

  void commitReadout(Readout readout) {
    auto& editor = editorFor(readout);
    if (!editor.isVisible())
      return;
    const std::string text = editor.text().toUtf8();
    if (readout == Readout::PrimaryGain || readout == Readout::MonitorGain) {
      if (const auto value = ParseGain(text)) {
        if (readout == Readout::PrimaryGain) {
          const bool changed = std::abs(primary_level_ - *value) > 0.000001f;
          primary_level_ = *value;
          if (changed && onPrimaryLevelChanged)
            onPrimaryLevelChanged(index_, static_cast<double>(primary_level_));
        }
        else {
          const bool changed = std::abs(monitor_level_ - *value) > 0.000001f;
          monitor_level_ = *value;
          if (changed && onMonitorLevelChanged)
            onMonitorLevelChanged(index_, static_cast<double>(monitor_level_));
        }
      }
    }
    else if (const auto value = ParsePan(text)) {
      if (readout == Readout::PrimaryPan) {
        const bool changed = std::abs(send_pan_ - *value) > 0.000001f;
        send_pan_ = *value;
        if (changed && onSendPanChanged)
          onSendPanChanged(index_, static_cast<double>(send_pan_));
      }
      else {
        const bool changed = std::abs(pan_ - *value) > 0.000001f;
        pan_ = *value;
        if (changed && onPanChanged)
          onPanChanged(index_, static_cast<double>(pan_));
      }
    }
    closeReadout(readout);
  }

  void closeReadout(Readout readout) {
    auto& editor = editorFor(readout);
    if (!editor.isVisible())
      return;
    if (inline_editor_coordinator_)
      inline_editor_coordinator_->end(&editor);
    closing_readout_ = true;
    editor.setActive(false);
    editor.setVisible(false);
    closing_readout_ = false;
    requestKeyboardFocus();
    redraw();
  }

  void showSourceMenu(float x, float y) {
    visage::PopupMenu menu;
    for (std::size_t choice_index = 0; choice_index < source_menu_choices_.size(); ++choice_index) {
      const auto& choice = source_menu_choices_[choice_index];
      menu.addOption(static_cast<int>(choice_index), choice.label)
          .enable(choice.enabled || choice.selected).select(choice.selected);
    }
    menu.onSelection() += [this](int choice_index) {
      if (choice_index < 0 || choice_index >= static_cast<int>(source_menu_choices_.size())) return;
      const auto& choice = source_menu_choices_[static_cast<std::size_t>(choice_index)];
      if (onSourceMappingChanged)
        onSourceMappingChanged(index_, choice.source_channel_index, choice.source_channel_count);
    };
    menu.show(settingsMenuAnchor(), {x, y});
  }

  struct RackLane {
    float top;
    float bottom;
    float faderTop() const { return top + 43.0f; }
    float faderBottom() const { return std::min(bottom - 77.0f, faderTop() + kRackFaderMaxLength); }
  };

  static RackMeterGeometry rackMeter(const RackLane& lane) {
    return {62, lane.faderTop(), lane.faderBottom() - lane.faderTop()};
  }

  static visage::Bounds rackPeakReadout(const RackLane& lane) {
    return {65, lane.top + 18, 62, 20};
  }

  static visage::Bounds rackPanTrack(const RackLane& lane) {
    return {15, lane.bottom - 44, 105, 7};
  }

  static bool rackPanHit(visage::Point point, const RackLane& lane) {
    const auto track = rackPanTrack(lane);
    return visage::Bounds(track.x() - 7, track.y() - 6, track.width() + 14, 17).contains(point);
  }

  RackLane monitorLaneFor(RackMonitorPresentation presentation) const {
    constexpr float start = 55.0f;
    // Leave the extra vertical space available to the settings overlay.
    constexpr float band_height = 43.0f + kRackFaderMaxLength + 77.0f;
    // The lowest button ends six units above the lane bottom.
    constexpr float footer_clearance = kSettingsTabHeight + kSettingsButtonGap - 6;
    const float end = std::clamp(height() - footer_clearance,
                                 kRackStripMinHeight - footer_clearance,
                                 start + 2 * band_height);
    if (presentation.mode == RackMonitorMode::Fader)
      return {(start + end) / 2, end};
    const bool rotary = presentation.mode == RackMonitorMode::Rotary;
    const float bottom = end - (rotary ? 10 : 0);
    const float monitor_height = 117 + presentation.compact_slot;
    return {bottom - monitor_height, bottom};
  }

  RackLane rackLane(bool primary) const {
    auto monitor = monitorLaneFor(rack_monitor_);
    const float remaining = 1 - EaseOut(monitor_transition_);
    monitor.top += monitor_split_offset_ * remaining;
    monitor.bottom += monitor_bottom_offset_ * remaining;
    return primary ? RackLane{55, monitor.top} : monitor;
  }

  float rackMonitorControlY() const {
    const auto lane = rackLane(false);
    return lane.top + 22 + rack_monitor_.compact_slot / 2;
  }

  visage::Bounds rackGainBounds(bool primary) const {
    const auto lane = rackLane(primary);
    if (primary || rack_monitor_.mode == RackMonitorMode::Fader)
      return {8, lane.top + 18, 57, 20};
    return {32, rackMonitorControlY() + rack_monitor_.compact_slot / 2 + 3, 71, 18};
  }

  void drawRackMonitorControl(visage::Canvas& canvas) const {
    const float position = SliderPositionForGain(monitor_level_, kMaximumFaderDb);
    const float center_y = rackMonitorControlY();
    if (rack_monitor_.mode == RackMonitorMode::Slider) {
      DrawSlider(canvas, 15, center_y - 3, 105, position, kCyan);
      return;
    }
    const float diameter = rack_monitor_.diameter;
    constexpr float center_x = kRackStripWidth * 0.5f;
    constexpr float sweep = 4.6f;
    constexpr float bottom_angle = 1.5707963f;
    const float start = bottom_angle + (6.2831853f - sweep) * 0.5f;
    const float x = center_x - diameter * 0.5f;
    const float y = center_y - diameter * 0.5f;
    canvas.setColor(kTrack);
    canvas.arc(x, y, diameter, 4, start + sweep * 0.5f, sweep * 0.5f);
    if (position > 0) {
      const float half_span = position * sweep * 0.5f;
      canvas.setColor(kCyan);
      canvas.arc(x, y, diameter, 4, start + half_span, half_span);
    }
    const float face = diameter - 10;
    canvas.setColor(visage::Brush::radial(0xff314d59, 0xff12242d,
                                          {center_x - 7, center_y - 7}, face * 0.65f));
    canvas.circle(x + 5, y + 5, face);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(x + 5, y + 5, face, face, face / 2, 1);
    const float angle = start + position * sweep;
    canvas.setColor(0xffcff5f7);
    canvas.segment(center_x + std::cos(angle) * face * 0.16f,
                   center_y + std::sin(angle) * face * 0.16f,
                   center_x + std::cos(angle) * face * 0.42f,
                   center_y + std::sin(angle) * face * 0.42f, 2.5f, true);
  }

  void drawRackStrip(visage::Canvas& canvas) {
    constexpr float border_inset = 1.5f;
    const bool group = static_cast<bool>(onGroupDisclosure);
    const bool draggable = !all_sends_group_;
    const bool hovered = draggable && canvas.pointerHoveredIn({0, 0, group ? 105.0f : width(), 50});
    const auto heading_fill = kind_ == Kind::Local ? 0xff203640
        : BlendColor(kPanelRaised, rack_accent_, group ? 0.25f : 0.17f);
    canvas.setColor(BlendColor(heading_fill, group ? rack_accent_ : kText, hovered ? 0.12f : 0.0f));
    canvas.saveState();
    canvas.trimClampBounds(border_inset, border_inset, width() - 2 * border_inset, 48.5f);
    canvas.roundedRectangle(border_inset, border_inset, width() - 2 * border_inset, 60, 11);
    canvas.restoreState();
    if (kind_ == Kind::Local) {
      DrawHeading(canvas, rack_track_name_.empty() ? title_ : rack_track_name_,
               13, kText, 8, 7, 119, 22, visage::Font::kCenter);
      DrawText(canvas, InputRouteLabel(source_channel_index_, source_channel_count_),
               10, kTextMuted, 8, 30, 119, 17, visage::Font::kCenter);
    } else if (onGroupDisclosure) {
      if (all_sends_group_) {
        DrawHeading(canvas, title_, 11, kText, 7, 7, 94, 20, visage::Font::kCenter);
        DrawText(canvas, detail_, 9, kTextMuted, 7, 27, 100, 16, visage::Font::kCenter);
      } else {
        canvas.setColor(rack_accent_);
        canvas.roundedRectangleBorder(6, 12, 23, 23, 5, 1.5f);
        const auto name = visage::String(title_);
        const auto initials = name.isEmpty() ? "?" : name.substring(0, 1).toUtf8();
        DrawHeading(canvas, initials, 13, kText, 6, 12, 23, 23, visage::Font::kCenter);
        DrawHeading(canvas, title_, 11, rack_accent_, 34, 7, 71, 20);
        DrawText(canvas, detail_, 9, kTextMuted, 34, 27, 90, 16);
      }
      DrawButton(canvas, group_collapsed_ ? "›" : "‹", 109, 10, 20, 22);
    } else {
      DrawHeading(canvas, rack_track_name_.empty() ? title_ : rack_track_name_,
               13, kText, 8, 7, 119, 22, visage::Font::kCenter);
      DrawText(canvas, "Monitor " + outputRouteLabel(), 10, kTextMuted,
               8, 30, 119, 17, visage::Font::kCenter);
    }

    for (const bool primary : {true, false}) {
      const auto lane = rackLane(primary);
      const auto accent = primary ? kAmber : kCyan;
      const float gain = primary ? primary_level_ : monitor_level_;
      const float pan = primary ? send_pan_ : pan_;
      auto& left = primary ? meter_left_ : monitor_meter_left_;
      auto& right = primary ? meter_right_ : monitor_meter_right_;
      const float pulse = 0.58f + 0.28f * std::sin(activity_phase_);
      const float meter_left = uses_live_meter_ ? left.level() : gain * pulse;
      const float meter_right = uses_live_meter_ ? right.level() : gain *
          (0.72f + 0.20f * std::sin(activity_phase_ + 1.3f));
      const float top = lane.faderTop();
      canvas.setColor(kBorder);
      if (!primary) canvas.fill(8, lane.top, 119, 1);
      DrawHeading(canvas, primary ? (kind_ == Kind::Local || all_sends_group_ ? "SEND" : "RECORD") : "MONITOR",
               11, accent, 8, lane.top + 2, 119, 16, visage::Font::kCenter);
      if (!isEditing(primary ? Readout::PrimaryGain : Readout::MonitorGain)) {
        const auto b = rackGainBounds(primary);
        const bool compact_monitor = !primary && rack_monitor_.mode != RackMonitorMode::Fader;
        DrawText(canvas, FormatLevel(gain), 11, compact_monitor ? kCyan : kText,
                 b.x(), b.y(), b.width(), b.height(),
                 compact_monitor ? visage::Font::kCenter : visage::Font::kLeft);
      }
      if (primary || rack_monitor_.mode == RackMonitorMode::Fader) {
        const bool mono = source_channel_count_ == 1;
        const float left_peak = uses_live_meter_ ? left.maximum() : meter_left;
        const float right_peak = uses_live_meter_ ? right.maximum() : meter_right;
        const float peak = mono ? left_peak : std::max(left_peak, right_peak);
        const bool post_over = peak >= 1.0f;
        const bool input_over = primary && overload_.input;
        const auto readout = rackPeakReadout(lane);
        DrawText(canvas, FormatRackPeak(peak), 8,
                 post_over ? kRed : kTextMuted, readout.x(), readout.y(),
                 readout.width(), readout.height(), visage::Font::kRight);
        DrawRackFader(canvas, 36.5f, top, lane.faderBottom(), gain, accent);
        DrawRackMeter(canvas, rackMeter(lane), mono ? 1 : 2,
                      {meter_left, meter_right},
                      {uses_live_meter_ ? left.marker() : meter_left,
                       uses_live_meter_ ? right.marker() : meter_right},
                      post_over ? "OVER" : input_over ? "INPUT OVER" : "");
      } else {
        drawRackMonitorControl(canvas);
      }
      const char* pan_label = !primary ? "MON PAN" :
          kind_ == Kind::Local || all_sends_group_ ? "SEND PAN" : "RECORD PAN";
      DrawText(canvas, pan_label, 9, kTextMuted,
               8, lane.bottom - 67, 62, 16);
      if (!isEditing(primary ? Readout::PrimaryPan : Readout::MonitorPan))
        DrawText(canvas, FormatPan(pan), 9, kTextMuted,
                 72, lane.bottom - 67, 55, 16, visage::Font::kRight);
      const auto track = rackPanTrack(lane);
      DrawPanSlider(canvas, track.x(), track.y(), track.width(), pan, accent);
      if (all_sends_group_ && primary) {
        DrawButton(canvas, enabled_ ? "ON" : "OFF", 8, lane.bottom - 28, 119, 22,
                   enabled_, kGreen);
      } else {
        DrawButton(canvas, "M", 8, lane.bottom - 28, 35, 22,
                   primary ? send_muted_ : muted_, kRed);
        DrawButton(canvas, "S", 47, lane.bottom - 28, 35, 22,
                   primary ? send_solo_ : solo_, kAmber);
        DrawButton(canvas, primary ? (server_limited_ ? "LIMIT" : enabled_ ? "ON" : "OFF") : "AUD",
                   86, lane.bottom - 28, 41, 22, primary ? enabled_ : audition_send_,
                   primary ? kGreen : kAmber);
      }
    }
  }

  std::string_view helpAt(visage::Point point) const override {
    if (settings_tab_.isVisible() && relativeBounds(&settings_tab_).contains(point))
      return rack_settings_visible_ ? "Close this channel’s settings."
                                    : "Open this channel’s settings.";
    if (rack_settings_visible_ && relativeBounds(&settings_scroll_).contains(point)) {
      const auto local_point = point - relativeBounds(&settings_board_).topLeft();
      const bool local = kind_ == Kind::Local;
      const auto geometry = settingsLayout();
      const auto help = HelpAt(local_point, {
          {geometry.name, "Set a custom name for this track."},
          {geometry.output, "Route this track to a DAW monitor output."},
      });
      if (!local || !help.empty()) return help;
      return HelpAt(local_point, {
          {geometry.input, "Choose which DAW input feeds this send."},
          {geometry.mode, "Choose the send channel mode."},
          {geometry.bitrate, "Choose the encoding bitrate for this send."},
          {geometry.remove, "Remove this send from the panel."},
      });
    }
    if (point.y < 50)
      return onGroupDisclosure ? "Collapse or expand the channels in this group."
                                : "Drag the channel header to reorder it.";
    const bool primary = point.y < rackLane(true).bottom;
    const auto lane = rackLane(primary);
    if (point.y >= lane.bottom - 28 && point.y <= lane.bottom - 6) {
      if (all_sends_group_ && primary) return "Turn all local broadcasts on or off.";
      return HelpAt(point, {
          {{8, lane.bottom - 28, 35, 22}, "Mute or unmute this signal path."},
          {{47, lane.bottom - 28, 35, 22}, "Solo this signal path."},
          {{86, lane.bottom - 28, 41, 22},
           primary ? "Enable or disable this channel."
                   : "Listen to the send or record path through the monitor output."},
      });
    }
    if (point.y >= lane.bottom - 67 && point.y <= lane.bottom - 33)
      return "Adjust the stereo balance. Double-click the slider to center it.";
    const bool meter = primary || rack_monitor_.mode == RackMonitorMode::Fader;
    if (meter && rackMeter(lane).hit(point, rackPeakReadout(lane))) {
      if (all_sends_group_ && primary)
        return "Highest outgoing peak per side across separate sends. Click to reset PK and OVER.";
      return "Click to reset the maximum peak and OVER indicator.";
    }
    if (rackGainBounds(primary).contains(point))
      return "Double-click the gain value to enter a level.";
    if (point.y >= lane.top + 36 && point.y < lane.bottom - 70)
      return !primary ? "Adjust the level you hear locally."
                      : kind_ == Kind::Local || all_sends_group_ ? "Adjust what the room hears."
                                                                : "Adjust the level sent to the recording.";
    return {};
  }

  void rackMouseDown(const visage::MouseEvent& event) {
    const float x = event.position.x;
    const float y = event.position.y;
    if (x < 8 || x > width() - 8)
      return;
    if (y < 50.0f) {
      if (onGroupDisclosure && (all_sends_group_ || x >= 109))
        onGroupDisclosure();
      return;
    }
    const bool primary = y < rackLane(true).bottom;
    const auto lane = rackLane(primary);
    if ((primary || rack_monitor_.mode == RackMonitorMode::Fader) &&
        rackMeter(lane).hit(event.position, rackPeakReadout(lane))) {
      (primary ? meter_left_ : monitor_meter_left_).ResetPeak();
      (primary ? meter_right_ : monitor_meter_right_).ResetPeak();
      if (primary && overload_.any()) {
        overload_ = {};
        if (onClipResetRequested) onClipResetRequested(index_);
      }
      redraw();
      return;
    }
    const bool compact_gain = !primary && rack_monitor_.mode != RackMonitorMode::Fader;
    const bool rotary = rack_monitor_.mode == RackMonitorMode::Rotary;
    const float radius = rack_monitor_.diameter / 2;
    const bool hits_knob = std::hypot(x - kRackStripWidth / 2, y - rackMonitorControlY()) <= radius;
    if (compact_gain && (rotary ? hits_knob : std::abs(y - rackMonitorControlY()) <= 10)) {
      rack_drag_ = Readout::MonitorGain;
      rotary_origin_y_ = y;
      rotary_origin_position_ = SliderPositionForGain(monitor_level_, kMaximumFaderDb);
    } else if (!compact_gain && x <= 56 && y >= lane.faderTop() - 6 &&
               y <= lane.faderBottom() + 6) {
      rack_drag_ = primary ? Readout::PrimaryGain : Readout::MonitorGain;
    } else if (rackPanHit(event.position, lane)) {
      rack_drag_ = primary ? Readout::PrimaryPan : Readout::MonitorPan;
    }
    if (rack_drag_) {
      updateRackControl(*rack_drag_, event.position, event.repeatClickCount() == 2);
      return;
    }
    if (x < 8 || x > 127 || y < lane.bottom - 28 || y > lane.bottom - 6)
      return;

    auto toggle = [this](bool& value, const std::function<void(int, bool)>& callback) {
      value = !value;
      if (callback) callback(index_, value);
    };
    if (all_sends_group_ && primary)
      toggle(enabled_, onEnabledChanged);
    else if (x <= 43)
      primary ? toggle(send_muted_, onSendMutedChanged) : toggle(muted_, onMutedChanged);
    else if (x >= 47 && x <= 82)
      primary ? toggle(send_solo_, onSendSoloChanged) : toggle(solo_, onSoloChanged);
    else if (x >= 86)
      primary ? toggle(enabled_, onEnabledChanged) : toggle(audition_send_, onAuditionSendChanged);
    redraw();
  }

  void updateRackControl(Readout control, visage::Point position, bool reset) {
    const bool primary = control == Readout::PrimaryGain || control == Readout::PrimaryPan;
    const bool gain = control == Readout::PrimaryGain || control == Readout::MonitorGain;
    const auto lane = rackLane(primary);
    float value;
    if (gain) {
      float fraction = (lane.faderBottom() - position.y) /
                       std::max(1.0f, lane.faderBottom() - lane.faderTop());
      if (!primary && rack_monitor_.mode == RackMonitorMode::Slider)
        fraction = (position.x - 15.0f) / 105.0f;
      if (!primary && rack_monitor_.mode == RackMonitorMode::Rotary)
        fraction = rotary_origin_position_ + (rotary_origin_y_ - position.y) / 110.0f;
      value = reset ? 1.0f : GainForSliderPosition(fraction, kMaximumFaderDb);
      (primary ? primary_level_ : monitor_level_) = value;
    } else {
      const auto track = rackPanTrack(lane);
      value = reset ? 0.0f : std::clamp((position.x - track.x()) / track.width() * 2 - 1,
                                        -1.0f, 1.0f);
      (primary ? send_pan_ : pan_) = value;
    }
    const auto& callback = gain ? (primary ? onPrimaryLevelChanged : onMonitorLevelChanged)
                                : (primary ? onSendPanChanged : onPanChanged);
    if (callback) callback(index_, static_cast<double>(value));
    redraw();
  }

  void configureLayout() {
    if (kNativeRack)
      return;
    layout().setHeight(178_px);
    layout().setFlexShrink(0.0f);
    layout().setMarginBottom(10_px);
  }

  void drawControlGroup(visage::Canvas& canvas, const std::string& label, float value,
                        float x, float group_width, unsigned int accent) {
    DrawText(canvas, label, 11.0f, kTextMuted, x, 15.0f, group_width * 0.5f, 18.0f);
    const bool primary = x < (kind_ == Kind::Remote ? 190.0f : 208.0f);
    if (!isEditing(primary ? Readout::PrimaryGain : Readout::MonitorGain))
      DrawText(canvas, FormatLevel(value), 11.0f, kText, x + group_width * 0.5f,
               15.0f, group_width * 0.5f, 18.0f, visage::Font::kRight);
    DrawSlider(canvas, x, 48.0f, group_width,
               SliderPositionForGain(value, kMaximumFaderDb), accent,
               SliderPositionForGain(1.0f, kMaximumFaderDb));
  }

  std::string channelModeLabel() const {
    const char* mode = channel_mode_ == 1 ? "VOICE" : channel_mode_ == 2 ? "SESSION"
                                                                      : "NORMAL";
    return mode;
  }

  std::string bitrateLabel() const {
    return std::to_string(bitrate_) + "k";
  }

  void showModeWarning(const int mode) {
    visage::PopupMenu confirm;
    const bool voice = mode == 1;
    confirm.addOption(0, voice ? "Others hear this channel as soon as possible"
                               : "Uses the DAW transport and project timeline").enable(false);
    confirm.addOption(1, voice ? "Enable Voice Chat mode" : "Enable Session mode");
    confirm.onSelection() += [this, mode](int choice) {
      if (choice == 1) {
        channel_mode_ = mode;
        if (onChannelModeChanged) onChannelModeChanged(index_, mode);
        redraw();
      }
    };
    confirm.show(settingsMenuAnchor(), settingsPopupAnchor(settingsLayout().mode, {16, 91}));
  }

  void showModeMenu() {
    visage::PopupMenu menu;
    menu.addOption(0, "Normal NINJAM channel").select(channel_mode_ == 0);
    menu.addOption(1, "Voice Chat — sent as soon as possible").select(channel_mode_ == 1);
    menu.addOption(2, "Session Mode — DAW timeline synchronized").select(channel_mode_ == 2);
    menu.onSelection() += [this](int choice) {
      if (choice == 0) {
        channel_mode_ = 0;
        if (onChannelModeChanged) onChannelModeChanged(index_, 0);
      } else if (choice == 1 || choice == 2) {
        showModeWarning(choice);
        return;
      }
      redraw();
    };
    menu.show(settingsMenuAnchor(), settingsPopupAnchor(settingsLayout().mode, {16, 91}));
  }

  void showBitrateMenu() {
    visage::PopupMenu menu;
    const int qualities[] = {32, 64, 96, 128, 200, 300};
    const char* names[] = {"Extra Low", "Default", "Better", "High", "Very High", "Extra High"};
    for (int i = 0; i < 6; ++i)
      menu.addOption(i, std::string(names[i]) + " Quality — approx " +
                            std::to_string(qualities[i]) + "kbps")
          .select(bitrate_ == qualities[i]);
    menu.onSelection() += [this](int choice) {
      if (choice < 0 || choice >= 6) return;
      const int qualities[] = {32, 64, 96, 128, 200, 300};
      bitrate_ = qualities[choice];
      if (onBitrateChanged) onBitrateChanged(index_, bitrate_);
      redraw();
    };
    menu.show(settingsMenuAnchor(), settingsPopupAnchor(settingsLayout().bitrate, {106, 91}));
  }

  std::string outputRouteLabel() const { return OutputRouteLabel(output_pair_index_); }

  void drawPanAndRouting(visage::Canvas& canvas, float control_x, float available) {
    const float pan_width = std::max(90.0f, available * 0.38f);
    DrawText(canvas, "PAN", 10.0f, kTextMuted, control_x, 87.0f, pan_width * 0.5f, 16.0f);
    DrawText(canvas, FormatPan(pan_), 10.0f, kText, control_x + pan_width * 0.5f,
             87.0f, pan_width * 0.5f, 16.0f, visage::Font::kRight);
    DrawPanSlider(canvas, control_x, 116.0f, pan_width, pan_, kCyan);
    const float output_x = control_x + pan_width + 12.0f;
    const float output_width = std::max(100.0f, available - pan_width - 104.0f);
    DrawButton(canvas, outputRouteLabel() + "  ▾", output_x, 102.0f, output_width, 28.0f);
    const float mute_x = output_x + output_width + 8.0f;
    DrawButton(canvas, "M", mute_x, 102.0f, 38.0f, 28.0f, muted_, kRed);
    DrawButton(canvas, "S", mute_x + 42.0f, 102.0f, 38.0f, 28.0f, solo_, kAmber);
    if (kind_ == Kind::Remote && channel_mode_ != 0)
      DrawText(canvas, channel_mode_ == 1 ? "VOICE CHAT" : "SESSION MODE", 9.0f, kAmber,
               16.0f, 58.0f, 142.0f, 16.0f);
  }

  void drawLocalLaneLowerControls(visage::Canvas& canvas, float x, float group_width,
                                  float pan, bool muted, bool solo, unsigned int accent) {
    constexpr float button_width = 30.0f;
    constexpr float button_gap = 4.0f;
    constexpr float control_gap = 6.0f;
    const float pan_width =
        std::max(20.0f, group_width - button_width * 2.0f - button_gap - control_gap);
    DrawText(canvas, "PAN", 10.0f, kTextMuted, x, 78.0f, pan_width * 0.5f, 16.0f);
    const bool primary = x < (kind_ == Kind::Remote ? 190.0f : 208.0f);
    if (!isEditing(primary ? Readout::PrimaryPan : Readout::MonitorPan))
      DrawText(canvas, FormatPan(pan), 10.0f, kText, x + pan_width * 0.5f,
               78.0f, pan_width * 0.5f, 16.0f, visage::Font::kRight);
    DrawPanSlider(canvas, x, 108.0f, pan_width, pan, accent);
    const float button_x = x + pan_width + control_gap;
    DrawButton(canvas, "M", button_x, 94.0f, button_width, 28.0f, muted, kRed);
    DrawButton(canvas, "S", button_x + button_width + button_gap, 94.0f,
               button_width, 28.0f, solo, kAmber);
  }

  void drawLocalPanMuteSoloAndRouting(visage::Canvas& canvas, float control_x,
                                      float group_width) {
    const float monitor_x = control_x + group_width + 42.0f;
    drawLocalLaneLowerControls(canvas, control_x, group_width, send_pan_,
                               send_muted_, send_solo_, kAmber);
    drawLocalLaneLowerControls(canvas, monitor_x, group_width, pan_, muted_, solo_, kCyan);
    const char* audition_off =
        kind_ == Kind::Remote ? "AUDITION RECORD" : "AUDITION SEND";
    const char* audition_on =
        kind_ == Kind::Remote ? "AUDITIONING RECORD" : "AUDITIONING SEND";
    DrawButton(canvas, audition_send_ ? audition_on : audition_off,
               control_x, 136.0f, group_width, 28.0f,
               audition_send_, kAmber);
    DrawButton(canvas, outputRouteLabel() + "  ▾", monitor_x, 136.0f, group_width, 28.0f);
  }

  bool resetContinuousControl(visage::Point position) {
    const float control_x = kind_ == Kind::Remote ? 172.0f : 190.0f;
    const float available = std::max(0.0f, width() - control_x - 18.0f);
    const float group_width = (available - 42.0f) * 0.5f;
    const float primary_width = group_width;
    if (position.y >= 35.0f && position.y <= 75.0f &&
        position.x >= control_x && position.x <= control_x + primary_width) {
      primary_level_ = 1.0f;
      if (onPrimaryLevelChanged) onPrimaryLevelChanged(index_, 1.0);
      redraw();
      return true;
    }
    const float monitor_x = control_x + group_width + 42.0f;
    if (position.y >= 35.0f && position.y <= 75.0f &&
        position.x >= monitor_x && position.x <= monitor_x + group_width) {
      monitor_level_ = 1.0f;
      if (onMonitorLevelChanged) onMonitorLevelChanged(index_, 1.0);
      redraw();
      return true;
    }
    {
      const float local_pan_width = std::max(20.0f, group_width - 70.0f);
      if (position.y >= 88.0f && position.y <= 128.0f &&
          position.x >= control_x && position.x <= control_x + local_pan_width) {
        send_pan_ = 0.0f;
        if (onSendPanChanged) onSendPanChanged(index_, 0.0);
        redraw();
        return true;
      }
      if (position.y >= 88.0f && position.y <= 128.0f &&
          position.x >= monitor_x && position.x <= monitor_x + local_pan_width) {
        pan_ = 0.0f;
        if (onPanChanged) onPanChanged(index_, 0.0);
        redraw();
        return true;
      }
      return false;
    }
  }

  void showOutputMenu(float x, float y) {
    visage::PopupMenu menu;
    for (int first = 0; first + 1 < active_output_channel_count_; first += 2) {
      const int route = first / 2;
      menu.addOption(route, OutputMenuLabel(route))
          .select(output_pair_index_ == route);
    }
    for (int channel = 0; channel < active_output_channel_count_; ++channel) {
      const int route = 8 + channel;
      menu.addOption(route, OutputMenuLabel(route))
          .select(output_pair_index_ == route);
    }
    menu.onSelection() += [this](int choice) {
      if (choice < 0 || choice > 23) return;
      output_pair_index_ = choice;
      if (onOutputPairChanged) onOutputPairChanged(index_, choice);
      redraw();
    };
    menu.show(settingsMenuAnchor(), {x, y});
  }

  bool handleLowerControls(visage::Point position) {
    const float control_x = kind_ == Kind::Remote ? 172.0f : 190.0f;
    const float available = std::max(0.0f, width() - control_x - 18.0f);
    const float group_width = (available - 42.0f) * 0.5f;
    {
      const float monitor_x = control_x + group_width + 42.0f;
      const float pan_width = std::max(20.0f, group_width - 70.0f);
      const auto handle_lane = [this, position, pan_width](float x, bool send_lane) {
        constexpr float button_width = 30.0f;
        constexpr float button_gap = 4.0f;
        constexpr float control_gap = 6.0f;
        const float button_x = x + pan_width + control_gap;
        if (position.y >= 88.0f && position.y <= 128.0f) {
          if (position.x >= x && position.x <= x + pan_width) {
            const float value =
                std::clamp((position.x - x) / pan_width * 2.0f - 1.0f, -1.0f, 1.0f);
            if (send_lane) {
              send_pan_drag_active_ = true;
              send_pan_ = value;
              if (onSendPanChanged)
                onSendPanChanged(index_, static_cast<double>(value));
            } else {
              pan_drag_active_ = true;
              pan_ = value;
              if (onPanChanged)
                onPanChanged(index_, static_cast<double>(value));
            }
            redraw();
            return true;
          }
          if (position.x >= button_x && position.x < button_x + button_width) {
            if (send_lane) {
              send_muted_ = !send_muted_;
              if (onSendMutedChanged) onSendMutedChanged(index_, send_muted_);
            } else {
              muted_ = !muted_;
              if (onMutedChanged) onMutedChanged(index_, muted_);
            }
            redraw();
            return true;
          }
          const float solo_x = button_x + button_width + button_gap;
          if (position.x >= solo_x && position.x < solo_x + button_width) {
            if (send_lane) {
              send_solo_ = !send_solo_;
              if (onSendSoloChanged) onSendSoloChanged(index_, send_solo_);
            } else {
              solo_ = !solo_;
              if (onSoloChanged) onSoloChanged(index_, solo_);
            }
            redraw();
            return true;
          }
        }
        return false;
      };
      if (handle_lane(control_x, true) || handle_lane(monitor_x, false)) return true;
      if (position.y >= 130.0f && position.y <= 172.0f &&
          position.x >= control_x && position.x <= control_x + group_width) {
        audition_send_ = !audition_send_;
        if (onAuditionSendChanged)
          onAuditionSendChanged(index_, audition_send_);
        redraw();
        return true;
      }
      if (position.y >= 130.0f && position.y <= 172.0f &&
          position.x >= monitor_x && position.x <= monitor_x + group_width) {
        showOutputMenu(monitor_x, 164.0f);
        return true;
      }
      return false;
    }
  }

  void updateLevels(visage::Point position) {
    const float control_x = kind_ == Kind::Remote ? 172.0f : 190.0f;
    const float available = std::max(0.0f, width() - control_x - 18.0f);
    const float group_width = (available - 42.0f) * 0.5f;
    if (send_pan_drag_active_) {
      const float pan_width = std::max(20.0f, group_width - 70.0f);
      send_pan_ = std::clamp((position.x - control_x) / pan_width * 2.0f - 1.0f,
                             -1.0f, 1.0f);
      if (onSendPanChanged) onSendPanChanged(index_, static_cast<double>(send_pan_));
      redraw();
      return;
    }
    if (pan_drag_active_) {
      {
        const float monitor_x = control_x + group_width + 42.0f;
        const float pan_width = std::max(20.0f, group_width - 70.0f);
        pan_ = std::clamp((position.x - monitor_x) / pan_width * 2.0f - 1.0f,
                          -1.0f, 1.0f);
        if (onPanChanged) onPanChanged(index_, static_cast<double>(pan_));
        redraw();
        return;
      }
    }
    if (position.y < 35.0f || position.y > 75.0f)
      return;

    const float primary_width = group_width;
    if (position.x >= control_x && position.x <= control_x + primary_width) {
      primary_drag_active_ = true;
      primary_level_ = GainForSliderPosition(
          (position.x - control_x) / primary_width, kMaximumFaderDb);
      if (onPrimaryLevelChanged)
        onPrimaryLevelChanged(index_, static_cast<double>(primary_level_));
      redraw();
    }
    else {
      const float monitor_x = control_x + group_width + 42.0f;
      if (position.x >= monitor_x && position.x <= monitor_x + group_width) {
        monitor_drag_active_ = true;
        monitor_level_ = GainForSliderPosition(
            (position.x - monitor_x) / group_width, kMaximumFaderDb);
        if (onMonitorLevelChanged)
          onMonitorLevelChanged(index_, static_cast<double>(monitor_level_));
        redraw();
      }
    }
  }

  bool rack_settings_visible_ = false;
  float settings_progress_ = 0.0f;
  float settings_viewport_height_ = 0.0f;
  std::string rack_track_name_;
  RackMonitorPresentation rack_monitor_;
  std::optional<RackMonitorPresentation> pending_monitor_presentation_;
  float monitor_transition_ = 1;
  float monitor_split_offset_ = 0;
  float monitor_bottom_offset_ = 0;
  bool monitor_presentation_initialized_ = false;
  float rotary_origin_y_ = 0.0f;
  float rotary_origin_position_ = 0.0f;
  unsigned int rack_accent_ = 0;
  bool group_collapsed_ = false;
  bool all_sends_group_ = false;
  std::optional<Readout> rack_drag_;
  Kind kind_;
  int index_ = 0;
  std::string title_;
  std::string detail_;
  bool enabled_ = true;
  float primary_level_ = 1.0f;
  float monitor_level_ = 1.0f;
  float send_pan_ = 0.0f;
  bool send_muted_ = false;
  bool send_solo_ = false;
  mrninjam::core::LocalInputOverload overload_;
  float pan_ = 0.0f;
  bool muted_ = false;
  bool solo_ = false;
  bool audition_send_ = false;
  int output_pair_index_ = 0;
  int active_output_channel_count_ = 4;
  int channel_mode_ = 0;
  int bitrate_ = 128;
  std::vector<std::string> source_choices_;
  std::vector<LocalInputState::SourceChoice> source_menu_choices_;
  int source_channel_index_ = 0;
  RackVerticalScroll settings_scroll_{"channel-settings-scroll"};
  visage::Frame settings_tab_{"channel-settings-tab"};
  visage::Frame settings_board_{"channel-settings"};
  visage::TextEditor name_editor_{"channel-track-name"};
  visage::TextEditor primary_gain_editor_{"primary-gain-value"};
  visage::TextEditor monitor_gain_editor_{"monitor-gain-value"};
  visage::TextEditor primary_pan_editor_{"primary-pan-value"};
  visage::TextEditor monitor_pan_editor_{"monitor-pan-value"};
  int selected_source_index_ = 0;
  bool available_ = true;
  bool uses_live_meter_ = false;
  bool server_limited_ = false;
  int source_channel_count_ = 2;
  bool primary_drag_active_ = false;
  bool monitor_drag_active_ = false;
  bool pan_drag_active_ = false;
  bool send_pan_drag_active_ = false;
  bool closing_readout_ = false;
  bool settings_refresh_pending_ = false;
  InlineEditorCoordinator* inline_editor_coordinator_ = nullptr;
  PeakMeterBallistics meter_left_;
  PeakMeterBallistics meter_right_;
  PeakMeterBallistics monitor_meter_left_;
  PeakMeterBallistics monitor_meter_right_;
  float activity_phase_ = 0.0f;
};

class IntervalDisplay : public visage::Frame, public visage::EventTimer {
public:
  IntervalDisplay() : Frame("interval-display") { startTimer(33); }

  void setBeatGuide() { beat_guide_ = true; }

  void setState(const SessionUiState& state) {
    uses_live_backend_ = state.uses_live_backend;
    bpm_ = std::clamp(state.actual_bpm, 1.0, 400.0);
    bpi_ = std::clamp(state.actual_bpi, 1, 64);
    bpm_text_ = state.actual_bpm_text.empty() ? "--" : state.actual_bpm_text;
    if (state.interval_progress_valid)
      progress_ = std::clamp(static_cast<float>(state.interval_progress), 0.0f, 0.99999f);
    else if (state.uses_live_backend)
      progress_ = 0.0f;
    progress_valid_ = state.interval_progress_valid;
    redraw();
  }

  std::vector<std::string> validateTimingBehavior() const {
    std::vector<std::string> errors;
    if (advanceProgress(0.25f, 120.0, 8, 0.033f, false) != 0.25f)
      errors.emplace_back("disconnected live interval display did not remain stationary");
    const float expected = 0.25f + (120.0f / (60.0f * 8.0f)) * 0.033f;
    if (std::fabs(advanceProgress(0.25f, 120.0, 8, 0.033f, true) - expected) > 0.00001f)
      errors.emplace_back("active interval display did not advance at the BPM/BPI rate");
    return errors;
  }

  void draw(visage::Canvas& canvas) override {
    if (beat_guide_) {
      const float diameter = std::max(0.0f, std::min(width() - 28, height() - 49));
      const bool running = !uses_live_backend_ || progress_valid_;
      const int beat = std::min(bpi_, 1 + static_cast<int>(progress_ * static_cast<float>(bpi_)));
      const auto count = (running ? std::to_string(beat) : "–") + "/" + std::to_string(bpi_);
      canvas.setColor(kPanelRaised);
      canvas.roundedRectangle(0, 0, width(), height(), 8);
      DrawText(canvas, "BEAT", 10, kTextMuted, 10, 2, width() - 20, 18);
      if (diameter < 21) {
        DrawText(canvas, count, 11, kText, 60, 2, width() - 68, 18, visage::Font::kRight);
        return;
      }
      const float x = (width() - diameter) / 2;
      const float y = (height() - diameter - 20) / 2 + 5;
      const float thickness = std::clamp(diameter * 0.08f, 3.0f, 19.0f);
      canvas.setColor(kBorder);
      canvas.roundedRectangleBorder(x, y, diameter, diameter, diameter / 2, thickness);
      if (running) {
        const float span = 6.2831853f * static_cast<float>(beat) / static_cast<float>(bpi_);
        canvas.setColor(kCyan);
        canvas.arc(x, y, diameter, thickness, span / 2 - 1.5707963f, span / 2);
      }
      DrawText(canvas, count, std::clamp(diameter * 0.23f, 11.0f, 76.0f),
               kText, x, y, diameter, diameter, visage::Font::kCenter);
      DrawText(canvas, bpm_text_ + " BPM · " + std::to_string(bpi_) + " BPI",
               10, kTextMuted, 4, height() - 20, width() - 8, 18, visage::Font::kCenter);
      return;
    }
    if (kNativeRack) {
      constexpr float diameter = 42;
      constexpr float circle = 6.2831853f;
      const float y = (height() - diameter) * 0.5f;
      const bool running = !uses_live_backend_ || progress_valid_;
      const int beat = std::min(bpi_, 1 + static_cast<int>(progress_ * static_cast<float>(bpi_)));
      canvas.setColor(kBorder);
      canvas.roundedRectangleBorder(1, y, diameter, diameter, diameter / 2, 4);
      if (running) {
        const float sweep = circle * static_cast<float>(beat) / static_cast<float>(bpi_);
        canvas.setColor(kCyan);
        canvas.arc(1, y, diameter, 4, sweep * 0.5f - 1.5707963f, sweep * 0.5f);
      }
      DrawText(canvas, (running ? std::to_string(beat) : "–") + "/" + std::to_string(bpi_),
               13, kText, 1, y, diameter, diameter, visage::Font::kCenter);
      DrawText(canvas, "SESSION INTERVAL", 9, kTextMuted, 51, y + 2, width() - 51, 15);
      DrawText(canvas, bpm_text_ + " BPM · " + std::to_string(bpi_) + " BPI",
               13, kText, 51, y + 18, width() - 51, 22);
      return;
    }
    const float diameter = std::min(height() - 8.0f, 70.0f);
    const float x = 4.0f;
    const float y = (height() - diameter) * 0.5f;
    const bool dense = height() < 68.0f;
    const int beats = std::max(1, bpi_);
    constexpr float two_pi = 6.2831853f;
    const int current_beat = std::min(beats - 1, static_cast<int>(progress_ * beats));
    for (int beat = 0; beat < beats; ++beat) {
      if (beat == current_beat)
        continue;
      const float start = -1.5707963f + two_pi * static_cast<float>(beat) / beats;
      canvas.setColor(beat < current_beat ? kCyan : kBorder);
      canvas.arc(x, y, diameter, 5.0f, start + 0.04f,
                 two_pi / beats - 0.08f, true);
    }
    const float current_start =
        -1.5707963f + two_pi * static_cast<float>(current_beat) / beats;
    canvas.setColor(kAmber);
    canvas.arc(x, y, diameter, 5.0f, current_start + 0.025f,
               two_pi / beats - 0.05f, true);
    DrawText(canvas, std::to_string(current_beat + 1), dense ? 17.0f : 20.0f,
             kText, x, y + (dense ? 9.0f : 16.0f),
             diameter, 24.0f, visage::Font::kCenter);
    DrawText(canvas, "OF " + std::to_string(beats), 8.0f, kTextMuted,
             x, y + (dense ? 32.0f : 39.0f), diameter, 13.0f,
             visage::Font::kCenter);

    const float text_x = x + diameter + 12.0f;
    DrawText(canvas, "INTERVAL", dense ? 8.0f : 9.0f, kTextMuted,
             text_x, y + (dense ? 4.0f : 8.0f),
             width() - text_x, 14.0f);
    DrawText(canvas, bpm_text_ + " BPM", dense ? 13.0f : 15.0f, kText,
             text_x, y + (dense ? 19.0f : 24.0f),
             width() - text_x, 20.0f);
    DrawText(canvas, std::to_string(beats) + " BPI", dense ? 10.0f : 11.0f,
             kCyan, text_x, y + (dense ? 39.0f : 46.0f),
             width() - text_x, 16.0f);
  }

  void timerCallback() override {
    const float next = advanceProgress(progress_, bpm_, bpi_, 0.033f,
                                       !uses_live_backend_ || progress_valid_);
    if (next == progress_) return;
    progress_ = next;
    if (!kNativeRack || CanPaintMeter(*this)) redraw();
  }

  float progress() const { return progress_; }

private:
  static float advanceProgress(float progress, double bpm, int bpi,
                               float elapsed_seconds, bool advance) {
    if (!advance)
      return progress;
    const float intervals_per_second =
        static_cast<float>(bpm / (60.0 * static_cast<double>(std::max(1, bpi))));
    progress += intervals_per_second * elapsed_seconds;
    return progress - std::floor(progress);
  }

  bool beat_guide_ = false;
  float progress_ = 0.18f;
  double bpm_ = 120.0;
  int bpi_ = 8;
  std::string bpm_text_ = "120";
  bool uses_live_backend_ = false;
  bool progress_valid_ = false;
};

class TopBar : public visage::Frame, public ControlHelp {
public:
  TopBar() : Frame("top-bar") {
    addChild(interval_);
    interval_.setIgnoresMouseEvents(true, true);
  }

  std::function<void()> onSession;
  std::function<void()> onIo;
  std::function<void()> onRecord;
  std::function<void(bool)> onMetronomeEnabledChanged;

  std::function<void()> onFoldAll;
  std::function<void()> onVisibility;
  std::function<void()> onTutorial;
  std::function<void(int)> onZoom;
  std::function<void()> onCompact;

  void setZoomPercent(int value) {
    zoom_percent_ = value;
    redraw();
  }

  void setRackState(bool folded, bool compact, bool tutorial) {
    folded_ = folded;
    compact_ = compact;
    tutorial_open_ = tutorial;
    resized();
    redraw();
  }

  void setVisibilityMenuActive(bool active) {
    visibility_open_ = active;
    redraw();
  }

  visage::Point visibilityMenuAnchor() const {
    const auto b = rackButtons();
    return positionInWindow() + visage::Point(b.visibility + b.size, b.y + b.size - 4);
  }

  void setPanelState(bool session_open, bool recording_open) {
    session_open_ = session_open;
    recording_open_ = recording_open;
    redraw();
  }

  void setState(const SessionUiState& state) {
    state_ = state;
    interval_.setState(state);
    redraw();
  }

  std::vector<std::string> validateIntervalTiming() const {
    return interval_.validateTimingBehavior();
  }

  void resized() override {
    if (kNativeRack) {
      const auto buttons = rackButtons();
      const float available = buttons.io - buttons.connection.right() - 26.0f;
      interval_.setVisible(!compact_ && available >= 132.0f);
      interval_.setBounds(buttons.connection.right() + 15.0f, 0,
                          std::max(0.0f, std::min(170.0f, available)), height());
      return;
    }
    const float interval_width = std::min(235.0f, width() * 0.34f);
    const float button_width = std::clamp(width() * 0.18f, 94.0f, 150.0f);
    const float centered_interval_x =
        width() < 700.0f ? button_width + 12.0f
                         : (width() - interval_width) * 0.5f;
    const float interval_x = std::clamp(
        centered_interval_x, button_width + 12.0f,
        std::max(button_width + 12.0f,
                 metronomeButtonX() - interval_width - 4.0f));
    interval_.setBounds(interval_x, 0.0f, interval_width,
                        std::min(height(), 60.0f));
  }

  bool metronomeButtonVisible() const {
    if (kNativeRack) {
      const auto b = rackButtons();
      return b.io >= b.connection.right() && b.metronome >= b.io + b.io_width;
    }
    return metronomeButtonX() >= interval_.right() + 3.5f &&
           metronomeButtonX() > buttonWidth() + 8.0f;
  }

  void draw(visage::Canvas& canvas) override {
    if (kNativeRack) {
      drawRackBar(canvas);
      return;
    }
    const float button_width = buttonWidth();
    const float io_width = 76.0f;
    const float io_x = width() - button_width - io_width - 10.0f;
    DrawText(canvas, "MrNinjam  " + state_.version_text, 8.0f, kTextMuted,
             0.0f, 0.0f, button_width + 30.0f, 14.0f);
    const std::string connection_label = connectionButtonLabel();
    const bool connection_error =
        state_.connection_state_text == "InvalidAuth" ||
        state_.connection_state_text == "CantConnect" ||
        state_.connection_state_text == "Unavailable";
    DrawButton(canvas, connection_label, 0.0f, 15.0f, button_width, 36.0f,
               session_open_ || state_.connection_state_text == "Connected" ||
                   connection_error,
               connection_error ? kRed : kCyan, true, true);
    DrawButton(canvas, "I/O " + std::to_string(state_.active_daw_input_channel_count) +
                           "x" + std::to_string(state_.active_daw_output_channel_count),
               io_x, 15.0f, io_width, 36.0f);
    DrawButton(canvas, state_.recording_active ? "RECORDING" : "RECORD",
               width() - button_width, 15.0f, button_width, 36.0f,
               recording_open_ || state_.recording_active,
               state_.recording_active ? kRed : kAmber, true, true);
    const float metronome_x = metronomeButtonX();
    if (metronomeButtonVisible()) {
      DrawButton(canvas, state_.metronome_enabled ? "MET ON" : "MET OFF",
                 metronome_x, 20.0f, 54.0f, 26.0f,
                 state_.metronome_enabled, kCyan);
    }
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (kNativeRack) {
      rackMouseDown(event);
      return;
    }
    if (!event.isLeftButton() || event.position.y < 10.0f || event.position.y > 58.0f)
      return;
    const float button_width = buttonWidth();
    const float io_width = 76.0f;
    const float io_x = width() - button_width - io_width - 10.0f;
    const float metronome_x = metronomeButtonX();
    if (event.position.x <= button_width && onSession)
      onSession();
    else if (metronomeButtonVisible() &&
             event.position.x >= metronome_x &&
             event.position.x <= metronome_x + 54.0f) {
      state_.metronome_enabled = !state_.metronome_enabled;
      redraw();
      if (onMetronomeEnabledChanged)
        onMetronomeEnabledChanged(state_.metronome_enabled);
    }
    else if (event.position.x >= io_x && event.position.x <= io_x + io_width && onIo)
      onIo();
    else if (event.position.x >= width() - button_width && onRecord)
      onRecord();
  }

  visage::Bounds guideIoBounds() const {
    const auto b = rackButtons();
    return {b.io, b.y, b.io_width, b.size};
  }

  void showIoPopup(visage::PopupMenu menu) {
    if (kNativeRack) {
      menu.show(this, {rackButtons().io, height()});
      return;
    }
    const float button_width = std::clamp(width() * 0.18f, 94.0f, 150.0f);
    const float io_width = 76.0f;
    const float io_x = width() - button_width - io_width - 10.0f;
    menu.show(this, {io_x, 54.0f});
  }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Pointing);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

private:
  bool visibility_open_ = false;
  bool tutorial_open_ = false;
  int zoom_percent_ = 100;

  struct RackButtons {
    float y;
    float size;
    float io;
    float io_width;
    float zoom;
    float zoom_width;
    float metronome;
    float metronome_width;
    float record;
    float record_width;
    float fold;
    float visibility;
    float tutorial;
    float compact;
    visage::Bounds connection;
  };

  static constexpr float kWideToolbarWidth = 970;
  static constexpr float kBrandMinWidth = 655;

  RackButtons rackButtons() const {
    const bool narrow = width() < kWideToolbarWidth;
    const float size = compact_ || narrow ? 30.0f : 42.0f;
    const float y = (height() - size) * 0.5f;
    const float compact = width() - size - (compact_ ? 10.0f : 0.0f);
    const bool tight = width() < kBrandMinWidth;
    const float gap = narrow ? 7.0f : 8.0f;
    const float tutorial = compact - size - gap;
    const float visibility = tutorial - size - gap;
    const float fold = visibility - size - gap;
    const float record_width = tight ? 67.0f : narrow ? 78.0f : 106.0f;
    const float metronome_width = narrow ? 63.0f : 75.0f;
    const float record = fold - record_width - gap;
    const float metronome = record - metronome_width - gap;
    const float io_width = tight ? 60.0f : narrow ? 71.0f : 138.0f;
    const float zoom_width = tight ? 62.0f : narrow ? 66.0f : 88.0f;
    const float zoom = metronome - zoom_width - gap;
    const float io = std::min(narrow ? 403.0f : 498.0f, zoom - io_width - gap);
    const float connection_x = tight ? 5.0f : narrow ? 85.0f : 169.0f;
    return {y, size, io, io_width, zoom, zoom_width, metronome, metronome_width, record,
            record_width, fold, visibility, tutorial, compact,
            {connection_x, y, tight ? 86.0f : narrow ? 101.0f : 136.0f, size}};
  }

  static constexpr float kZoomButtonSize = 22;

  visage::Bounds zoomButton(const RackButtons& b, bool increase) const {
    return {increase ? b.zoom + b.zoom_width - kZoomButtonSize : b.zoom,
            b.y + (b.size - kZoomButtonSize) / 2, kZoomButtonSize, kZoomButtonSize};
  }

  void drawRackBar(visage::Canvas& canvas) {
    const auto b = rackButtons();
    canvas.setColor(kTrack);
    canvas.fill(0, 0, width(), height());
    canvas.setColor(kBorder);
    canvas.fill(0, height() - 1, width(), 1);
    const bool narrow = width() < kWideToolbarWidth;
    if (width() >= kBrandMinWidth) {
      if (!narrow) {
        canvas.setColor(kCyan);
        const float middle = b.y + b.size / 2;
        for (float offset : {-3.5f, 0.0f, 3.5f}) {
          const float y = middle + offset;
          canvas.quadratic(4, y, 7, y - 2.4f, 10, y, 1.6f);
          canvas.quadratic(10, y, 13, y + 2.4f, 16, y, 1.6f);
        }
      }
      DrawHeading(canvas, "MrNinjam", narrow ? 15 : 23, kText, narrow ? 0 : 25,
               b.y, narrow ? 84 : 106, b.size);
    }
    if (!narrow) {
      const auto version = visage::String(state_.version_text).toUtf32();
      const float version_width = Font(10).withDpiScale(dpiScale()).stringWidth(version);
      if (version_width <= b.connection.x() - 136)
        DrawText(canvas, state_.version_text, 10, kTextMuted, 133, b.y, version_width + 2, b.size);
    }
    if (!compact_ && interval_.isVisible()) {
      canvas.setColor(kBorder);
      canvas.fill(b.connection.right() + 7, b.y + 2, 1, b.size - 4);
      canvas.fill(b.io - 9, b.y + 2, 1, b.size - 4);
    }
    const bool connected = state_.connection_state_text == "Connected";
    auto label = connectionButtonLabel();
    if (label == "CONNECT") label = "DISCONNECTED";
    const bool connection_error = label.find("ERROR") != std::string::npos;
    const auto status_color = connected ? 0xff8cebcc : connection_error ? kRed : 0xffb3c5cc;
    const auto pill = b.connection;
    const bool hovered = canvas.pointerHoveredIn(pill);
    const bool pressed = canvas.pointerPressedIn(pill);
    const auto base = connected ? 0xff173930 : 0xff202e36;
    canvas.setColor(BlendColor(base, status_color, pressed ? 0.24f : hovered ? 0.12f : 0.0f));
    canvas.roundedRectangle(pill.x(), pill.y(), pill.width(), pill.height(), pill.height() / 2);
    canvas.setColor(hovered || pressed || connection_error ? status_color
                                                        : connected ? 0xff356953 : 0xff405761);
    canvas.roundedRectangleBorder(pill.x(), pill.y(), pill.width(), pill.height(), pill.height() / 2, 1);
    const auto label_text = visage::String(label).toUtf32();
    const float nominal_size = narrow ? 10.0f : 12.0f;
    const float label_width = Font(nominal_size, TextWeight::Bold).withDpiScale(dpiScale())
                                  .stringWidth(label_text);
    const float icon_space = narrow ? 13.0f : 19.0f;
    const float text_width = std::min(label_width + 2, pill.width() - icon_space - 12);
    const float left = pill.xCenter() - (text_width + icon_space) * 0.5f;
    canvas.setColor(status_color);
    DrawConnectionIcon(canvas, left + icon_space * 0.35f, pill.yCenter(), narrow ? 0.65f : 0.85f);
    DrawFittedHeading(canvas, label, nominal_size, 7, dpiScale(), status_color,
                      {left + icon_space, pill.y(), text_width, pill.height()});
    const auto io = std::to_string(state_.active_daw_input_channel_count) + " in / " +
                    std::to_string(state_.active_daw_output_channel_count) + " out";
    DrawButton(canvas, narrow ? io : "DAW I/O · " + io, b.io, b.y, b.io_width, b.size);
    DrawZoomButton(canvas, zoomButton(b, false), false, zoom_percent_ > 50);
    DrawText(canvas, std::to_string(zoom_percent_) + "%", narrow ? 9 : 11, kText,
             b.zoom + kZoomButtonSize, b.y, b.zoom_width - 2 * kZoomButtonSize,
             b.size, visage::Font::kCenter);
    DrawZoomButton(canvas, zoomButton(b, true), true, zoom_percent_ < 150);
    DrawButton(canvas, state_.metronome_enabled ? "MET ON" : "MET OFF", b.metronome, b.y,
               b.metronome_width, b.size, state_.metronome_enabled, 0xff68d6aa);
    const auto red = 0xfff66e79;
    const visage::Bounds record_bounds(b.record, b.y, b.record_width, b.size);
    const bool record_hover = canvas.pointerHoveredIn(record_bounds);
    const bool record_press = canvas.pointerPressedIn(record_bounds);
    canvas.setColor(BlendColor(kPage, red, record_press ? 0.36f : state_.recording_active ? 0.30f
                                                                       : record_hover ? 0.19f : 0.08f));
    canvas.roundedRectangle(b.record, b.y, b.record_width, b.size, 7);
    canvas.setColor(BlendColor(kBorder, red, 0.65f));
    canvas.roundedRectangleBorder(b.record, b.y, b.record_width, b.size, 7, 1);
    canvas.setColor(red);
    canvas.circle(b.record + 12, b.y + b.size * 0.5f - 5, 10);
    DrawText(canvas, state_.recording_active ? "RECORDING" : "RECORD",
             narrow ? 10 : 11, 0xfffbb8bc, b.record + 26, b.y, b.record_width - 30, b.size);
    DrawButton(canvas, "", b.fold, b.y, b.size, b.size);
    DrawButton(canvas, "", b.visibility, b.y, b.size, b.size, visibility_open_);
    DrawButton(canvas, "?", b.tutorial, b.y, b.size, b.size, tutorial_open_, kCyan);
    DrawButton(canvas, "", b.compact, b.y, b.size, b.size, compact_, kCyan);
    const float mid = b.y + b.size * 0.5f;
    const float fx = b.fold + b.size * 0.5f;
    canvas.setColor(kText);
    for (float side : {-1.0f, 1.0f}) {
      const float tip = fx + side * (folded_ ? 7.5f : 4.0f);
      const float base = fx + side * (folded_ ? 3.5f : 8.0f);
      canvas.segment(base, mid - 5, tip, mid, 1.7f, true);
      canvas.segment(tip, mid, base, mid + 5, 1.7f, true);
    }
    canvas.fill(fx - 0.8f, mid - 5, 1.6f, 10);
    const float vx = b.visibility + b.size * 0.5f;
    canvas.setColor(visibility_open_ ? ActiveButtonBorder(kCyan) : kText);
    for (float dx : {-5.0f, 0.0f, 5.0f})
      canvas.fill(vx + dx - 1.4f, mid - 6, 2.8f, 12);
    const float cx = b.compact + b.size * 0.5f;
    canvas.setColor(compact_ ? ActiveButtonBorder(kCyan) : kText);
    canvas.segment(cx - 6, mid + 2, cx + 4, mid + 2, 1.6f, true);
    canvas.segment(cx + 4, mid + 2, cx + 6, mid - 2, 1.6f, true);
    canvas.segment(cx + 6, mid - 2, cx - 4, mid - 2, 1.6f, true);
    canvas.segment(cx - 4, mid - 2, cx - 6, mid + 2, 1.6f, true);
  }

  std::string_view helpAt(visage::Point point) const override {
    const auto b = rackButtons();
    const auto area = [&](float x, float width) { return visage::Bounds(x, b.y, width, b.size); };
    return HelpAt(point, {
        {b.connection, "Connect to the configured server or disconnect from the current session."},
        {area(b.io, b.io_width), "Choose the number of inputs and outputs MrNinjam exposes to the DAW."},
        {area(b.zoom, b.zoom_width), "Change the workspace zoom."},
        {area(b.metronome, b.metronome_width), "Turn the metronome on or off."},
        {area(b.record, b.record_width), "Start or stop recording with the selected capture options."},
        {area(b.fold, b.size), "Collapse or expand all visible panels."},
        {area(b.visibility, b.size), "Choose which panels appear in the rack."},
        {area(b.tutorial, b.size), "Open or close Tutorials."},
        {area(b.compact, b.size), "Toggle compact mode. Move to the top edge to reveal the header."},
    });
  }

  void rackMouseDown(const visage::MouseEvent& event) {
    if (!event.isLeftButton())
      return;
    const auto b = rackButtons();
    const auto hit = [&](float x, float w) {
      return visage::Bounds(x, b.y, w, b.size).contains(event.position);
    };
    if (b.connection.contains(event.position) && onSession) onSession();
    else if (hit(b.io, b.io_width) && onIo) onIo();
    else if (zoomButton(b, false).contains(event.position) && onZoom && zoom_percent_ > 50) onZoom(-5);
    else if (zoomButton(b, true).contains(event.position) && onZoom && zoom_percent_ < 150) onZoom(5);
    else if (hit(b.metronome, b.metronome_width)) {
      state_.metronome_enabled = !state_.metronome_enabled;
      if (onMetronomeEnabledChanged) onMetronomeEnabledChanged(state_.metronome_enabled);
      redraw();
    } else if (hit(b.record, b.record_width) && onRecord) onRecord();
    else if (hit(b.fold, b.size) && onFoldAll) onFoldAll();
    else if (hit(b.visibility, b.size) && onVisibility) onVisibility();
    else if (hit(b.tutorial, b.size) && onTutorial) onTutorial();
    else if (hit(b.compact, b.size) && onCompact) onCompact();
  }

  float buttonWidth() const {
    return std::clamp(width() * 0.18f, 94.0f, 150.0f);
  }

  float metronomeButtonX() const {
    constexpr float io_width = 76.0f;
    const float io_x = width() - buttonWidth() - io_width - 10.0f;
    return io_x - 58.0f;
  }

  std::string connectionButtonLabel() const {
    if (state_.connection_state_text == "Connected") return "CONNECTED";
    if (state_.connection_state_text == "Connecting") return "CONNECTING";
    if (state_.connection_state_text == "InvalidAuth") return "AUTH ERROR";
    if (state_.connection_state_text == "CantConnect") return "CONNECT ERROR";
    if (state_.connection_state_text == "Unavailable") return "UNAVAILABLE";
    return "CONNECT";
  }

  IntervalDisplay interval_;
  bool compact_ = false;
  bool folded_ = false;
  SessionUiState state_;
  bool session_open_ = false;
  bool recording_open_ = false;
};

class AudioProcessingWarning : public visage::Frame {
public:
  AudioProcessingWarning() : Frame("audio-processing-warning") {
    setIgnoresMouseEvents(true, true);
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(kPanelRaised);
    canvas.roundedRectangle(0.0f, 0.0f, width(), height(), 8.0f);
    canvas.setColor(kAmber);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1.0f,
                                  height() - 1.0f, 8.0f, 1.0f);
    DrawText(canvas, "Audio processing paused", 11.0f, kAmber,
             12.0f, 5.0f, width() - 24.0f, 16.0f);
    DrawText(canvas,
             "The DAW audio engine may be stopped. Audio and metronome are inactive.",
             9.0f, kTextMuted, 12.0f, 22.0f, width() - 24.0f, 16.0f);
  }
};

class SidePanelColumn : public visage::Frame {
public:
  SidePanelColumn(std::string name, unsigned int accent)
      : Frame(std::move(name)), accent_(accent) {
    setFlexLayout(true);
    layout().setPadding(2_px);
  }

  void draw(visage::Canvas& canvas) override {
    if (kNativeRack) return;
    canvas.setColor(kPanel);
    canvas.roundedRectangle(0.0f, 0.0f, width(), height(), 16.0f);
    canvas.setColor(accent_);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1.0f, height() - 1.0f,
                                  16.0f, 1.5f);
  }

private:
  unsigned int accent_;
};

class PanelTab : public visage::Frame {
public:
  enum class Side { Left, Right };

  PanelTab(std::string name, Side side, unsigned int accent)
      : Frame(std::move(name)), side_(side), accent_(accent) {
    setOnTop(true);
  }

  std::function<void()> onPressed;

  void setActive(bool active) {
    active_ = active;
    redraw();
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(active_ ? accent_ : BlendColor(accent_, kPanel, 0.12f));
    const float rail_x = side_ == Side::Left ? 0.0f : width() - 7.0f;
    canvas.rectangle(rail_x, 0.0f, 7.0f, height());
    const float tab_y = height() * 0.5f - 24.0f;
    canvas.roundedRectangle(0.0f, tab_y, width(), 48.0f, 6.0f);
    canvas.setColor(kPage);
    const bool points_outward =
        (side_ == Side::Left && active_) || (side_ == Side::Right && active_);
    const float arrow_x = side_ == Side::Left ? width() - 8.0f : 8.0f;
    const bool points_left =
        (side_ == Side::Left && points_outward) ||
        (side_ == Side::Right && !points_outward);
    DrawDisclosureArrow(canvas, arrow_x, height() * 0.5f,
                        points_left ? DisclosureDirection::Left
                                    : DisclosureDirection::Right,
                        4.5f);
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (event.isLeftButton() && onPressed)
      onPressed();
  }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Pointing);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

private:
  Side side_;
  unsigned int accent_;
  bool active_ = true;
};

class RowDivider : public visage::Frame {
public:
  explicit RowDivider(std::string name) : Frame(std::move(name)) { setOnTop(true); }

  std::function<void(float)> onDragged;

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(kBorder);
    canvas.roundedRectangle(width() * 0.5f - 24.0f, height() * 0.5f - 1.5f,
                            48.0f, 3.0f, 1.5f);
  }

  void mouseDrag(const visage::MouseEvent& event) override {
    if (onDragged)
      onDragged(event.relativePosition().y);
  }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::VerticalResize);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }
};

class PanelWidthGrip : public visage::Frame, public ControlHelp {
public:
  explicit PanelWidthGrip(const char* name) : Frame(name) {
    setOnTop(true);
    setCursorStyle(visage::MouseCursor::HorizontalResize);
  }

  float direction = 1;
  void setShadowSide(int side) {
    if (shadow_side_ == side) return;
    shadow_side_ = side;
    redraw();
  }
  std::function<float()> currentWidth;
  std::function<void(float)> onWidth;
  std::function<void()> onWidthCommitted;

  void draw(visage::Canvas& canvas) override {
    if (shadow_side_) {
      const visage::Color dark(0x59000a10);
      const visage::Color clear(0x00000a10);
      canvas.setColor(visage::Brush::horizontal(shadow_side_ < 0 ? dark : clear,
                                                shadow_side_ < 0 ? clear : dark));
      canvas.roundedRectangle(0, 11, width(), std::max(0.0f, height() - 22), width() / 2);
    }
    canvas.setColor(hovered_ || dragging_ ? kCyan : kTextMuted);
    canvas.roundedRectangle((width() - 2) / 2, (height() - 32) / 2, 2, 32, 1);
  }

  std::string_view helpAt(visage::Point) const override {
    return "Drag to resize the panel. Double-click to reset its width.";
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton())
      return;
    if (event.repeatClickCount() > 1) {
      onWidth(0);
      if (onWidthCommitted) onWidthCommitted();
      return;
    }
    dragging_ = true;
    start_width_ = currentWidth();
    start_x_ = event.window_position.x;
    redraw();
  }

  void mouseDrag(const visage::MouseEvent& event) override {
    const float delta = (event.window_position.x - start_x_) / windowScale();
    if (dragging_ && std::abs(delta) >= 2)
      onWidth(std::clamp(start_width_ + direction * delta, 170.0f, 2250.0f));
  }

  void mouseUp(const visage::MouseEvent&) override {
    if (dragging_ && onWidthCommitted) onWidthCommitted();
    dragging_ = false;
    redraw();
  }

  void mouseEnter(const visage::MouseEvent&) override {
    hovered_ = true;
    redraw();
  }

  void mouseExit(const visage::MouseEvent&) override {
    hovered_ = false;
    redraw();
  }

private:
  int shadow_side_ = 0;
  bool hovered_ = false;
  bool dragging_ = false;
  float start_width_ = 0;
  float start_x_ = 0;
};

class GroupControlStrip {
public:
  using Settings = mrninjam::core::MixerGroupSettings;
  Settings settings;
  std::function<void(const Settings&)> changed;
  void pushPeaks(float left, float right) {
    peak_left_.Push(left);
    peak_right_.Push(right);
  }

  void advanceMeters(float seconds) {
    peak_left_.Advance(seconds);
    peak_right_.Advance(seconds);
  }

  void draw(visage::Canvas& canvas, float width, float top, bool remote) const {
    const float cell = (width - 20.0f) / 5.0f;
    DrawText(canvas, remote ? "RECORD" : "SEND", 10.0f, kAmber,
             10, top, cell, 15);
    DrawText(canvas, FormatLevelCompact(static_cast<float>(settings.gain)),
             10.0f, kText, 10, top, cell, 15, visage::Font::kRight);
    DrawSlider(canvas, 10, top + 23, cell,
               SliderPositionForGain(static_cast<float>(settings.gain), kMaximumFaderDb),
               kAmber, SliderPositionForGain(1.0f, kMaximumFaderDb));
    DrawStereoMeter(canvas, 18 + cell, top + 11, std::max(1.0f, cell - 16),
                    16, peak_left_.level(), peak_right_.level(),
                    std::max(peak_left_.level(), peak_right_.level()) >= 1.0f);
    drawPan(canvas, 10 + 2 * cell, cell - 8, top, "PAN", settings.pan, kAmber);
    drawPan(canvas, 10 + 3 * cell, cell - 8, top, "MON PAN", settings.monitor_pan, kCyan);
    if (remote) {
      DrawButton(canvas, "M", 10 + 4 * cell, top + 4, cell * 0.46f, 25,
                 settings.muted, kRed);
      DrawButton(canvas, "S", 10 + 4.5f * cell, top + 4, cell * 0.46f, 25,
                 settings.solo, kAmber);
      DrawButton(canvas, settings.receive ? "Receive ON" : "Receive OFF",
                 10, top + 37, 2 * cell - 6, 24, settings.receive, kCyan);
      DrawButton(canvas, "Audition Record", 10 + 2 * cell, top + 37,
                 3 * cell - 6, 24, settings.receive && settings.audition, kAmber);
    }
  }

  bool mouseDown(const visage::MouseEvent& event, float width, float top, bool remote) {
    drag_cell_ = -1;
    if (event.position.y < top || !event.isLeftButton()) return false;
    const float cell = (width - 20.0f) / 5.0f;
    if (cell <= 0.0f) return true;
    const float column = (event.position.x - 10) / cell;
    if (column < 0 || column >= 5) return true;
    if (remote && event.position.y >= top + 37) {
      if (column < 2) settings.receive = !settings.receive;
      else if (settings.receive) settings.audition = !settings.audition;
      else return true;
    } else if (remote && column >= 4) {
      if (column < 4.5f) settings.muted = !settings.muted;
      else settings.solo = !settings.solo;
    } else {
      drag_cell_ = static_cast<int>(column);
      if (drag_cell_ == 1 || drag_cell_ == 4) {
        drag_cell_ = -1;
        return true;
      }
      update(event.position.x, width, event.repeatClickCount() == 2);
      return true;
    }
    if (changed) changed(settings);
    return true;
  }

  bool mouseDrag(float x, float width) {
    if (drag_cell_ < 0) return false;
    update(x, width, false);
    return true;
  }

  void mouseUp() { drag_cell_ = -1; }

private:
  static void drawPan(visage::Canvas& canvas, float x, float width, float top,
                      const char* label, double pan, unsigned int accent) {
    DrawText(canvas, label, 9, kTextMuted, x, top, width, 15);
    DrawPanSlider(canvas, x, top + 23, width, static_cast<float>(pan), accent);
  }

  void update(float x, float width, bool reset) {
    const float cell = (width - 20.0f) / 5.0f;
    const float position = std::clamp((x - 10) / cell - drag_cell_, 0.0f, 1.0f);
    if (drag_cell_ == 0)
      settings.gain = reset ? 1.0 : GainForSliderPosition(position, kMaximumFaderDb);
    else if (drag_cell_ == 2)
      settings.pan = reset ? 0.0 : 2.0 * position - 1.0;
    else
      settings.monitor_pan = reset ? 0.0 : 2.0 * position - 1.0;
    if (changed) changed(settings);
  }

  PeakMeterBallistics peak_left_;
  PeakMeterBallistics peak_right_;
  int drag_cell_ = -1;
};

class ParticipantHeader : public visage::Frame {
public:
  struct MonitorControlLayout {
    float slider_x = 0.0f;
    float slider_width = 0.0f;
    float meter_x = 0.0f;
    float meter_width = 0.0f;
    float mute_x = 0.0f;
    float mute_width = 0.0f;
    bool visible = false;
  };

  explicit ParticipantHeader(std::string participant)
      : Frame("participant-" + participant), participant_(std::move(participant)) {
    if (!kNativeRack) {
      layout().setHeight(116_px);
      layout().setFlexShrink(0.0f);
      layout().setMarginBottom(6_px);
    }
    level_editor_.setFont(Font(9.0f));
    level_editor_.setJustification(kNativeRack ? visage::Font::kLeft : visage::Font::kRight);
    level_editor_.setMargin(2.0f, 1.0f);
    level_editor_.setMultiLine(false);
    level_editor_.setSelectOnFocus(true);
    level_editor_.setVisible(false);
    level_editor_.setActive(false);
    level_editor_.onEnterKey() += [this] { commitLevelEditor(); };
    level_editor_.onEscapeKey() += [this] { closeLevelEditor(); };
    level_editor_.onFocusChange() += [this](bool focused, bool) {
      if (!focused && level_editor_.isVisible() && !closing_level_editor_)
        commitLevelEditor();
    };
    addChild(level_editor_);
  }

  std::function<void(bool)> onCollapsedChanged;
  std::function<void(int, bool)> onMutedChanged;
  std::function<void(int, double)> onLevelChanged;

  void setInlineEditorCoordinator(InlineEditorCoordinator* coordinator) {
    inline_editor_coordinator_ = coordinator;
  }

  GroupControlStrip group_controls;
  std::function<void(int, bool)> onSoloChanged;

  void setUserState(int user_index, bool muted, bool solo, double level) {
    participant_solo_ = solo;
    user_index_ = user_index;
    muted_ = muted;
    if (!level_editor_.isVisible())
      level_ = static_cast<float>(level);
    redraw();
  }

  void setChannelCount(int count) {
    channel_count_ = count;
    redraw();
  }
  void setMonitorControlLayout(MonitorControlLayout layout) {
    monitor_controls_ = layout;
    positionLevelEditor();
  }
  void setActivity(float value) {
    activity_.Push(value);
    uses_live_meter_ = true;
    redraw();
  }

  bool collapsed() const { return collapsed_; }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(BlendColor(kPageGlow, kCyan, collapsed_ ? 0.08f : 0.13f));
    canvas.roundedRectangle(0.0f, 0.0f, width(), height(), 9.0f);
    canvas.setColor(kCyan);
    DrawDisclosureTriangle(canvas, 22.0f, 23.0f, !collapsed_, 5.0f);
    const float participant_width =
        monitor_controls_.visible
            ? std::max(80.0f, monitor_controls_.slider_x - 48.0f)
            : width() - 180.0f;
    DrawText(canvas, participant_, 14.0f, kText, 38.0f, 6.0f,
             participant_width, 21.0f);
    DrawText(canvas, std::to_string(channel_count_) +
                         (channel_count_ == 1 ? " channel" : " channels"),
             10.0f, kTextMuted, 38.0f, 26.0f, participant_width, 16.0f);
    if (monitor_controls_.visible) {
      DrawText(canvas, "MONITOR", 9.0f, kTextMuted, monitor_controls_.slider_x,
               5.0f, monitor_controls_.slider_width, 14.0f);
      if (!level_editor_.isVisible())
        DrawText(canvas, FormatLevelCompact(level_), 9.0f, kText,
                 monitor_controls_.slider_x + monitor_controls_.slider_width * 0.56f,
                 5.0f, monitor_controls_.slider_width * 0.44f, 14.0f,
                 visage::Font::kRight);
      DrawSlider(canvas, monitor_controls_.slider_x, 27.0f,
                 monitor_controls_.slider_width,
                 SliderPositionForGain(level_, kMaximumFaderDb), kCyan,
                 SliderPositionForGain(1.0f, kMaximumFaderDb));
      const float pulse =
          uses_live_meter_ ? activity_.level()
                           : 0.44f + 0.30f * std::sin(phase_);
      DrawStereoMeter(canvas, monitor_controls_.meter_x, 13.0f,
                      monitor_controls_.meter_width, 20.0f,
                      pulse, pulse * 0.82f, false);
    }
    DrawButton(canvas, "M", monitor_controls_.mute_x, 10.0f,
               monitor_controls_.mute_width, 28.0f, muted_, kRed);
    DrawButton(canvas, "S", soloX(), 10.0f,
               monitor_controls_.mute_width, 28.0f, participant_solo_, kAmber);
    group_controls.draw(canvas, width(), 48.0f, true);
  }

  float soloX() const {
    return monitor_controls_.mute_x + monitor_controls_.mute_width + 6.0f;
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton())
      return;
    if (group_controls.mouseDown(event, width(), 48.0f, true)) { redraw(); return; }
    if (event.repeatClickCount() == 2 && isLevelValuePosition(event.position)) {
      openLevelEditor();
      return;
    }
    if (inline_editor_coordinator_)
      inline_editor_coordinator_->commitActive();
    if (event.position.x >= soloX() &&
        event.position.x <= soloX() + monitor_controls_.mute_width &&
        event.position.y >= 10.0f && event.position.y <= 38.0f) {
      participant_solo_ = !participant_solo_;
      if (onSoloChanged && user_index_ >= 0) onSoloChanged(user_index_, participant_solo_);
      redraw();
      return;
    }
    if (event.position.x >= monitor_controls_.mute_x - 5.0f &&
        event.position.x <= monitor_controls_.mute_x +
                                monitor_controls_.mute_width + 5.0f) {
      muted_ = !muted_;
      if (onMutedChanged && user_index_ >= 0) onMutedChanged(user_index_, muted_);
      redraw();
      return;
    }
    if (monitor_controls_.visible &&
        event.position.y >= 21.0f && event.position.y <= 43.0f &&
        event.position.x >= monitor_controls_.slider_x - 8.0f &&
        event.position.x <= monitor_controls_.slider_x +
                                monitor_controls_.slider_width + 8.0f) {
      if (event.repeatClickCount() == 2) {
        level_ = 1.0f;
        if (onLevelChanged && user_index_ >= 0)
          onLevelChanged(user_index_, static_cast<double>(level_));
        redraw();
        return;
      }
      level_drag_active_ = true;
      updateLevel(event.position.x);
      return;
    }
    toggleCollapsed();
  }

  void toggleCollapsed() {
    collapsed_ = !collapsed_;
    phase_ += 0.8f;
    redraw();
    if (onCollapsedChanged)
      onCollapsedChanged(collapsed_);
  }

  void mouseDrag(const visage::MouseEvent& event) override {
    if (group_controls.mouseDrag(event.position.x, width())) { redraw(); return; }
    if (level_drag_active_)
      updateLevel(event.position.x);
  }

  void mouseUp(const visage::MouseEvent&) override {
    group_controls.mouseUp();
    level_drag_active_ = false;
  }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Pointing);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

  void advanceMeterAnimation(float seconds) {
    phase_ += 0.24f * (seconds / 0.016f);
    if (phase_ > 6.2831853f)
      phase_ -= 6.2831853f;
    if (uses_live_meter_)
      activity_.Advance(seconds);
    redraw();
  }

private:
  bool isLevelValuePosition(visage::Point position) const {
    return monitor_controls_.visible &&
           position.y >= 2.0f && position.y <= 20.0f &&
           position.x >= monitor_controls_.slider_x +
                             monitor_controls_.slider_width * 0.5f &&
           position.x <= monitor_controls_.slider_x +
                             monitor_controls_.slider_width + 5.0f;
  }

  void positionLevelEditor() {
    level_editor_.setBounds(
        monitor_controls_.slider_x + monitor_controls_.slider_width * 0.5f,
        3.0f, monitor_controls_.slider_width * 0.5f, 16.0f);
  }

  void openLevelEditor() {
    positionLevelEditor();
    if (inline_editor_coordinator_) {
      inline_editor_coordinator_->begin(
          &level_editor_, [this] { commitLevelEditor(); });
    }
    level_editor_.setText(FormatLevelCompact(level_));
    level_editor_.setActive(true);
    level_editor_.setVisible(true);
    level_editor_.requestKeyboardFocus();
    level_editor_.selectAll();
    redraw();
  }

  void commitLevelEditor() {
    if (!level_editor_.isVisible())
      return;
    if (const auto gain = ParseGain(level_editor_.text().toUtf8())) {
      const bool changed = std::abs(level_ - *gain) > 0.000001f;
      level_ = *gain;
      if (changed && onLevelChanged && user_index_ >= 0)
        onLevelChanged(user_index_, static_cast<double>(level_));
    }
    closeLevelEditor();
  }

  void closeLevelEditor() {
    if (!level_editor_.isVisible())
      return;
    if (inline_editor_coordinator_)
      inline_editor_coordinator_->end(&level_editor_);
    closing_level_editor_ = true;
    level_editor_.setActive(false);
    level_editor_.setVisible(false);
    closing_level_editor_ = false;
    requestKeyboardFocus();
    redraw();
  }

  void updateLevel(float mouse_x) {
    if (!monitor_controls_.visible || monitor_controls_.slider_width <= 0.0f)
      return;
    level_ = GainForSliderPosition(
        (mouse_x - monitor_controls_.slider_x) /
            monitor_controls_.slider_width,
        6.0f);
    if (onLevelChanged && user_index_ >= 0)
      onLevelChanged(user_index_, static_cast<double>(level_));
    redraw();
  }

  std::string participant_;
  int channel_count_ = 0;
  bool collapsed_ = false;
  float phase_ = 0.4f;
  PeakMeterBallistics activity_;
  bool uses_live_meter_ = false;
  int user_index_ = -1;
  bool muted_ = false;
  float level_ = 1.0f;
  bool level_drag_active_ = false;
  bool closing_level_editor_ = false;
  InlineEditorCoordinator* inline_editor_coordinator_ = nullptr;
  visage::TextEditor level_editor_{"participant-monitor-level-value"};
  MonitorControlLayout monitor_controls_;
  bool participant_solo_ = false;
};

// ScrollableFrame supplies vertical clipping and scrolling. This frame adds
// the independent horizontal position without changing the channel widgets.
class RackViewport : public visage::Frame {
public:
  RackViewport() : Frame("rack-viewport") {
    addChild(content_);
    addChild(drop_placeholder_, false);
    addChild(drag_label_, false);
    for (auto* frame : {&drop_placeholder_, &drag_label_}) {
      frame->setOnTop(true);
      frame->setIgnoresMouseEvents(true, false);
    }
    drop_placeholder_.onDraw() += [this](visage::Canvas& canvas) {
      const float width = drop_placeholder_.width();
      const float height = drop_placeholder_.height();
      canvas.setColor(BlendColor(kPanel, drag_accent_, 0.10f));
      canvas.roundedRectangle(0, 0, width, height, 8);
      canvas.setColor(drag_accent_);
      for (float x = 6; x < width - 6; x += 10)
        for (float y : {1.0f, height - 1})
          canvas.segment(x, y, std::min(x + 5, width - 6), y, 1.6f, true);
      for (float y = 6; y < height - 6; y += 10)
        for (float x : {1.0f, width - 1})
          canvas.segment(x, y, x, std::min(y + 5, height - 6), 1.6f, true);
    };
    drag_label_.onDraw() += [this](visage::Canvas& canvas) {
      const float width = drag_label_.width();
      const float height = drag_label_.height();
      canvas.setColor(0xaa08141b);
      canvas.roundedRectangle(3, 3, width - 3, height - 3, 7);
      canvas.setColor(0xff1c3842);
      canvas.roundedRectangle(0, 0, width - 3, height - 3, 7);
      canvas.setColor(drag_accent_);
      canvas.roundedRectangleBorder(0.5f, 0.5f, width - 4, height - 4, 7, 1);
      DrawText(canvas, drag_caption_, 12, kText, 10, 0, width - 23, height - 3);
    };
    content_.setIgnoresMouseEvents(true, true);
    layout().setFlexShrink(0.0f);
  }

  void enableInnerScrollBar() {
    addChild(inner_track_);
    inner_track_.setOnTop(true);
    inner_track_.onDraw() += [this](visage::Canvas& canvas) {
      const float thumb = innerThumbWidth();
      const float x = (width() - thumb) * offset_ / std::max(1.0f, maximumOffset());
      canvas.setColor(kTrack);
      canvas.roundedRectangle(0, 1, width(), 3, 1.5f);
      canvas.setColor(kTextMuted);
      canvas.roundedRectangle(x, 1, thumb, 3, 1.5f);
    };
    inner_track_.onMouseDown() += [this](const auto& event) {
      if (event.isLeftButton()) moveInnerThumb(event.position.x);
    };
    inner_track_.onMouseDrag() += [this](const auto& event) {
      if (event.isLeftButtonCurrentlyDown()) moveInnerThumb(event.position.x);
    };
    updateInnerScrollBar();
  }

  void showDragPreview(visage::Bounds slot, visage::Point pointer,
                       std::string caption, unsigned int accent) {
    const auto local_pointer = fromWindow(pointer);
    const bool slot_visible = slot.width() > 0 && slot.height() > 0;
    if (slot_visible) {
      const auto local_slot = fromWindow(slot.topLeft());
      drop_placeholder_.setBounds(local_slot.x, local_slot.y,
                                  slot.width() / windowScale(), slot.height() / windowScale());
    }
    if (drop_placeholder_.isVisible() != slot_visible)
      drop_placeholder_.setVisible(slot_visible);
    const auto font = Font(12);
    const float label_width = std::min(width(), font.stringWidth(visage::String(caption).toUtf32()) + 26);
    const float x = std::clamp(local_pointer.x + 12, 0.0f, std::max(0.0f, width() - label_width));
    const float y = std::clamp(local_pointer.y + 10, 0.0f, std::max(0.0f, height() - 32));
    drag_label_.setBounds(x, y, label_width, 32);
    if (drag_caption_ != caption || drag_accent_ != accent) {
      drag_caption_ = std::move(caption);
      drag_accent_ = accent;
      drag_label_.redraw();
      drop_placeholder_.redraw();
    }
    if (!drag_label_.isVisible()) drag_label_.setVisible(true);
  }

  void hideDragPreview() {
    drop_placeholder_.setVisible(false);
    drag_label_.setVisible(false);
  }

  void addStrip(visage::Frame* strip) { content_.addChild(strip); }
  void removeStrip(visage::Frame* strip) { content_.removeChild(strip); }
  float contentWidth() const { return content_width_; }
  float offset() const { return offset_; }
  float maximumOffset() const { return std::max(0.0f, content_width_ - width()); }

  void setContentWidth(float width) {
    if (width == content_width_)
      return;
    content_width_ = width;
    setOffset(offset_);
  }

  void setOffset(float offset) {
    coarse_scroll_active_ = false;
    scroll_frame_time_.reset();
    wheel_target_ = std::clamp(offset, 0.0f, maximumOffset());
    placeContent(wheel_target_);
  }

  bool scrollCoarseWheel(float delta) {
    const float target = std::clamp(wheel_target_ - delta * 64.0f,
                                    0.0f, maximumOffset());
    if (target == wheel_target_)
      return false;
    wheel_target_ = target;
    coarse_scroll_active_ = true;
    return true;
  }

  void advanceScrollFrame(double time) {
    if (!coarse_scroll_active_) return;
    const double elapsed = scroll_frame_time_ ? time - *scroll_frame_time_ : 1.0 / 60.0;
    scroll_frame_time_ = time;
    const float remaining = wheel_target_ - offset_;
    if (std::abs(remaining) < 1.0f) {
      setOffset(wheel_target_);
      return;
    }
    // Match the animation duration across different host display cadences.
    const float blend = static_cast<float>(-std::expm1(-std::clamp(elapsed, 0.0, 0.05) / 0.045));
    if (blend > 0)
      placeContent(offset_ + remaining * blend);
  }

  void placeContent(float offset) {
    offset_ = std::clamp(offset, 0.0f, maximumOffset());
    updateInnerScrollBar();
    const float x = -std::round(offset_ * dpiScale()) / dpiScale();
    if (content_.width() == content_width_ && content_.height() == height())
      content_.moveTo(x, 0);
    else
      content_.setBounds(x, 0, content_width_, height());
    if (onPositionChanged) onPositionChanged();
  }

  bool validateScrollTranslation() {
    if (maximumOffset() < 40) return true;
    const float initial = offset_;
    setOffset(0);
    int resizes = 0;
    const std::function<void()> count_resize = [&] { ++resizes; };
    content_.onResize() += count_resize;
    scrollCoarseWheel(-0.5f);
    scrollCoarseWheel(-0.5f);
    advanceScrollFrame(1.0);
    const float first_frame = offset_;
    advanceScrollFrame(1.0 + 1.0 / 120.0);
    if (offset_ <= first_frame) {
      content_.onResize() -= count_resize;
      setOffset(initial);
      return false;
    }
    const bool moved = offset_ > 0 && content_.x() < 0;
    setOffset(maximumOffset());
    const bool reached_end = offset_ == maximumOffset();
    setOffset(initial);
    content_.onResize() -= count_resize;
    return moved && reached_end && resizes == 0;
  }

  void resized() override { setOffset(offset_); }

  bool mouseWheel(const visage::MouseEvent& event) override {
    const float x = event.precise_wheel_delta_x;
    const float y = event.precise_wheel_delta_y;
    if (!IsHorizontalWheel(event))
      return false;
    const float delta = x != 0.0f ? x : y;
    const float previous = offset_;
    setOffset(offset_ - 100.0f * delta);
    return previous != offset_;
  }

  std::function<void()> onPositionChanged;

private:
  float innerThumbWidth() const {
    return std::min(width(), std::max(20.0f, width() * width() /
                                      std::max(1.0f, content_width_)));
  }

  void moveInnerThumb(float x) {
    const float thumb = innerThumbWidth();
    const float travel = width() - thumb;
    if (travel > 0)
      setOffset((x - thumb / 2) / travel * maximumOffset());
  }

  void updateInnerScrollBar() {
    if (!inner_track_.parent())
      return;
    const bool visible = maximumOffset() > 1;
    if (inner_track_.isVisible() != visible)
      inner_track_.setVisible(visible);
    inner_track_.setBounds(0, std::max(0.0f, height() - 5), width(), 5);
    inner_track_.redraw();
  }

  visage::Frame content_{"rack-strips"};
  visage::Frame drop_placeholder_{"rack-drag-placeholder"};
  visage::Frame drag_label_{"rack-drag-label"};
  std::string drag_caption_;
  unsigned int drag_accent_ = 0xff6ac8d4;
  visage::Frame inner_track_{"channel-rack-scrollbar"};
  float content_width_ = 0.0f;
  float offset_ = 0.0f;
  float wheel_target_ = 0.0f;
  bool coarse_scroll_active_ = false;
  std::optional<double> scroll_frame_time_;
};

// Shared by section rails, channel headers and participant headers. It
// previews a destination while dragging and commits the model order on release.
class HorizontalRackDrag : public visage::EventTimer {
public:
  using Items = std::vector<visage::Frame*>;

  void attach(visage::Frame& handle, RackViewport& viewport,
              std::function<bool(visage::Point)> hit,
              std::function<Items()> items,
              std::function<void(visage::Frame*, visage::Frame*)> drop,
              std::function<void()> click = {},
              std::function<Items(const visage::Frame*)> companions = {},
              std::function<std::string()> caption = {},
              unsigned int accent = 0xff6ac8d4) {
    handle.onMouseDown() += [this, &handle, &viewport, hit = std::move(hit),
                             items = std::move(items), drop = std::move(drop),
                             click = std::move(click), companions = std::move(companions),
                             caption = std::move(caption), accent](const visage::MouseEvent& event) {
      if (!event.isLeftButton() || !hit(event.position)) return;
      cancel();
      source_ = &handle;
      viewport_ = &viewport;
      start_ = pointer_ = event.window_position;
      items_ = items;
      drop_ = drop;
      click_ = click;
      companions_ = companions;
      caption_ = caption ? caption() : handle.name();
      accent_ = accent;
    };
    handle.onMouseDrag() += [this, &handle](const visage::MouseEvent& event) {
      if (source_ != &handle) return;
      pointer_ = event.window_position;
      if (!dragging_ && std::hypot(pointer_.x - start_.x, pointer_.y - start_.y) < 7) return;
      if (!dragging_) {
        dragging_ = true;
        beginPreview();
        startTimer(16);
      }
      updateDestination();
    };
    handle.onMouseUp() += [this, &handle](const visage::MouseEvent& event) {
      if (source_ != &handle) return;
      const bool moved = dragging_;
      if (moved && event.isLeftButton()) {
        pointer_ = event.window_position;
        updateDestination();
      }
      auto* before = before_;
      const auto drop = drop_;
      const auto click = click_;
      cancel();
      if (!event.isLeftButton()) return;
      if (moved) drop(&handle, before);
      else if (click) click();
    };
  }

  void cancelIf(const visage::Frame* frame) {
    if (source_ == frame || (source_ && before_ == frame) ||
        std::any_of(slots_.begin(), slots_.end(), [&](const auto& slot) {
          return std::find(slot.frames.begin(), slot.frames.end(), frame) != slot.frames.end();
        })) cancel();
  }

  void cancel() {
    stopTimer();
    if (viewport_) viewport_->hideDragPreview();
    for (auto& slot : slots_)
      for (auto* frame : slot.frames) {
        moveRegion(*frame, 0);
        if (frame->region()->isVisible() != frame->isVisible())
          frame->region()->setVisible(frame->isVisible());
      }
    slots_.clear();
    viewport_ = nullptr;
    source_ = nullptr;
    before_ = nullptr;
    items_ = {};
    drop_ = {};
    click_ = {};
    companions_ = {};
    dragging_ = false;
  }

  void timerCallback() override {
    if (!dragging_ || !source_->isDrawing()) {
      cancel();
      return;
    }
    // The channel rack may fit itself, while its enclosing workspace scrolls.
    for (auto* frame = static_cast<visage::Frame*>(viewport_); frame; frame = frame->parent()) {
      auto* view = dynamic_cast<RackViewport*>(frame);
      if (!view) continue;
      const auto area = visibleArea(*view);
      if (pointer_.y < area.y() || pointer_.y > area.bottom()) continue;
      const float from_left = pointer_.x - area.x();
      const float from_right = area.right() - pointer_.x;
      const float step = from_left < 26 ? -std::clamp((26 - from_left) / 3, 0.0f, 14.0f) :
                         from_right < 26 ? std::clamp((26 - from_right) / 3, 0.0f, 14.0f) : 0;
      if (step == 0) continue;
      const float previous = view->offset();
      view->setOffset(previous + step / view->windowScale());
      if (previous != view->offset()) break;
    }
    updateDestination();
  }

private:
  static visage::Bounds visibleArea(const visage::Frame& frame) {
    auto bounds = BoundsInWindow(frame);
    for (auto* parent = frame.parent(); parent; parent = parent->parent())
      bounds = bounds.intersection(BoundsInWindow(*parent));
    return bounds;
  }

  struct Slot {
    visage::Frame* handle;
    Items frames;
    float x;
    float width;
    float y_offset;
    float height;
    float span;
    float offset = 0;
    float from = 0;
    float target = 0;
    std::chrono::steady_clock::time_point changed{};
  };

  static void moveRegion(visage::Frame& frame, float offset) {
    const int x = frame.nativeX() + static_cast<int>(std::lround(offset * frame.dpiScale()));
    auto* region = frame.region();
    if (region->x() != x)
      region->setBounds(x, frame.nativeY(), frame.nativeWidth(), frame.nativeHeight());
  }

  void beginPreview() {
    const float origin = viewport_->positionInWindow().x - viewport_->offset() * viewport_->windowScale();
    for (auto* handle : items_()) {
      if (!handle->isVisible() || handle->width() <= 0) continue;
      const auto handle_bounds = BoundsInWindow(*handle);
      float left = handle_bounds.x();
      float right = handle_bounds.right();
      float top = handle_bounds.y();
      float bottom = handle_bounds.bottom();
      Items frames{handle};
      if (companions_) {
        for (auto* companion : companions_(handle)) {
          if (!companion->isVisible() || companion->width() <= 0) continue;
          frames.push_back(companion);
          const auto bounds = BoundsInWindow(*companion);
          left = std::min(left, bounds.x());
          right = std::max(right, bounds.right());
          top = std::min(top, bounds.y());
          bottom = std::max(bottom, bounds.bottom());
        }
      }
      const float width = right - left;
      slots_.push_back({handle, std::move(frames), left - origin, width,
                        top - handle_bounds.y(), bottom - top, width + 8});
    }
    for (std::size_t i = 0; i + 1 < slots_.size(); ++i)
      slots_[i].span = slots_[i + 1].x - slots_[i].x;
    if (slots_.size() > 1) {
      auto& last = slots_.back();
      const auto& previous = slots_[slots_.size() - 2];
      last.span = last.width + std::max(0.0f, previous.span - previous.width);
    }
    for (const auto& slot : slots_)
      if (slot.handle == source_)
        for (auto* frame : slot.frames) frame->region()->setVisible(false);
  }

  void updateDestination() {
    const auto area = visibleArea(*viewport_);
    const auto source = std::find_if(slots_.begin(), slots_.end(), [&](const auto& slot) {
      return slot.handle == source_;
    });
    if (source == slots_.end()) return;

    // Keep the original slot centers fixed while neighbors animate. Their
    // visual movement cannot pull the pointer across its own drop threshold.
    const float origin = viewport_->positionInWindow().x - viewport_->offset() * viewport_->windowScale();
    const bool in_lane = area.width() > 0 && area.height() > 0 &&
                         pointer_.y >= area.y() && pointer_.y <= area.bottom();
    auto destination = in_lane ? std::find_if(slots_.begin(), slots_.end(), [&](const auto& slot) {
      return slot.handle != source_ && pointer_.x < origin + slot.x + slot.width / 2;
    }) : source;
    before_ = destination == slots_.end() ? nullptr : destination->handle;
    const float x = destination == slots_.end() ? slots_.back().x + slots_.back().span :
                                                  destination->x;
    const float placeholder_x = x - (destination > source ? source->span : 0);
    const auto now = std::chrono::steady_clock::now();
    for (auto slot = slots_.begin(); slot != slots_.end(); ++slot) {
      if (slot == source) continue;
      const float target = slot >= destination && slot < source ? source->span :
                           slot > source && slot < destination ? -source->span : 0;
      if (slot->target != target) {
        slot->from = slot->offset;
        slot->target = target;
        slot->changed = now;
      }
      const float elapsed = std::chrono::duration<float>(now - slot->changed).count();
      slot->offset = std::lerp(slot->from, target, EaseOut(elapsed / 0.145f));
      for (auto* frame : slot->frames) moveRegion(*frame, slot->offset / frame->windowScale());
    }
    visage::Bounds placeholder;
    if (in_lane)
      placeholder = {origin + placeholder_x, source_->positionInWindow().y + source->y_offset,
                     source->width, source->height};
    viewport_->showDragPreview(placeholder, pointer_, caption_, accent_);
  }

  visage::Frame* source_ = nullptr;
  RackViewport* viewport_ = nullptr;
  visage::Frame* before_ = nullptr;
  visage::Point start_;
  visage::Point pointer_;
  std::function<Items()> items_;
  std::function<void(visage::Frame*, visage::Frame*)> drop_;
  std::function<void()> click_;
  std::function<Items(const visage::Frame*)> companions_;
  std::vector<Slot> slots_;
  std::string caption_;
  unsigned int accent_ = 0xff6ac8d4;
  bool dragging_ = false;
};

template <typename Sequence, typename Match>
bool MoveRackItemBefore(Sequence& sequence, Match match, const visage::Frame* source,
                        const visage::Frame* before) {
  if (source == before) return false;
  const auto from = std::find_if(sequence.begin(), sequence.end(), [&](const auto& entry) {
    return match(entry) == source;
  });
  const auto to = std::find_if(sequence.begin(), sequence.end(), [&](const auto& entry) {
    return match(entry) == before;
  });
  if (from == sequence.end() || (before && to == sequence.end())) return false;
  if (from < to) {
    if (from + 1 == to) return false;
    std::rotate(from, from + 1, to);
  } else {
    std::rotate(to, from, from + 1);
  }
  return true;
}

// Use stable layout keys without writing participant or track names to disk.
std::uint64_t RemoteRackOrderKey(std::string_view participant, std::string_view track = {}) {
  std::uint64_t hash = 14695981039346656037ULL;
  const auto append = [&](std::string_view text) {
    for (const char character : text)
      hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
  };
  append(participant);
  append(std::string_view("\0", 1));
  append(track);
  return hash;
}

class MonitorMasterStrip : public visage::Frame, public visage::EventTimer, public ControlHelp {
public:
  MonitorMasterStrip(std::string title, std::string detail, bool click = false)
      : Frame(title), title_(std::move(title)), detail_(std::move(detail)), click_(click) {
    startTimer(33);
  }

  std::function<void(double)> onGain;
  std::function<void(double)> onPan;
  std::function<void(bool)> onMuted;
  std::function<void(bool)> onSolo;
  std::function<void(int)> onOutput;

  void setState(double gain, float left, float right, double pan, bool muted, bool solo,
                bool audible, int output_route = 0, int output_count = 2) {
    if (drag_ != Drag::Gain) gain_ = static_cast<float>(gain);
    if (drag_ != Drag::Pan) pan_ = static_cast<float>(pan);
    left_.Push(left);
    right_.Push(right);
    muted_ = muted;
    solo_ = solo;
    audible_ = audible;
    output_count_ = output_count;
    const int first = output_route < 8 ? output_route * 2 : output_route - 8;
    output_route_ = first + (output_route < 8 ? 1 : 0) < output_count ? output_route : 0;
    redraw();
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(kPanelRaised);
    canvas.roundedRectangle(0, 0, width(), height(), 9);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1, height() - 1, 9, 1);
    canvas.fill(1, 55, width() - 2, 1);
    DrawHeading(canvas, title_, 11, kText, 4, 7, width() - 8, 20, visage::Font::kCenter);
    DrawText(canvas, detail_, 10, kTextMuted, 4, 27, width() - 8, 16, visage::Font::kCenter);
    DrawHeading(canvas, click_ ? "CLICK" : "MONITOR", 11, kCyan, 5, 57,
             width() - 10, 16, visage::Font::kCenter);
    DrawText(canvas, FormatLevel(gain_), 11, kText, 8, 73, width() - 16, 19);
    const float bottom = faderBottom();
    DrawRackFader(canvas, 36, kFaderTop, bottom, gain_,
                  audible_ ? kCyan : BlendColor(kTrack, kCyan, 0.40f));
    const bool mono = click_ && output_route_ >= 8;
    const float peak = mono ? left_.maximum() : std::max(left_.maximum(), right_.maximum());
    DrawRackMeter(canvas, rackMeter(), mono ? 1 : 2,
                  {left_.level(), right_.level()}, {left_.marker(), right_.marker()}, peak >= 1.0f ? "OVER" : "");
    const auto readout = peakReadout();
    DrawText(canvas, FormatRackPeak(peak), 8,
             peak >= 1.0f ? kRed : kTextMuted, readout.x(), readout.y(),
             readout.width(), readout.height(), visage::Font::kRight);
    DrawText(canvas, click_ ? "CLICK PAN" : "MON PAN", 9, kTextMuted, 8,
             panY() - 22, width() - 16, 15, visage::Font::kCenter);
    DrawPanSlider(canvas, 14, panY() - 3, width() - 28, pan_, kCyan);
    DrawButton(canvas, "M", 8, buttonY(), 57, 24, muted_, kRed);
    DrawButton(canvas, "S", 70, buttonY(), 57, 24, solo_, kAmber);
    if (click_) {
      DrawText(canvas, "DAW OUT", 9, kTextMuted, 8, height() - 48,
               width() - 16, 16, visage::Font::kCenter);
      DrawDropdown(canvas, outputName(output_route_), 8, height() - 31, width() - 16, 23);
    }
  }

  std::string_view helpAt(visage::Point point) const override {
    if (rackMeter().hit(point, peakReadout()))
      return "Click to reset the maximum peak and OVER indicator.";
    const auto help = HelpAt(point, {
        {{8, buttonY(), 57, 24}, "Mute or unmute this monitor bus."},
        {{70, buttonY(), 57, 24}, "Solo this monitor bus."},
        {{8, panY() - 9, width() - 16, 18}, "Adjust the stereo balance of this bus."},
        {{15, kFaderTop - 7, 42, faderBottom() - kFaderTop + 14}, "Adjust the master level of this bus."},
    });
    if (help.empty() && click_ && visage::Bounds(8, height() - 31, width() - 16, 23).contains(point))
      return "Choose the DAW outputs that carry the metronome.";
    return help;
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton()) return;
    const auto point = event.position;
    if (click_ && visage::Bounds(8, height() - 31, width() - 16, 23).contains(point)) {
      showOutputs();
    } else if (visage::Bounds(8, buttonY(), 57, 24).contains(point)) {
      muted_ = !muted_;
      if (onMuted) onMuted(muted_);
    } else if (visage::Bounds(70, buttonY(), 57, 24).contains(point)) {
      solo_ = !solo_;
      if (onSolo) onSolo(solo_);
    } else if (std::abs(point.y - panY()) <= 9 && point.x >= 8 && point.x <= width() - 8) {
      drag_ = Drag::Pan;
      updateDrag(point, event.repeatClickCount() == 2);
    } else if (rackMeter().hit(point, peakReadout())) {
      left_.ResetPeak();
      right_.ResetPeak();
    } else if (std::abs(point.x - 36) <= 21 &&
               point.y >= kFaderTop - 7 && point.y <= faderBottom() + 7) {
      drag_ = Drag::Gain;
      updateDrag(point, event.repeatClickCount() == 2);
    }
    redraw();
  }

  void mouseDrag(const visage::MouseEvent& event) override { updateDrag(event.position, false); }
  void mouseUp(const visage::MouseEvent&) override { drag_ = Drag::None; }

  void timerCallback() override {
    const auto now = std::chrono::steady_clock::now();
    const float seconds = std::chrono::duration<float>(now - last_meter_advance_).count();
    last_meter_advance_ = now;
    const bool active = left_.marker() >= 0.001f || right_.marker() >= 0.001f;
    left_.Advance(seconds);
    right_.Advance(seconds);
    if (active && CanPaintMeter(*this)) redraw();
  }

private:
  enum class Drag { None, Gain, Pan };
public:
  static constexpr float kFaderTop = 98;
  static constexpr float kSpaceBelowFader = 124;
  static constexpr float kMaxHeight = kFaderTop + kRackFaderMaxLength + kSpaceBelowFader;

private:
  float panY() const { return height() - (kSpaceBelowFader - 33.0f); }
  float buttonY() const { return panY() + 13; }
  float faderBottom() const { return std::max(kFaderTop + 1, panY() - 33); }

  void updateDrag(visage::Point point, bool reset) {
    if (drag_ == Drag::Gain) {
      gain_ = reset ? 1.0f : GainForSliderPosition((faderBottom() - point.y) /
                                                   (faderBottom() - kFaderTop), kMaximumFaderDb);
      if (onGain) onGain(static_cast<double>(gain_));
    } else if (drag_ == Drag::Pan) {
      pan_ = reset ? 0.0f : std::clamp(2 * (point.x - 14) / (width() - 28) - 1, -1.0f, 1.0f);
      if (onPan) onPan(static_cast<double>(pan_));
    }
    redraw();
  }

  static std::string outputName(int route) {
    return OutputRouteLabel(route);
  }

  void showOutputs() {
    visage::PopupMenu menu;
    for (int i = 0; i < output_count_ / 2; ++i)
      menu.addOption(i, OutputMenuLabel(i)).select(i == output_route_);
    for (int i = 0; i < output_count_; ++i)
      menu.addOption(i + 8, outputName(i + 8)).select(i + 8 == output_route_);
    menu.onSelection() += [this](int route) {
      output_route_ = route;
      if (onOutput) onOutput(route);
      redraw();
    };
    menu.show(this, {8, height() - 8});
  }

  RackMeterGeometry rackMeter() const { return {62, kFaderTop, faderBottom() - kFaderTop}; }
  visage::Bounds peakReadout() const { return {65, 73, width() - 73, 19}; }

  std::string title_;
  std::string detail_;
  bool click_;
  Drag drag_ = Drag::None;
  bool muted_ = false;
  bool solo_ = false;
  bool audible_ = true;
  float gain_ = 1.0f;
  float pan_ = 0.0f;
  int output_route_ = 0;
  int output_count_ = 2;
  PeakMeterBallistics left_;
  PeakMeterBallistics right_;
  std::chrono::steady_clock::time_point last_meter_advance_ = std::chrono::steady_clock::now();
};

class VerticalSplitGrip : public visage::Frame {
public:
  static constexpr float kHeight = 10;
  VerticalSplitGrip(std::string name, visage::Frame& owner, float& share,
                    float minimum = 0.25f, float maximum = 0.75f)
      : Frame(std::move(name)) {
    setCursorStyle(visage::MouseCursor::VerticalResize);
    TrackSurfaceHover(*this, hovered_);
    onMouseDrag() += [this, &owner, &share, minimum, maximum](const auto& event) {
      const float delta = event.relativePosition().y;
      share = dragShare ? dragShare(delta)
                        : std::clamp(share + delta / std::max(1.0f, owner.height()), minimum, maximum);
      owner.resized();
    };
    onMouseUp() += [this, &share](const auto&) { if (onCommit) onCommit(share); };
  }

  std::function<void(float)> onCommit;
  std::function<float(float)> dragShare;

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(hovered_ ? kCyan : kTextMuted);
    canvas.roundedRectangle(width() / 2 - 15, (height() - 3) / 2, 30, 3, 1.5f);
  }

private:
  bool hovered_ = false;
};

class MonitorMastersPanel : public visage::Frame {
public:
  static constexpr float kWidth = 3 * kRackStripWidth + 2 * kRackGap + 32;

  MonitorMastersPanel() : Frame("monitor-masters") {
    addChild(faders_);
    faders_.addScrolledChild(fader_body_);
    for (auto* strip : {&local, &remote, &click}) fader_body_.addChild(*strip);
    addChild(divider_);
    divider_.dragShare = [this](float delta) {
      const float room = std::max(0.0f, height() - VerticalSplitGrip::kHeight);
      return clampFaderPane(divider_.y() + delta, room) / std::max(1.0f, room);
    };
    addChild(audition_);
    audition_.addScrolledChild(body_);
    body_.onDraw() = [this](visage::Canvas& canvas) { drawRoutes(canvas); };
    body_.onMouseDown() += [this](const visage::MouseEvent& event) {
      if (!event.isLeftButton() || event.position.x < kWidth - 80) return;
      float y = 28;
      for (const auto& route : routes_) {
        if (event.position.y >= y && event.position.y < y + 27 && onAudition) {
          onAudition(route.remote, route.id, !route.audition);
          return;
        }
        y += 29;
      }
    };
  }

  std::function<void(bool, int, bool)> onAudition;

  void setRoutes(const SessionUiState& state) {
    std::vector<Route> routes;
    for (const auto& route : state.local_inputs) {
      if (!route.available || route.route_index < 0) continue;
      routes.push_back({route.custom_name.empty() ? route.source_pair : route.custom_name,
                         route.route_index, false, route.audition_send});
    }
    for (const auto& route : state.remote_channels) {
      if (!route.controls_enabled || route.choice_index < 0) continue;
      routes.push_back({route.participant + " / " + route.channel, route.choice_index,
                         true, route.audition_record});
    }
    if (routes == routes_) return;
    routes_ = std::move(routes);
    layoutBody();
    body_.redraw();
  }

  bool active(int index) const { return (views_ & (1 << index)) != 0; }
  int viewMask() const { return views_; }

  bool toggle(int index) {
    const int next = views_ ^ (1 << index);
    if (!next) return false;
    setLayout(next, share_);
    return true;
  }

  void setLayout(int views, float share) {
    views_ = views;
    share_ = share;
    layoutBody();
  }

  void resized() override { layoutBody(); }
  bool splitKeepsControlsVisible() const {
    if (views_ != 3 || height() < kMinStripHeight + kStripPadding +
                                    kMinAuditionHeight + VerticalSplitGrip::kHeight)
      return true;
    return faders_.height() == fader_body_.height() && audition_.y() >= faders_.bottom();
  }

  void onSplitCommit(std::function<void(float)> callback) {
    divider_.onCommit = std::move(callback);
  }

  MonitorMasterStrip local{"LOCAL MONITOR", "Monitoring bus"};
  MonitorMasterStrip remote{"REMOTE RETURN", "Monitoring bus"};
  MonitorMasterStrip click{"METRONOME", "Click · DAW output", true};

private:
  struct Route {
    std::string name;
    int id;
    bool remote;
    bool audition;
    bool operator==(const Route&) const = default;
  };

  static constexpr float kMinStripHeight = 270;
  static constexpr float kStripPadding = 10;
  static constexpr float kMinAuditionHeight = 58;

  static float clampFaderPane(float desired, float room) {
    const float available = std::max(0.0f, room - kMinAuditionHeight);
    const float minimum = std::min(kMinStripHeight + kStripPadding, available);
    const float maximum = std::min(MonitorMasterStrip::kMaxHeight + kStripPadding, available);
    return std::clamp(desired, minimum, maximum);
  }

  void layoutBody() {
    if (height() <= 0) return;
    const bool split = views_ == 3;
    const float gap = split ? VerticalSplitGrip::kHeight : 0;
    const float room = std::max(0.0f, height() - gap);
    const float fader_height = active(0)
        ? (split ? clampFaderPane(std::round(room * share_), room) : room)
        : 0;
    faders_.setVisible(active(0));
    faders_.setBounds(0, 0, width(), fader_height);
    divider_.setVisible(split);
    divider_.setBounds(0, fader_height, width(), gap);
    audition_.setVisible(active(1));
    audition_.setBounds(0, fader_height + gap, width(), room - fader_height);
    const float strip_height = std::clamp(fader_height - kStripPadding, kMinStripHeight,
                                          MonitorMasterStrip::kMaxHeight);
    fader_body_.setBounds(0, 0, width(), strip_height + kStripPadding);
    faders_.setScrollableHeight(strip_height + kStripPadding, fader_height);
    const float needed = 28.0f + 29.0f * static_cast<float>(routes_.size());
    body_.setBounds(0, 0, width(), needed);
    audition_.setScrollableHeight(needed, audition_.height());
    float x = 10;
    for (auto* strip : {&local, &remote, &click}) {
      strip->setBounds(x, 5, kRackStripWidth, strip_height);
      x += kRackStripWidth + kRackGap;
    }
  }

  void drawRoutes(visage::Canvas& canvas) {
    float y = 5;
    DrawText(canvas, "CHANNEL MONITOR / AUDITION", 10, kTextMuted, 10, y, kWidth - 20, 18);
    y += 23;
    for (const auto& route : routes_) {
      DrawText(canvas, route.name, 11, kText, 16, y, kWidth - 104, 24);
      DrawButton(canvas, route.audition ? "AUD" : "MON", kWidth - 80, y, 58, 24,
                 route.audition, kAmber);
      y += 29;
    }
  }

  int views_ = 1;
  float share_ = 0.50f;
  RackVerticalScroll faders_{"monitor-faders"};
  visage::Frame fader_body_{"monitor-faders-body"};
  RackVerticalScroll audition_{"monitor-audition"};
  VerticalSplitGrip divider_{"monitor-split", *this, share_};
  visage::Frame body_{"monitor-masters-body"};
  std::vector<Route> routes_;
};

class RackSection : public visage::Frame, public ControlHelp {
public:
  static constexpr float kRailWidth = 50.0f;

  enum class Icon { Connect, Chat, Monitor, Send, Receive, Record, Tutorial };

  RackSection(std::string title, Icon icon, unsigned int accent)
      : Frame(title), title_(std::move(title)), icon_(icon), accent_(accent) {
    TrackSurfaceHover(*this, rail_hovered_);
  }

  void attach(visage::Frame& body, std::function<void()> toggle) {
    body_ = &body;
    toggle_ = std::move(toggle);
    addChild(body);
  }

  bool bodyOpen() const { return open_; }
  float expandedWidth() const { return kRailWidth + body_->width() * body_->dpiScale() / dpiScale(); }

  std::function<void()> onHelp;
  std::function<void(int)> onPin;
  bool draggable = false;
  const std::string& rackDragCaption() const { return title_; }

  bool railDragArea(visage::Point position) const {
    return draggable && position.x < kRailWidth && position.y < railTitleBottom() &&
           (!onHelp || !helpButton().contains(position));
  }

  void clickRail() { if (toggle_) toggle_(); }
  int pin_side = 0;

  void setViewActions(std::string_view labels, std::span<const std::string_view> help,
                      std::function<bool(int)> active, std::function<void(int)> toggle) {
    view_labels_ = labels;
    view_help_ = help;
    view_active_ = std::move(active);
    view_toggle_ = std::move(toggle);
  }

  void setChildrenAction(std::function<bool()> are_collapsed, std::function<void()> action) {
    children_collapsed_ = std::move(are_collapsed);
    children_action_ = std::move(action);
  }

  void setSettingsAction(std::function<void()> action) { settings_ = std::move(action); }
  void setSettingsActive(bool active) {
    settings_active_ = active;
    redraw();
  }

  void place(float x, float y, float body_width, float height, bool open,
             float animated_width = -1.0f) {
    const float visible_width = animated_width >= 0 ? animated_width :
                                open ? body_width : 0.0f;
    const bool paint_body = open || visible_width > 0;
    setBounds(x, y, kRailWidth + visible_width, height);
    if (open_ != open || body_->isVisible() != paint_body) {
      open_ = open;
      body_->setIgnoresMouseEvents(!open, open);
      body_->setVisible(paint_body);
      redraw();
    }
    // Frame bounds use the child's scale. Convert from the rack's logical
    // coordinates so an independently scaled body still meets its rail.
    const float body_units = dpiScale() / body_->dpiScale();
    body_->setBounds(kRailWidth * body_units, 0,
                     paint_body ? body_width * body_units : 0.0f, height * body_units);
  }

  void draw(visage::Canvas& canvas) override {
    constexpr float radius = 11;
    const bool tutorial = icon_ == Icon::Tutorial;
    canvas.setColor(tutorial ? 0xff17291f : kPanel);
    canvas.roundedRectangle(0, 0, width(), height(), radius);
    canvas.saveState();
    canvas.trimClampBounds(0, 0, kRailWidth, height());
    canvas.setColor(BlendColor(0xff172832, accent_, rail_hovered_ ? 0.16f : 0.11f));
    canvas.roundedRectangle(0, 0, width(), height(), radius);
    canvas.restoreState();
    canvas.setColor(tutorial ? 0xff4b7250 : kBorder);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1, height() - 1, radius, 1);
    if (width() > kRailWidth + radius) {
      canvas.setColor(BlendColor(0xff314953, accent_, 0.23f));
      canvas.fill(kRailWidth - 1, 1, 1, height() - 2);
    }
    drawIcon(canvas);
    const float title_top = onHelp ? helpButton().bottom() + 5 : 42;
    const float title_height = railTitleBottom() - title_top - 5;
    if (title_height >= 24) {
      const auto full = visage::String(title_).toUtf32();
      const float measured = Font(12, TextWeight::Bold).stringWidth(full);
      const float size = std::clamp(12 * title_height / std::max(1.0f, measured), 8.0f, 12.0f);
      canvas.saveState();
      canvas.trimClampBounds(0, title_top, kRailWidth, title_height);
      canvas.setColor(kText);
      canvas.text(title_, Font(size, TextWeight::Bold), visage::Font::kCenter,
                  0, title_top, kRailWidth, title_height, visage::Direction::Left);
      canvas.restoreState();
    }
    const float button_y = height() - 41;
    DrawButton(canvas, "", 10, button_y, 30, 30);
    const float tip = bodyOpen() ? 22.0f : 28.0f;
    const float base = bodyOpen() ? 28.0f : 22.0f;
    canvas.setColor(kText);
    canvas.segment(base, button_y + 10, tip, button_y + 15, 2, true);
    canvas.segment(tip, button_y + 15, base, button_y + 20, 2, true);
    if (onHelp) {
      const auto help = helpButton();
      DrawButton(canvas, "?", help.x(), help.y(), help.width(), help.height());
    }
    if (bodyOpen() && onPin) {
      for (const int side : {-1, 1}) {
        const float y = button_y - (side < 0 ? 72 : 36);
        const float direction = static_cast<float>(side);
        const float cy = y + 15;
        const bool active = pin_side == side;
        DrawButton(canvas, "", 10, y, 30, 30, active, accent_);
        canvas.setColor(active ? ActiveButtonBorder(accent_) : kText);
        canvas.fill(24 + direction * 6, cy - 5, 1.5f, 10);
        canvas.segment(24 - direction * 3, cy - 4, 24 + direction, cy, 1.6f, true);
        canvas.segment(24 + direction, cy, 24 - direction * 3, cy + 4, 1.6f, true);
      }
    }
    if (bodyOpen() && view_toggle_) {
      for (int index = 0; index < static_cast<int>(view_labels_.size()); ++index) {
        const float y = viewButtonY(index);
        DrawButton(canvas, std::string(1, view_labels_[index]), 10, y, 30, 30,
                   view_active_(index), accent_);
      }
    }
    if (bodyOpen() && children_action_) {
      const float y = button_y - 72.0f;
      DrawButton(canvas, "", 10, y, 30, 30);
      const float cx = kRailWidth / 2;
      const float cy = y + 15;
      const bool collapsed = children_collapsed_();
      canvas.setColor(kText);
      canvas.fill(cx - 0.75f, cy - 4, 1.5f, 8);
      for (const float side : {-1.0f, 1.0f}) {
        const float tip = cx + side * (collapsed ? 7.0f : 3.5f);
        const float base = cx + side * (collapsed ? 3.5f : 7.0f);
        canvas.segment(base, cy - 4, tip, cy, 1.5f, true);
        canvas.segment(tip, cy, base, cy + 4, 1.5f, true);
      }
    }
    if (bodyOpen() && settings_) {
      const float y = button_y - 36.0f;
      DrawButton(canvas, "", 10, y, 30, 30, settings_active_, kCyan);
      canvas.setColor(settings_active_ ? ActiveButtonBorder(kCyan) : kTextMuted);
      const float cx = kRailWidth / 2;
      const float cy = y + 15.0f;
      canvas.roundedRectangleBorder(cx - 4.5f, cy - 4.5f, 9, 9, 4.5f, 2.7f);
      for (int tooth = 0; tooth < 8; ++tooth) {
        const float angle = 0.7853982f * static_cast<float>(tooth);
        const float dx = std::cos(angle);
        const float dy = std::sin(angle);
        canvas.segment(cx + dx * 3.7f, cy + dy * 3.7f,
                       cx + dx * 6.2f, cy + dy * 6.2f, 2.8f, false);
      }
    }
  }

  std::string_view helpAt(visage::Point point) const override {
    if (point.x >= kRailWidth)
      return {};
    const auto button = [&](float y) { return visage::Bounds(10, y, 30, 30); };
    if (onHelp && helpButton().contains(point))
      return "Open the tutorial for this panel.";
    if (bodyOpen() && onPin) {
      if (button(height() - 113).contains(point))
        return pin_side < 0 ? "Unpin Tutorials." : "Pin Tutorials to the left edge.";
      if (button(height() - 77).contains(point))
        return pin_side > 0 ? "Unpin Tutorials." : "Pin Tutorials to the right edge.";
    }
    if (bodyOpen() && view_toggle_) {
      for (int index = 0; index < static_cast<int>(view_labels_.size()); ++index)
        if (button(viewButtonY(index)).contains(point)) return view_help_[static_cast<std::size_t>(index)];
    }
    if (bodyOpen() && children_action_ && button(height() - 113).contains(point))
      return "Collapse or expand all channel groups in this panel.";
    if (bodyOpen() && settings_ && button(height() - 77).contains(point))
      return "Show or hide the channel settings overlays.";
    if (button(height() - 41).contains(point) || !draggable)
      return bodyOpen() ? "Collapse this panel." : "Expand this panel.";
    return "Click to expand or collapse this panel. Drag to reorder it.";
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton() || event.position.x >= kRailWidth)
      return;
    if (onHelp && helpButton().contains(event.position)) {
      onHelp();
      return;
    }
    if (bodyOpen() && onPin) {
      for (int side : {-1, 1}) {
        if (visage::Bounds(10, height() - (side < 0 ? 113 : 77), 30, 30).contains(event.position)) {
          onPin(side);
          return;
        }
      }
    }
    if (bodyOpen() && view_toggle_) {
      for (int index = 0; index < static_cast<int>(view_labels_.size()); ++index) {
        if (visage::Bounds(10, viewButtonY(index), 30, 30).contains(event.position)) {
          view_toggle_(index);
          redraw();
          return;
        }
      }
    }
    if (bodyOpen() && children_action_ &&
        visage::Bounds(10, height() - 113, 30, 30).contains(event.position)) {
      children_action_();
      redraw();
    } else if (bodyOpen() && settings_ &&
               visage::Bounds(10, height() - 77, 30, 30).contains(event.position)) {
      settings_();
    } else if (!railDragArea(event.position))
      clickRail();
  }

private:
  visage::Bounds helpButton() const { return {10, 45, 30, 27}; }

  float railTitleBottom() const {
    if (!bodyOpen()) return height() - 41;
    if (view_toggle_) return viewButtonY(0);
    if (children_action_ || onPin) return height() - 113;
    if (settings_) return height() - 77;
    return height() - 41;
  }

  float viewButtonY(int index) const { return height() - 41.0f - 36.0f * (static_cast<int>(view_labels_.size()) - index); }

  void drawIcon(visage::Canvas& canvas) const {
    constexpr float cx = kRailWidth / 2;
    constexpr float cy = 27;
    canvas.setColor(accent_);
    if (icon_ == Icon::Tutorial) {
      DrawText(canvas, "?", 20, accent_, 0, cy - 13, kRailWidth, 26, visage::Font::kCenter);
    } else if (icon_ == Icon::Record) {
      canvas.circle(cx - 8, cy - 8, 16);
    } else if (icon_ == Icon::Monitor) {
      canvas.roundedRectangleBorder(cx - 8, cy - 8, 16, 16, 8, 1);
      canvas.circle(cx - 6, cy - 6, 12);
    } else if (icon_ == Icon::Chat) {
      for (float y : {cy - 5, cy - 1, cy + 3}) {
        canvas.fill(cx - 6, y, 5, 2);
        canvas.fill(cx + 1, y, 5, 2);
      }
    } else if (icon_ == Icon::Connect) {
      DrawConnectionIcon(canvas, cx, cy);
    } else {
      const float tip = cy + (icon_ == Icon::Send ? -6 : 6);
      const float shoulder = cy + (icon_ == Icon::Send ? -1 : 1);
      canvas.segment(cx, tip, cx, 2 * cy - tip, 2.5f, true);
      canvas.segment(cx - 5, shoulder, cx, tip, 2.5f, true);
      canvas.segment(cx + 5, shoulder, cx, tip, 2.5f, true);
    }
  }

  std::string title_;
  Icon icon_;
  unsigned int accent_;
  visage::Frame* body_ = nullptr;
  std::function<void()> toggle_;
  std::function<void()> settings_;
  std::function<bool()> children_collapsed_;
  std::function<void()> children_action_;
  std::function<bool(int)> view_active_;
  std::string_view view_labels_;
  std::span<const std::string_view> view_help_;
  std::function<void(int)> view_toggle_;
  bool settings_active_ = false;
  bool rail_hovered_ = false;
  bool open_ = false;
};

class MixerPanel : public visage::Frame, public visage::EventTimer {
public:
  struct HeaderControlLayout {
    float label_x = 0.0f;
    float slider_x = 0.0f;
    float slider_width = 0.0f;
    float meter_x = 0.0f;
    float meter_width = 0.0f;
    float mute_x = 0.0f;
    float mute_width = 0.0f;
    float add_x = 0.0f;
    bool show_slider = false;
    bool show_meter = false;
  };

  explicit MixerPanel(std::string title)
      : Frame("panel-" + title), title_(std::move(title)), scroll_("scroll-" + title_) {
    setFlexLayout(true);
    const float padding = kNativeRack ? (title_ == "RECEIVE" ? 2 : 5) : 10;
    layout().setPadding(visage::Dimension(padding));
    layout().setFlexGap(kNativeRack ? 0_px : 6_px);
    addChild(title_bar_);
    addChild(scroll_);

    title_bar_.setName("title-" + title_);
    title_bar_.addChild(header_level_editor_);
    title_bar_.layout().setHeight(title_ == "SEND" ? 70_px : 34_px);
    title_bar_.layout().setFlexShrink(0.0f);
    configureHeaderLevelEditor();
    title_bar_.onDraw() = [this](visage::Canvas& canvas) {
      const HeaderControlLayout controls = headerControlLayout();
      const float title_width = controls.show_slider
                                    ? std::max(100.0f, controls.slider_x - 14.0f)
                                    : title_bar_.width() - 100.0f;
      canvas.setColor(title_ == "SEND" ? kAmber : kCyan);
      DrawDisclosureTriangle(canvas, 11.0f, 17.0f, !collapsed_, 5.0f);
      DrawText(canvas, title_, 19.0f, kText, 22.0f, 0.0f,
               std::max(70.0f, title_width - 20.0f),
               34.0f);
      const std::size_t channel_count = rows_.size();
      const std::size_t published_count =
          std::min(channel_count, static_cast<std::size_t>(std::max(0, server_max_local_channels_)));
      const std::string count = title_ == "SEND"
          ? (published_count < channel_count
                 ? std::to_string(published_count) + " OF "
                 : std::string{}) +
                std::to_string(channel_count) + (channel_count == 1 ? " SEND" : " SENDS")
          : std::to_string(channel_count) +
                (channel_count == 1 ? " CHANNEL" : " CHANNELS");
      if (title_ == "RECEIVE" && controls.show_slider) {
        DrawText(canvas, "MONITOR", 9.0f, kTextMuted, controls.label_x,
                 0.0f, controls.slider_width * 0.56f, 14.0f);
        if (!header_level_editor_.isVisible())
          DrawText(canvas, FormatLevelCompact(static_cast<float>(master_return_)),
                   9.0f, kText, controls.slider_x + controls.slider_width * 0.56f,
                   0.0f, controls.slider_width * 0.44f, 14.0f,
                   visage::Font::kRight);
        DrawSlider(canvas, controls.slider_x, 20.0f, controls.slider_width,
                   SliderPositionForGain(static_cast<float>(master_return_),
                                         kMaximumFaderDb),
                   kCyan, SliderPositionForGain(1.0f, kMaximumFaderDb));
        if (controls.show_meter) {
          DrawStereoMeter(canvas, controls.meter_x, 8.0f, controls.meter_width, 18.0f,
                          master_activity_.level(), master_activity_.level(), false);
        }
      }
      if (title_ == "SEND")
        DrawButton(canvas, "+ ADD", controls.add_x, 3.0f, 76.0f, 28.0f);
      if (title_ == "SEND" && controls.show_slider) {
        DrawText(canvas, "MONITOR", 9.0f, kTextMuted, controls.label_x,
                 0.0f, controls.slider_width * 0.56f, 14.0f);
        if (!header_level_editor_.isVisible())
          DrawText(canvas, FormatLevelCompact(static_cast<float>(input_master_)),
                   9.0f, kText, controls.slider_x + controls.slider_width * 0.56f,
                   0.0f, controls.slider_width * 0.44f, 14.0f,
                   visage::Font::kRight);
        DrawSlider(canvas, controls.slider_x, 20.0f, controls.slider_width,
                   SliderPositionForGain(static_cast<float>(input_master_),
                                         kMaximumFaderDb),
                   kCyan, SliderPositionForGain(1.0f, kMaximumFaderDb));
        if (controls.show_meter) {
          DrawStereoMeter(canvas, controls.meter_x, 8.0f, controls.meter_width,
                          18.0f, input_activity_left_.level(),
                          input_activity_right_.level(), false);
        }
      }
      if (!kNativeRack)
        DrawButton(canvas, "M", controls.mute_x, 3.0f, controls.mute_width,
                   28.0f, header_muted_, kRed);
      if (!kNativeRack || title_bar_.width() >= 440.0f)
        DrawText(canvas, count, 10.0f, kTextMuted, title_bar_.width() - 120.0f, 0.0f,
                 118.0f, 34.0f, visage::Font::kRight);
      if (title_ == "SEND" && !collapsed_) send_controls.draw(canvas, title_bar_.width(), 35, false);
    };
    title_bar_.onMouseDown() += [this](const visage::MouseEvent& event) {
      header_slider_drag_active_ = false;
      if (!event.isLeftButton())
        return;
      if (title_ == "SEND" && !collapsed_ && send_controls.mouseDown(event, title_bar_.width(), 35, false)) {
        title_bar_.redraw();
        return;
      }
      const HeaderControlLayout controls = headerControlLayout();
      if (event.repeatClickCount() == 2 &&
          isHeaderValuePosition(event.position)) {
        openHeaderLevelEditor();
        return;
      }
      if (inline_editor_coordinator_)
        inline_editor_coordinator_->commitActive();
      if (title_ == "SEND" && event.position.x >= controls.add_x - 5.0f &&
          event.position.x <= controls.add_x + 81.0f) {
        if (onAddRequested) onAddRequested();
        return;
      }
      if (!kNativeRack && event.position.x >= controls.mute_x - 5.0f &&
          event.position.x <= controls.mute_x + controls.mute_width + 5.0f) {
        header_muted_ = !header_muted_;
        if (onMonitorMuteChanged)
          onMonitorMuteChanged(header_muted_);
        title_bar_.redraw();
        return;
      }
      if (isHeaderSliderPosition(event.position)) {
        if (event.repeatClickCount() == 2)
          resetHeaderSlider();
        else {
          header_slider_drag_active_ = true;
          updateHeaderSlider(event.position.x);
        }
        return;
      }
      if (event.repeatClickCount() == 2) {
        setCollapsed(!collapsed_);
        if (onCollapsedChanged) onCollapsedChanged(collapsed_);
      } else if (event.position.x <= 34.0f) {
        setCollapsed(!collapsed_);
        if (onCollapsedChanged) onCollapsedChanged(collapsed_);
      }
    };
    title_bar_.onMouseDrag() += [this](const visage::MouseEvent& event) {
      if (send_controls.mouseDrag(event.position.x, title_bar_.width())) { title_bar_.redraw(); return; }
      if (header_slider_drag_active_)
        updateHeaderSlider(event.position.x);
    };
    title_bar_.onMouseUp() += [this](const visage::MouseEvent&) {
      send_controls.mouseUp();
      header_slider_drag_active_ = false;
    };
    title_bar_.onMouseMove() += [this](const visage::MouseEvent& event) {
      title_bar_.setCursorStyle(isHeaderSliderPosition(event.position)
                                    ? visage::MouseCursor::Pointing
                                    : visage::MouseCursor::Arrow);
    };
    title_bar_.onMouseExit() += [this](const visage::MouseEvent&) {
      title_bar_.setCursorStyle(visage::MouseCursor::Arrow);
    };

    scroll_.layout().setFlexGrow(1.0f);
    scroll_.scrollableLayout().setFlex(true);
    scroll_.scrollableLayout().setFlexRows(true);
    scroll_.scrollableLayout().setPaddingRight(12_px);
    scroll_.setScrollBarRounding(3.0f);
    if (kNativeRack) {
      scroll_.addScrolledChild(rack_);
      rack_.enableInnerScrollBar();
      if (title_ == "SEND") configureRackSendGroup();
      scroll_.onResize() += [this] { layoutRack(); };
    }
    startTimer(16);
  }

  void setInlineEditorCoordinator(InlineEditorCoordinator* coordinator) {
    inline_editor_coordinator_ = coordinator;
    if (send_group_strip_) send_group_strip_->setInlineEditorCoordinator(coordinator);
    for (auto& row : rows_)
      row->setInlineEditorCoordinator(coordinator);
    for (auto& group : remote_groups_)
      group->header->setInlineEditorCoordinator(coordinator);
  }

  HeaderControlLayout headerControlLayout() const {
    HeaderControlLayout result;
    const float width = title_bar_.width();
    if (kNativeRack) {
      const bool local = title_ == "SEND";
      const float count_width = width >= 440.0f ? 94.0f : 0.0f;
      result.add_x = width - count_width - 76.0f;
      result.mute_width = 30.0f;
      result.mute_x = (local ? result.add_x - 8.0f : width - count_width) -
                      result.mute_width;
      result.slider_x = local ? 96.0f : 140.0f;
      result.label_x = result.slider_x;
      const float control_width = result.mute_x - result.slider_x - 8.0f;
      result.slider_width = std::clamp(control_width * 0.62f, 0.0f, 124.0f);
      result.meter_x = result.slider_x + result.slider_width + 8.0f;
      result.meter_width = std::clamp(result.mute_x - result.meter_x - 8.0f,
                                      0.0f, 72.0f);
      result.show_slider = false;
      result.show_meter = false;
      return result;
    }
    result.add_x = width - 205.0f;
    result.mute_width = 32.0f;
    result.mute_x = result.add_x - result.mute_width - 8.0f;
    const float control_end = result.mute_x - 8.0f;
    constexpr float minimum_x = 108.0f;
    const float available_width = control_end - minimum_x;
    float gap = 0.0f;
    if (available_width >= 210.0f) {
      result.slider_width = 124.0f;
      result.meter_width = 72.0f;
      gap = 14.0f;
    }
    else if (available_width >= 168.0f) {
      result.slider_width = 96.0f;
      result.meter_width = 60.0f;
      gap = 12.0f;
    }
    else if (available_width >= 126.0f) {
      result.slider_width = 68.0f;
      result.meter_width = 48.0f;
      gap = 10.0f;
    }
    else {
      result.slider_width = 48.0f;
      result.meter_width = 34.0f;
      gap = 6.0f;
    }
    const float control_width = result.slider_width + gap + result.meter_width;
    result.show_slider = control_width > 0.0f;
    result.show_meter = result.show_slider;
    result.slider_x = control_end - control_width;
    result.meter_x = result.slider_x + result.slider_width + gap;
    result.label_x = result.slider_x;
    return result;
  }

  void resized() override {
    positionHeaderLevelEditor();
  }

  ParticipantHeader::MonitorControlLayout participantMonitorControlLayout() const {
    if (kNativeRack)
      return {140.0f, 85.0f, 233.0f, 42.0f, 283.0f, 25.0f, true};
    const HeaderControlLayout controls = headerControlLayout();
    return {
        .slider_x = controls.slider_x,
        .slider_width = controls.slider_width,
        .meter_x = controls.meter_x,
        .meter_width = controls.meter_width,
        .mute_x = controls.mute_x,
        .mute_width = controls.mute_width,
        .visible = controls.show_slider && controls.show_meter,
    };
  }

  bool isHeaderSliderPosition(visage::Point position) const {
    const HeaderControlLayout controls = headerControlLayout();
    return controls.show_slider &&
           (title_ == "SEND" || title_ == "RECEIVE") &&
           position.y >= 12.0f && position.y <= 34.0f &&
           position.x >= controls.slider_x - 8.0f &&
           position.x <= controls.slider_x + controls.slider_width + 8.0f;
  }

  bool isHeaderValuePosition(visage::Point position) const {
    const HeaderControlLayout controls = headerControlLayout();
    return controls.show_slider &&
           (title_ == "SEND" || title_ == "RECEIVE") &&
           position.y >= 0.0f && position.y <= 16.0f &&
           position.x >= controls.slider_x + controls.slider_width * 0.5f &&
           position.x <= controls.slider_x + controls.slider_width + 5.0f;
  }

  void configureHeaderLevelEditor() {
    header_level_editor_.setFont(Font(9.0f));
    header_level_editor_.setJustification(kNativeRack ? visage::Font::kLeft : visage::Font::kRight);
    header_level_editor_.setMargin(2.0f, 1.0f);
    header_level_editor_.setMultiLine(false);
    header_level_editor_.setSelectOnFocus(true);
    header_level_editor_.setVisible(false);
    header_level_editor_.setActive(false);
    header_level_editor_.onEnterKey() += [this] { commitHeaderLevelEditor(); };
    header_level_editor_.onEscapeKey() += [this] { closeHeaderLevelEditor(); };
    header_level_editor_.onFocusChange() += [this](bool focused, bool) {
      if (!focused && header_level_editor_.isVisible() &&
          !closing_header_level_editor_)
        commitHeaderLevelEditor();
    };
  }

  void positionHeaderLevelEditor() {
    const HeaderControlLayout controls = headerControlLayout();
    header_level_editor_.setBounds(
        controls.slider_x + controls.slider_width * 0.5f, 0.0f,
        controls.slider_width * 0.5f, 16.0f);
  }

  void openHeaderLevelEditor() {
    positionHeaderLevelEditor();
    if (inline_editor_coordinator_) {
      inline_editor_coordinator_->begin(
          &header_level_editor_, [this] { commitHeaderLevelEditor(); });
    }
    const float gain = static_cast<float>(
        title_ == "SEND" ? input_master_ : master_return_);
    header_level_editor_.setText(FormatLevelCompact(gain));
    header_level_editor_.setActive(true);
    header_level_editor_.setVisible(true);
    header_level_editor_.requestKeyboardFocus();
    header_level_editor_.selectAll();
    title_bar_.redraw();
  }

  void commitHeaderLevelEditor() {
    if (!header_level_editor_.isVisible())
      return;
    if (const auto gain = ParseGain(header_level_editor_.text().toUtf8())) {
      if (title_ == "SEND") {
        const bool changed =
            std::abs(input_master_ - static_cast<double>(*gain)) > 0.000001;
        input_master_ = static_cast<double>(*gain);
        if (changed && onInputMasterChanged) onInputMasterChanged(input_master_);
      }
      else {
        const bool changed =
            std::abs(master_return_ - static_cast<double>(*gain)) > 0.000001;
        master_return_ = static_cast<double>(*gain);
        if (changed && onMasterReturnChanged) onMasterReturnChanged(master_return_);
      }
    }
    closeHeaderLevelEditor();
  }

  void closeHeaderLevelEditor() {
    if (!header_level_editor_.isVisible())
      return;
    if (inline_editor_coordinator_)
      inline_editor_coordinator_->end(&header_level_editor_);
    closing_header_level_editor_ = true;
    header_level_editor_.setActive(false);
    header_level_editor_.setVisible(false);
    closing_header_level_editor_ = false;
    title_bar_.requestKeyboardFocus();
    title_bar_.redraw();
  }

  void updateHeaderSlider(float x) {
    const HeaderControlLayout controls = headerControlLayout();
    if (!controls.show_slider)
      return;
    const float normalized = std::clamp(
        (x - controls.slider_x) / controls.slider_width, 0.0f, 1.0f);
    if (title_ == "SEND") {
      input_master_ = static_cast<double>(
          GainForSliderPosition(normalized, kMaximumFaderDb));
      if (onInputMasterChanged) onInputMasterChanged(input_master_);
    } else if (title_ == "RECEIVE") {
      master_return_ = static_cast<double>(
          GainForSliderPosition(normalized, kMaximumFaderDb));
      if (onMasterReturnChanged) onMasterReturnChanged(master_return_);
    }
    title_bar_.redraw();
  }

  void resetHeaderSlider() {
    if (title_ == "SEND") {
      input_master_ = 1.0;
      if (onInputMasterChanged) onInputMasterChanged(input_master_);
    } else if (title_ == "RECEIVE") {
      master_return_ = 1.0;
      if (onMasterReturnChanged) onMasterReturnChanged(master_return_);
    }
    title_bar_.redraw();
  }

  bool rackChildrenAnimating() const { return disclosure_animating_; }

  bool rackChildrenCollapsed() const {
    if (send_group_strip_) return send_children_collapsed_;
    return std::all_of(remote_groups_.begin(), remote_groups_.end(),
                       [](const auto& group) { return group->header->collapsed(); });
  }

  void toggleRackChildren() {
    if (send_group_strip_) {
      send_group_strip_->onGroupDisclosure();
      return;
    }
    const bool collapse = !rackChildrenCollapsed();
    bulk_group_change_ = true;
    for (const auto& group : remote_groups_)
      if (group->header->collapsed() != collapse) group->header->toggleCollapsed();
    bulk_group_change_ = false;
    layoutRack();
    if (onRackExtentChanged) onRackExtentChanged();
  }

  void toggleRackSettings() {
    setRackSettingsOpen(!rackSettingsVisible());
  }

  void setRackSettingsOpen(bool open) {
    rack_settings_visible_ = open;
    for (const auto& row : rows_)
      row->setRackSettingsVisible(rack_settings_visible_);
    if (kNativeRack && rack_settings_visible_)
      scroll_.setYPosition(std::max(0.0f, scroll_.scrollableHeight() - scroll_.height()));
  }

  bool rackSettingsVisible() const {
    if (rows_.empty()) return rack_settings_visible_;
    return std::all_of(rows_.begin(), rows_.end(),
                       [](const auto& row) { return row->rackSettingsOpen(); });
  }
  std::function<void()> onSettingsTabToggled;

  void setLocalRackOrder(std::vector<int> order) { local_rack_order_ = std::move(order); }
  const std::vector<int>& localRackOrder() const { return local_rack_order_; }
  void setRemoteRackOrder(std::vector<std::uint64_t> participants,
                          std::vector<std::uint64_t> tracks) {
    participant_order_ = std::move(participants);
    remote_channel_order_ = std::move(tracks);
  }
  const auto& participantRackOrder() const { return participant_order_; }
  const auto& remoteTrackRackOrder() const { return remote_channel_order_; }
  std::function<void()> onRackOrderChanged;

  std::vector<ChannelStrip*> localRackRows() const {
    std::vector<ChannelStrip*> result;
    for (const auto& row : rows_) result.push_back(row.get());
    const auto rank = [this](const ChannelStrip* row) {
      return std::find(local_rack_order_.begin(), local_rack_order_.end(), row->routeIndex());
    };
    std::stable_sort(result.begin(), result.end(), [&](const auto* left, const auto* right) {
      return rank(left) < rank(right);
    });
    return result;
  }

  void addRow(std::unique_ptr<ChannelStrip> row) {
    row->setActiveOutputChannelCount(active_daw_outputs_);
    if (kNativeRack) {
      row->setRackSettingsVisible(rack_settings_visible_);
      row->onSettingsTabToggled = [this] {
        if (onSettingsTabToggled) onSettingsTabToggled();
      };
      if (send_group_strip_) {
        reorder_drag_.attach(*row, rack_, [](auto point) { return point.y < 50; },
            [this] {
              const auto ordered = localRackRows();
              return HorizontalRackDrag::Items(ordered.begin(), ordered.end());
            },
            [this](auto* source, auto* before) {
              auto ordered = localRackRows();
              if (!MoveRackItemBefore(ordered, [](auto* strip) { return strip; }, source, before))
                return;
              local_rack_order_.clear();
              for (const auto* strip : ordered) local_rack_order_.push_back(strip->routeIndex());
              layoutRack();
              if (onRackOrderChanged) onRackOrderChanged();
            }, {}, {}, [strip = row.get()] { return strip->rackDragCaption(); });
      }
    }
    row->setInlineEditorCoordinator(inline_editor_coordinator_);
    rows_.push_back(std::move(row));
    addChannelFrame(rows_.back().get());
  }

  std::size_t rowCount() const { return rows_.size(); }
  float contentHeight() const { return scroll_.scrollableHeight(); }
  float preferredRackWidth() const {
    const float content_width = rack_.contentWidth() + 26.0f;
    // Reserve room for the empty receive state. Once participants exist,
    // the visible strips determine the fitted width, including during disclosure.
    return !send_group_strip_ && remote_groups_.empty() ? 360.0f : content_width;
  }
  bool rowsHaveVisibleBounds() const {
    return std::all_of(rows_.begin(), rows_.end(), [](const auto& row) {
      return row->isVisible() && row->width() > 0.0f && row->height() >= 100.0f;
    });
  }

  void setAddSendAvailability(std::string_view reason) {
    if (reason == add_send_unavailable_) return;
    add_send_unavailable_ = reason;
    add_send_strip_.setCursorStyle(reason.empty() ? visage::MouseCursor::Pointing
                                                  : visage::MouseCursor::Arrow);
    add_send_strip_.redraw();
  }

  void setServerMaxLocalChannels(int value) {
    server_max_local_channels_ = std::max(0, value);
    title_bar_.redraw();
  }

  void showAddPopup(visage::PopupMenu menu) {
    if (send_group_strip_) {
      menu.show(&add_send_strip_, {8, add_send_strip_.height() / 2});
      return;
    }
    const auto controls = headerControlLayout();
    menu.show(&title_bar_, {controls.add_x, title_bar_.height()});
  }

  std::function<void(double)> onMasterReturnChanged;
  std::function<void()> onAddRequested;
  GroupControlStrip send_controls;
  std::function<void(int, const GroupControlStrip::Settings&)> onGroupChanged;
  std::function<void(double)> onInputMasterChanged;
  std::function<void(bool)> onMonitorMuteChanged;
  std::function<void(bool)> onSendGroupMonitorMuted;
  std::function<void(bool)> onSendGroupMonitorSolo;
  std::function<void(bool)> onCollapsedChanged;
  std::function<void()> onRackExtentChanged;
  bool collapsed() const { return collapsed_; }
  void setCollapsed(bool value) {
    collapsed_ = value;
    scroll_.setVisible(!collapsed_);
    title_bar_.setVisible(!kNativeRack);
    title_bar_.layout().setHeight(kNativeRack ? 0_px :
                                  title_ == "SEND" && !collapsed_ ? 70_px : 34_px);
    layout().setHeight(collapsed_ ? 56_px : visage::Dimension{});
    layout().setFlexGrow(collapsed_ ? 0.0f : 1.0f);
    if (parent()) parent()->computeLayout();
    redraw();
  }
  bool validateAllSendsButtons() {
    return send_group_strip_ && send_group_strip_->validateAllSendsButtons();
  }

  void updateRackSendGroup(const SessionUiState& state, float left, float right) {
    if (!send_group_strip_)
      return;
    RemoteChannelState view;
    using Buses = mrninjam::core::MonitorBusSettings;
    constexpr auto local_bit = std::uint32_t{1} << Buses::Local;
    view.receive_enabled = state.send_group.receive;
    view.audition_record = state.send_group.audition;
    view.monitor_muted = (state.monitor_buses.mute_mask & local_bit) != 0;
    view.monitor_solo = (state.monitor_buses.solo_mask & local_bit) != 0;
    view.mix_level = static_cast<float>(state.send_group.gain);
    view.pan = static_cast<float>(state.send_group.pan);
    view.monitor_level = static_cast<float>(state.local_monitor_master);
    view.monitor_pan = static_cast<float>(state.send_group.monitor_pan);
    view.activity_left = left;
    view.activity_right = right;
    view.monitor_activity_left = state.local_monitor_peaks[0];
    view.monitor_activity_right = state.local_monitor_peaks[1];
    view.participant_user_index = state.uses_live_backend ? 0 : -1;
    view.channel_count = 2;
    send_group_strip_->setRemoteState(view);
  }

  void setMasterReturn(double value, double activity = 0.0) {
    master_return_ = std::clamp(value, 0.0, kMaximumFaderGain);
    master_activity_.Push(static_cast<float>(activity));
    title_bar_.redraw();
  }
  void setInputMaster(double value, double activity_left = 0.0,
                      double activity_right = 0.0) {
    input_master_ = std::clamp(value, 0.0, kMaximumFaderGain);
    input_activity_left_.Push(static_cast<float>(activity_left));
    input_activity_right_.Push(static_cast<float>(activity_right));
    title_bar_.redraw();
  }
  void setHeaderMuted(bool value) {
    header_muted_ = value;
    title_bar_.redraw();
  }
  void setActiveDawOutputs(int count) {
    active_daw_outputs_ = std::clamp(count, 2, 16);
    for (auto& row : rows_) row->setActiveOutputChannelCount(active_daw_outputs_);
    title_bar_.redraw();
  }

  void setLocalRows(
      const std::vector<LocalInputState>& states,
      std::function<void(int, bool)> enabled_changed,
      std::function<void(int, int)> source_changed,
      std::function<void(int, int, int)> source_mapping_changed,
      std::function<void(int, const std::string&)> name_changed,
      std::function<void(int, double)> send_level_changed,
      std::function<void(int, double)> send_pan_changed,
      std::function<void(int, bool)> send_muted_changed,
      std::function<void(int, bool)> send_solo_changed,
      std::function<void(int)> send_clip_reset_requested,
      std::function<void(int, double)> monitor_level_changed,
      std::function<void(int, double)> pan_changed,
      std::function<void(int, bool)> muted_changed,
      std::function<void(int, bool)> solo_changed,
      std::function<void(int, bool)> audition_send_changed,
      std::function<void(int, int)> output_changed,
      std::function<void(int, int)> mode_changed,
      std::function<void(int, int)> bitrate_changed,
      std::function<void(int)> remove_requested) {
    if (!remote_groups_.empty())
      return;

    bool extent_changed = false;
    const auto has_state_for_route = [&states](int route_index) {
      return std::any_of(states.begin(), states.end(), [route_index](const LocalInputState& state) {
        return state.route_index == route_index;
      });
    };
    for (auto row = rows_.begin(); row != rows_.end();) {
      if (has_state_for_route((*row)->routeIndex())) {
        ++row;
        continue;
      }
      removeChannelFrame(row->get());
      row = rows_.erase(row);
      extent_changed = true;
    }

    // Removing the final row shrinks ScrollableFrame's internal flex
    // container to zero height. Seed its new content height before adding a
    // replacement, otherwise the new child exists but receives zero bounds.
    if (!kNativeRack && rows_.empty() && !states.empty())
      scroll_.setScrollableHeight(static_cast<float>(states.size()) * 188.0f,
                                  scroll_.height());

    for (std::size_t state_index = 0; state_index < states.size(); ++state_index) {
      const auto& state = states[state_index];
      const auto existing = std::find_if(rows_.begin(), rows_.end(), [&state](const auto& row) {
        return row->routeIndex() == state.route_index;
      });
      if (existing == rows_.end()) {
        addRow(std::make_unique<ChannelStrip>(state, static_cast<int>(state_index)));
        extent_changed = true;
      }
    }

    for (const auto& state : states) {
      const auto row = std::find_if(rows_.begin(), rows_.end(), [&state](const auto& candidate) {
        return candidate->routeIndex() == state.route_index;
      });
      if (row == rows_.end())
        continue;
      (*row)->onEnabledChanged = enabled_changed;
      (*row)->onSourceChanged = source_changed;
      (*row)->onSourceMappingChanged = source_mapping_changed;
      (*row)->onNameChanged = name_changed;
      (*row)->onPrimaryLevelChanged = send_level_changed;
      (*row)->onSendPanChanged = send_pan_changed;
      (*row)->onSendMutedChanged = send_muted_changed;
      (*row)->onSendSoloChanged = send_solo_changed;
      (*row)->onClipResetRequested = send_clip_reset_requested;
      (*row)->onMonitorLevelChanged = monitor_level_changed;
      (*row)->onPanChanged = pan_changed;
      (*row)->onMutedChanged = muted_changed;
      (*row)->onSoloChanged = solo_changed;
      (*row)->onAuditionSendChanged = audition_send_changed;
      (*row)->onOutputPairChanged = output_changed;
      (*row)->onChannelModeChanged = mode_changed;
      (*row)->onBitrateChanged = bitrate_changed;
      (*row)->onRemoveRequested = remove_requested;
      extent_changed |= (*row)->isVisible() != state.available;
      (*row)->setLocalState(state);
    }
    if (!kNativeRack) {
      scroll_.computeLayout();
      title_bar_.redraw();
      scroll_.redraw();
    } else if (extent_changed) {
      layoutRack();
      if (onRackExtentChanged) onRackExtentChanged();
    }
  }

  void addRemoteRow(RemoteChannelState state, int index) {
    ParticipantGroup* group = nullptr;
    const auto found = remote_groups_by_name_.find(state.participant);
    if (found == remote_groups_by_name_.end()) {
      auto next_group = std::make_unique<ParticipantGroup>();
      next_group->name = state.participant;
      next_group->header = std::make_unique<ParticipantHeader>(state.participant);
      next_group->header->setInlineEditorCoordinator(inline_editor_coordinator_);
      group = next_group.get();
      group->header->onCollapsedChanged = [this, group](bool collapsed) {
        for (ChannelStrip* row : group->rows) {
          if (!kNativeRack) {
            row->layout().setHeight(collapsed ? 0_px : 178_px);
            row->layout().setMarginBottom(collapsed ? 0_px : 10_px);
            row->setVisible(!collapsed);
          }
        }
        if (kNativeRack) {
          group->disclosure.setOpen(!collapsed);
          disclosure_animating_ = true;
          updateRackGroupDisclosure(*group);
          if (!bulk_group_change_) {
            layoutRack();
            if (onRackExtentChanged) onRackExtentChanged();
          }
        } else {
          scroll_.computeLayout();
          updateRemoteScrollableHeight();
          scroll_.computeLayout();
        }
        scroll_.redraw();
      };
      if (kNativeRack) {
        constexpr unsigned int colors[] = {0xffd49adc, 0xff72d9aa, 0xffedbc69,
                                            0xff87b6ef, 0xffee9c99, 0xffa3b6f6};
        group->accent = colors[remote_groups_.size() % std::size(colors)];
        RemoteChannelState group_state;
        group_state.channel = group->name;
        group_state.channel_count = 2;
        group->strip = std::make_unique<ChannelStrip>(std::move(group_state), index);
        group->strip->setRackParticipant(group->accent);
        group->frame.setIgnoresMouseEvents(true, false);
        group->frame.onDraw() += [group](visage::Canvas& canvas) {
          const float width = group->frame.width();
          const float height = group->frame.height();
          canvas.setColor(BlendColor(kPanel, group->accent, 0.12f));
          canvas.roundedRectangle(0, 0, width, height, 10);
          canvas.setColor(BlendColor(kBorder, group->accent, 0.67f));
          canvas.roundedRectangleBorder(0.5f, 0.5f, width - 1, height - 1, 10, 1);
        };
        addChannelFrame(&group->frame);
        group->strip->setInlineEditorCoordinator(inline_editor_coordinator_);
        group->strip->onGroupDisclosure = [group] { group->header->toggleCollapsed(); };
        reorder_drag_.attach(*group->strip, rack_,
            [](auto point) { return point.y < 50 && point.x < 105; },
            [this] {
              HorizontalRackDrag::Items items;
              for (const auto& entry : remote_groups_) items.push_back(entry->strip.get());
              return items;
            },
            [this](auto* source, auto* before) {
              if (!MoveRackItemBefore(remote_groups_, [](const auto& entry) {
                    return entry->strip.get();
                  }, source, before)) return;
              participant_order_.clear();
              for (const auto& entry : remote_groups_)
                participant_order_.push_back(RemoteRackOrderKey(entry->name));
              layoutRack();
              if (onRackOrderChanged) onRackOrderChanged();
            }, {}, [this](const auto* handle) {
              for (const auto& entry : remote_groups_)
                if (entry->strip.get() == handle) {
                  HorizontalRackDrag::Items frames(entry->rows.begin(), entry->rows.end());
                  frames.push_back(&entry->frame);
                  return frames;
                }
              return HorizontalRackDrag::Items{};
            }, [group] { return group->name; }, group->accent);
        addChannelFrame(group->strip.get());
      } else {
        addChannelFrame(next_group->header.get());
      }
      remote_groups_by_name_[state.participant] = group;
      remote_groups_.push_back(std::move(next_group));
    }
    else {
      group = found->second;
    }

    const auto alias_key = state.participant + "\x1f" + state.channel;
    auto row = std::make_unique<ChannelStrip>(std::move(state), index);
    if (kNativeRack) {
      if (const auto alias = remote_aliases_.find(alias_key); alias != remote_aliases_.end())
        row->setRackTrackName(alias->second);
      row->onNameChanged = [this, alias_key](int, const std::string& name) {
        if (name.empty()) remote_aliases_.erase(alias_key);
        else remote_aliases_[alias_key] = name;
      };
    }
    group->rows.push_back(row.get());
    if (kNativeRack) {
      row->setRackParticipant(group->accent);
      reorder_drag_.attach(*row, rack_, [](auto point) { return point.y < 50; },
          [group] { return HorizontalRackDrag::Items(group->rows.begin(), group->rows.end()); },
          [this, group](auto* source, auto* before) {
            if (!MoveRackItemBefore(group->rows, [](auto* strip) { return strip; }, source, before))
              return;
            remote_channel_order_.clear();
            for (const auto& participant : remote_groups_)
              for (const auto* strip : participant->rows)
                remote_channel_order_.push_back(RemoteRackOrderKey(participant->name,
                                                                  strip->rackOrderName()));
            layoutRack();
            if (onRackOrderChanged) onRackOrderChanged();
          }, {}, {}, [strip = row.get()] { return strip->rackDragCaption(); });
      updateRackGroupDisclosure(*group);
    }
    group->header->setChannelCount(static_cast<int>(group->rows.size()));
    addRow(std::move(row));
  }

  void setRemoteRows(const std::vector<RemoteChannelState>& states,
                     std::function<void(int, bool)> subscribed_changed,
                     std::function<void(int, bool)> participant_muted_changed,
                     std::function<void(int, bool)> participant_solo_changed,
                     std::function<void(int, double)> participant_level_changed,
                     std::function<void(int, bool)> muted_changed,
                     std::function<void(int, bool)> solo_changed,
                     std::function<void(int, double)> level_changed,
                     std::function<void(int, double)> pan_changed,
                     std::function<void(int, bool)> monitor_muted_changed,
                     std::function<void(int, bool)> monitor_solo_changed,
                     std::function<void(int, double)> monitor_level_changed,
                     std::function<void(int, double)> monitor_pan_changed,
                     std::function<void(int, bool)> audition_record_changed,
                     std::function<void(int, int)> output_changed) {
    std::vector<std::string> signature;
    signature.reserve(states.size());
    for (const auto& state : states)
      signature.push_back(state.participant + "\x1f" + state.channel);
    if (signature != remote_signature_) {
      for (const auto& row : rows_)
        removeChannelFrame(row.get());
      for (const auto& group : remote_groups_) {
        if (kNativeRack) {
          removeChannelFrame(group->strip.get());
          removeChannelFrame(&group->frame);
        } else {
          removeChannelFrame(group->header.get());
        }
      }
      rows_.clear();
      remote_groups_.clear();
      remote_groups_by_name_.clear();
      remote_signature_ = std::move(signature);

      // A structural remote update removes every scrolled child. Visage can
      // consequently shrink the internal flex container to zero before the
      // replacement controls are laid out, leaving the new rows invisible
      // until an external resize or participant collapse forces another
      // layout pass. Seed the complete rebuilt height first, including one
      // header per participant and the margin beneath each element.
      std::vector<std::string> participants;
      participants.reserve(states.size());
      for (const auto& state : states) {
        if (std::find(participants.begin(), participants.end(), state.participant) ==
            participants.end())
          participants.push_back(state.participant);
      }
      if (!kNativeRack && !states.empty()) {
        const float content_height = static_cast<float>(states.size()) * 188.0f +
                                     static_cast<float>(participants.size()) * 122.0f;
        scroll_.setScrollableHeight(content_height + 10, scroll_.height());
      }
      for (std::size_t index = 0; index < states.size(); ++index)
        addRemoteRow(states[index], static_cast<int>(index));
      if (kNativeRack) {
        const auto rank = [](const auto& order, const auto& name) {
          return std::find(order.begin(), order.end(), name);
        };
        std::stable_sort(remote_groups_.begin(), remote_groups_.end(), [&](const auto& left, const auto& right) {
          return rank(participant_order_, RemoteRackOrderKey(left->name)) <
                 rank(participant_order_, RemoteRackOrderKey(right->name));
        });
        for (auto& group : remote_groups_) {
          std::stable_sort(group->rows.begin(), group->rows.end(), [&](const auto* left, const auto* right) {
            return rank(remote_channel_order_, RemoteRackOrderKey(group->name, left->rackOrderName())) <
                   rank(remote_channel_order_, RemoteRackOrderKey(group->name, right->rackOrderName()));
          });
        }
        layoutRack();
        if (onRackExtentChanged) onRackExtentChanged();
      } else {
        scroll_.computeLayout();
      }
    }
    for (std::size_t index = 0; index < states.size() && index < rows_.size(); ++index) {
      rows_[index]->onEnabledChanged = subscribed_changed;
      rows_[index]->onPrimaryLevelChanged = level_changed;
      rows_[index]->onSendPanChanged = pan_changed;
      rows_[index]->onMutedChanged = monitor_muted_changed;
      rows_[index]->onSoloChanged = monitor_solo_changed;
      rows_[index]->onMonitorLevelChanged = monitor_level_changed;
      rows_[index]->onPanChanged = monitor_pan_changed;
      rows_[index]->onAuditionSendChanged = audition_record_changed;
      rows_[index]->onOutputPairChanged = output_changed;
      rows_[index]->onSendMutedChanged = muted_changed;
      rows_[index]->onSendSoloChanged = solo_changed;
      rows_[index]->setRemoteState(states[index]);
    }
    for (const auto& group : remote_groups_) {
      float activity = 0.0f;
      auto& controls = group->header->group_controls;
      float peak_left = 0.0f;
      float peak_right = 0.0f;
      float monitor_peak_left = 0.0f;
      float monitor_peak_right = 0.0f;
      const RemoteChannelState* group_state = nullptr;
      for (const auto& state : states) {
        if (state.participant == group->name) {
          activity = std::max(
              activity,
              std::max(state.monitor_activity_left,
                       state.monitor_activity_right));
          controls.settings = state.participant_group;
          group_state = &state;
          monitor_peak_left = std::max(monitor_peak_left, state.monitor_activity_left);
          monitor_peak_right = std::max(monitor_peak_right, state.monitor_activity_right);
          peak_left = std::max(peak_left, state.activity_left);
          peak_right = std::max(peak_right, state.activity_right);
          controls.changed = [this, index = state.participant_user_index](const auto& settings) {
            if (onGroupChanged) onGroupChanged(index, settings);
          };
          group->header->setUserState(state.participant_user_index,
                                      state.participant_muted,
                                      state.participant_solo,
                                      static_cast<double>(state.participant_level));
        }
      }
      controls.pushPeaks(peak_left, peak_right);
      group->header->onMutedChanged = participant_muted_changed;
      group->header->onSoloChanged = participant_solo_changed;
      group->header->onLevelChanged = participant_level_changed;
      group->header->setMonitorControlLayout(participantMonitorControlLayout());
      group->header->setActivity(activity);
      if (kNativeRack && group_state)
        updateRackGroupControls(*group, *group_state, peak_left, peak_right,
                                monitor_peak_left, monitor_peak_right);
    }
    title_bar_.redraw();
    scroll_.redraw();
  }

  const visage::Frame& guideAddSend() const { return add_send_strip_; }

  void revealGuideChannel(const visage::Frame& frame) {
    rack_.setOffset(frame.x());
    scroll_.setYPosition(std::max(0.0f, scroll_.scrollableHeight() - scroll_.height()));
    for (const auto& row : rows_) {
      if (row.get() == &frame) {
        row->revealSettingsInput();
        break;
      }
    }
  }

  const std::vector<std::unique_ptr<ChannelStrip>>& rows() const { return rows_; }
  int rowMeterChannelCount(const std::size_t index) const {
    return index < rows_.size() ? rows_[index]->meterChannelCount() : 0;
  }

  std::vector<std::string> validateParticipantInteractions() {
    std::vector<std::string> errors;
    if (remote_groups_.empty())
      return errors;
    ParticipantGroup* group = remote_groups_.front().get();
    visage::MouseEvent event;
    event.button_id = visage::kMouseButtonLeft;
    event.button_state = visage::kMouseButtonLeft;
    event.position = { 12.0f, 12.0f };
    const float expanded_content_height = scroll_.scrollableHeight();
    const float expanded_content_width = rack_.contentWidth();
    scroll_.setYPosition(std::max(0.0f, expanded_content_height - scroll_.height()));
    group->header->mouseDown(event);
    if (kNativeRack) {
      group->disclosure.start -= kPanelAnimationDuration / 2;
      layoutRack();
      if (!group->rows.empty() &&
          (rack_.contentWidth() >= expanded_content_width ||
           group->frame.width() <= remoteGroupWidth(0)))
        errors.emplace_back("participant collapse did not pass through an intermediate width");
      group->disclosure.start -= kPanelAnimationDuration;
      layoutRack();
    }
    if (!group->header->collapsed())
      errors.emplace_back("remote participant header did not collapse");
    for (const ChannelStrip* row : group->rows) {
      if (row->isVisible())
        errors.emplace_back(row->name() + " remains visible after participant collapse");
    }
    if (kNativeRack && remote_groups_.size() == 1 &&
        std::abs(preferredRackWidth() - (remoteGroupWidth(0) + 26.0f)) > 1.0f)
      errors.emplace_back("receive panel did not fit a single collapsed participant");
    // Remote state is refreshed continuously while connected. A refresh must
    // not restore the normal row height while the participant remains
    // collapsed, otherwise the invisible rows reopen a large layout gap on
    // the next redraw, resize, or scroll event.
    for (ChannelStrip* row : group->rows)
      row->setRemoteState(RemoteChannelState{});
    scroll_.computeLayout();
    updateRemoteScrollableHeight();
    scroll_.computeLayout();
    for (const ChannelStrip* row : group->rows) {
      if (row->height() > 1.0f)
        errors.emplace_back(row->name() +
                            " restored hidden spacing after remote state refresh");
    }
    if (!kNativeRack && !group->rows.empty() &&
        scroll_.scrollableHeight() >= expanded_content_height - 100.0f)
      errors.emplace_back("collapsed participant rows did not release their scroll spacing");
    const float collapsed_max_scroll =
        std::max(0.0f, scroll_.scrollableHeight() - scroll_.height());
    if (scroll_.yPosition() > collapsed_max_scroll + 1.0f)
      errors.emplace_back("participant collapse did not clamp the receive scroll position");
    if (remote_groups_.size() > 1) {
      const auto& next = *remote_groups_[1];
      const float expected = kNativeRack ? group->frame.right() + kRackGap
                                         : group->header->bottom() + 6.0f;
      const float actual = kNativeRack ? next.frame.x() : next.header->y();
      if (std::fabs(actual - expected) > 1.0f)
        errors.emplace_back("collapsed participant left stale spacing before the next participant");
    }
    if (kNativeRack && rack_.offset() > rack_.maximumOffset())
      errors.emplace_back("participant collapse did not clamp horizontal scrolling");
    group->header->mouseDown(event);
    if (kNativeRack) {
      group->disclosure.start -= kPanelAnimationDuration;
      layoutRack();
    }
    if (group->header->collapsed())
      errors.emplace_back("remote participant header did not expand");
    for (const ChannelStrip* row : group->rows) {
      if (!row->isVisible())
        errors.emplace_back(row->name() + " remains hidden after participant expansion");
    }
    if (kNativeRack && group->strip->height() > 100) {
      const float expected_right = group->rows.empty() ? group->strip->right()
                                                      : group->rows.back()->right();
      if (group->frame.right() != expected_right + kRemoteGroupSideInset)
        errors.emplace_back("participant frame does not enclose its tracks");
      if (remote_groups_.size() > 1) {
        event.window_position = group->strip->positionInWindow() + event.position * group->strip->windowScale();
        group->strip->processMouseDown(event);
        event.window_position.x += 20;
        group->strip->processMouseDrag(event);
        if (group->frame.region()->isVisible())
          errors.emplace_back("participant frame was left behind in the drag preview");
        reorder_drag_.cancel();
        if (!group->frame.region()->isVisible())
          errors.emplace_back("participant frame did not return after drag cancellation");
      }
    }
    const float expanded_extent = kNativeRack ? expanded_content_width : expanded_content_height;
    const float restored_extent = kNativeRack ? rack_.contentWidth() : scroll_.scrollableHeight();
    if (std::fabs(restored_extent - expanded_extent) > 1.0f)
      errors.emplace_back("expanded participant rows did not restore their scroll spacing");
    return errors;
  }

  void draw(visage::Canvas& canvas) override {
    if (kNativeRack) return;  // RackSection supplies the enclosing frame.
    const auto participant_controls = participantMonitorControlLayout();
    for (auto& group : remote_groups_)
      group->header->setMonitorControlLayout(participant_controls);
    const unsigned int accent = title_ == "SEND" ? kAmber : kCyan;
    canvas.setColor(collapsed_ ? BlendColor(kPanel, accent, 0.07f) : kPanel);
    canvas.roundedRectangle(0.0f, 0.0f, width(), height(), 16.0f);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1.0f, height() - 1.0f,
                                  16.0f, 1.0f);
  }

  void timerCallback() override {
    const auto now = std::chrono::steady_clock::now();
    const float elapsed_seconds =
        std::chrono::duration<float>(now - last_meter_advance_).count();
    last_meter_advance_ = now;
    if (disclosure_animating_) {
      layoutRack();
      if (onRackExtentChanged) onRackExtentChanged();
    }
    for (auto& row : rows_)
      row->advanceMeterAnimation(elapsed_seconds);
    if (send_group_strip_) send_group_strip_->advanceMeterAnimation(elapsed_seconds);
    const auto participant_controls = participantMonitorControlLayout();
    for (auto& group : remote_groups_) {
      if (group->strip) group->strip->advanceMeterAnimation(elapsed_seconds);
      group->header->setMonitorControlLayout(participant_controls);
      group->header->group_controls.advanceMeters(elapsed_seconds);
      group->header->advanceMeterAnimation(elapsed_seconds);
    }
    send_controls.advanceMeters(elapsed_seconds);
    master_activity_.Advance(elapsed_seconds);
    input_activity_left_.Advance(elapsed_seconds);
    input_activity_right_.Advance(elapsed_seconds);
    title_bar_.redraw();
  }

private:
  void configureRackSendGroup() {
    RemoteChannelState state;
    state.channel = "ALL SENDS";
    send_group_strip_ = std::make_unique<ChannelStrip>(std::move(state), 0);
    auto& strip = *send_group_strip_;
    strip.setRackParticipant(0xffa8a8f6);
    strip.setRackGroup("Group · all local sends", false, true);
    strip.onGroupDisclosure = [this] {
      send_children_collapsed_ = !send_children_collapsed_;
      send_disclosure_.setOpen(!send_children_collapsed_);
      disclosure_animating_ = true;
      send_group_strip_->setRackGroup("Group · all local sends", send_children_collapsed_, true);
      layoutRack();
      if (onRackExtentChanged) onRackExtentChanged();
    };
    const auto change = [this](auto member) {
      return [this, member](int, auto value) {
        send_controls.settings.*member = value;
        if (send_controls.changed) send_controls.changed(send_controls.settings);
      };
    };
    using Settings = mrninjam::core::MixerGroupSettings;
    strip.onPrimaryLevelChanged = change(&Settings::gain);
    strip.onSendPanChanged = change(&Settings::pan);
    strip.onPanChanged = change(&Settings::monitor_pan);
    strip.onEnabledChanged = change(&Settings::receive);
    strip.onAuditionSendChanged = change(&Settings::audition);
    strip.onMutedChanged = [this](int, bool value) {
      if (onSendGroupMonitorMuted) onSendGroupMonitorMuted(value);
    };
    strip.onSoloChanged = [this](int, bool value) {
      if (onSendGroupMonitorSolo) onSendGroupMonitorSolo(value);
    };
    strip.onMonitorLevelChanged = [this](int, double value) {
      if (onInputMasterChanged) onInputMasterChanged(value);
    };
    addChannelFrame(&strip);
    addChannelFrame(&add_send_strip_);
    TrackSurfaceHover(add_send_strip_, add_send_hovered_);
    add_send_strip_.onDraw() = [this](visage::Canvas& canvas) {
      const auto width = add_send_strip_.width();
      const auto height = add_send_strip_.height();
      const bool enabled = add_send_unavailable_.empty();
      const bool highlighted = enabled && add_send_hovered_;
      canvas.setColor(highlighted ? BlendColor(kPanelRaised, kText, 0.09f) : kPanelRaised);
      canvas.roundedRectangle(0, 0, width, height, 8);
      canvas.setColor(highlighted ? kAmber : kBorder);
      canvas.roundedRectangleBorder(0.5f, 0.5f, width - 1, height - 1, 8, 1);
      DrawText(canvas, "+", 26, enabled ? kAmber : kTextMuted,
               0, height / 2 - 29, width, 28, visage::Font::kCenter);
      const auto label = enabled ? std::string_view("ADD SEND") : std::string_view(add_send_unavailable_);
      const auto separator = label.rfind(' ');
      DrawText(canvas, std::string(label.substr(0, separator)), 9, enabled ? kText : kTextMuted,
               3, height / 2 + 5, width - 6, 14, visage::Font::kCenter);
      DrawText(canvas, std::string(label.substr(separator + 1)), 9, enabled ? kText : kTextMuted,
               3, height / 2 + 19, width - 6, 14, visage::Font::kCenter);
    };
    add_send_strip_.onMouseDown() += [this](const visage::MouseEvent& event) {
      if (event.isLeftButton() && add_send_unavailable_.empty() && onAddRequested)
        onAddRequested();
    };
    add_send_strip_.setCursorStyle(visage::MouseCursor::Pointing);
  }

  void addChannelFrame(visage::Frame* frame) {
    if (kNativeRack) rack_.addStrip(frame);
    else scroll_.addScrolledChild(frame);
  }

  void removeChannelFrame(visage::Frame* frame) {
    if (kNativeRack) {
      reorder_drag_.cancelIf(frame);
      rack_.removeStrip(frame);
    } else {
      scroll_.removeScrolledChild(frame);
    }
  }

  void layoutRack() {
    const bool remote = title_ == "RECEIVE";
    const auto presentation = RackMonitorPresentation::forHeight(height(), rack_monitor_mode_);
    rack_monitor_mode_ = presentation.mode;
    constexpr float vertical_gutter = 5;
    const float group_padding = remote ? 2 * kRemoteGroupVerticalInset : 0;
    const float content_height = std::max(kRackStripMinHeight + group_padding,
                                          scroll_.height() - 2 * vertical_gutter);
    for (const auto& row : rows_)
      row->setSettingsViewportHeight(scroll_.height());
    const float rack_height = content_height + 2 * vertical_gutter;
    rack_.layout().setHeight(visage::Dimension(rack_height));
    scroll_.setScrollableHeight(rack_height, scroll_.height());
    scroll_.computeLayout();

    const auto now = RackTime::now();
    disclosure_animating_ = send_disclosure_.active(now);
    const auto place_revealed_strip = [](visage::Frame& strip, float x, float y, float width,
                                         float height, float edge, bool open) {
      const float visible = std::clamp(edge - x, 0.0f, width);
      strip.setBounds(x, y, visible, visible > 0 ? height : 0.0f);
      strip.setIgnoresMouseEvents(!open || visible < width, open && visible >= width);
    };
    float x = 0.0f;
    if (remote) {
      const float strip_height = content_height - 2 * kRemoteGroupVerticalInset;
      const float strip_top = vertical_gutter + kRemoteGroupVerticalInset;
      for (const auto& group : remote_groups_) {
        const bool collapsed = group->header->collapsed();
        disclosure_animating_ |= group->disclosure.active(now);
        const float group_width = std::lerp(remoteGroupWidth(0), remoteGroupWidth(group->rows.size()),
                                            group->disclosure.value(now));
        group->frame.setBounds(x, vertical_gutter, group_width, content_height);
        float strip_x = x + kRemoteGroupSideInset;
        group->strip->setBounds(strip_x, strip_top, kRackStripWidth, strip_height);
        group->strip->setRackMonitorPresentation(presentation);
        for (ChannelStrip* row : group->rows) {
          strip_x += kRackStripWidth + kRackGap;
          place_revealed_strip(*row, strip_x, strip_top, kRackStripWidth, strip_height,
                               x + group_width - kRemoteGroupSideInset, !collapsed);
          if (row->isVisible() != (row->width() > 0)) row->setVisible(row->width() > 0);
          row->setRackMonitorPresentation(presentation);
        }
        x += group_width + kRackGap;
      }
    } else if (send_group_strip_) {
      send_group_strip_->setBounds(x, vertical_gutter, kRackStripWidth, content_height);
      send_group_strip_->setRackMonitorPresentation(presentation);
      x += kRackStripWidth + kRackGap;
      constexpr float add_width = 75.0f;
      const auto rows = localRackRows();
      const auto visible_rows = std::count_if(rows.begin(), rows.end(),
                                              [](auto* row) { return row->isVisible(); });
      const float edge = std::lerp(kRackStripWidth,
                                   x + visible_rows * (kRackStripWidth + kRackGap) + add_width,
                                   send_disclosure_.value(now));
      for (auto* row : rows) {
        if (!row->isVisible()) continue;
        place_revealed_strip(*row, x, vertical_gutter, kRackStripWidth, content_height, edge,
                             !send_children_collapsed_);
        row->setRackMonitorPresentation(presentation);
        x += kRackStripWidth + kRackGap;
      }
      place_revealed_strip(add_send_strip_, x, vertical_gutter, add_width, content_height, edge,
                           !send_children_collapsed_);
      add_send_strip_.setVisible(add_send_strip_.width() > 0);
      x = edge + kRackGap;
    }
    rack_.setContentWidth(std::max(0.0f, x - kRackGap));
  }

  void updateRemoteScrollableHeight() {
    if (kNativeRack) {
      layoutRack();
      return;
    }
    float content_height = static_cast<float>(remote_groups_.size()) * 122.0f;
    for (const auto& group : remote_groups_) {
      if (!group->header->collapsed())
        content_height += static_cast<float>(group->rows.size()) * 188.0f;
    }
    scroll_.setScrollableHeight(content_height, scroll_.height());
  }

  static constexpr float kRemoteGroupSideInset = 6;
  static constexpr float kRemoteGroupVerticalInset = 3;

  static float remoteGroupWidth(std::size_t track_count) {
    return kRackStripWidth + 2 * kRemoteGroupSideInset +
           static_cast<float>(track_count) * (kRackStripWidth + kRackGap);
  }

  struct ParticipantGroup {
    visage::Frame frame{"remote-participant-frame"};
    std::string name;
    std::unique_ptr<ParticipantHeader> header;
    std::unique_ptr<ChannelStrip> strip;
    unsigned int accent = 0;
    RackDisclosure disclosure;
    std::vector<ChannelStrip*> rows;
  };

  void updateRackGroupDisclosure(ParticipantGroup& group) {
    group.strip->setRackGroup(std::to_string(group.rows.size()) +
                              (group.rows.size() == 1 ? " track · GROUP" : " tracks · GROUP"),
                              group.header->collapsed());
  }

  void updateRackGroupControls(ParticipantGroup& group, const RemoteChannelState& state,
                               float left, float right, float monitor_left, float monitor_right) {
    const auto& settings = state.participant_group;
    RemoteChannelState view;
    view.receive_enabled = settings.receive;
    view.mix_level = static_cast<float>(settings.gain);
    view.pan = static_cast<float>(settings.pan);
    view.muted = settings.muted;
    view.solo = settings.solo;
    view.monitor_level = state.participant_level;
    view.monitor_pan = static_cast<float>(settings.monitor_pan);
    view.monitor_muted = state.participant_muted;
    view.monitor_solo = state.participant_solo;
    view.audition_record = settings.audition;
    view.channel_count = 2;
    view.participant_user_index = state.participant_user_index;
    view.activity_left = left;
    view.activity_right = right;
    view.monitor_activity_left = monitor_left;
    view.monitor_activity_right = monitor_right;
    auto& strip = *group.strip;
    strip.setRemoteState(view);
    const auto change = [&group](auto member) {
      return [&group, member](int, auto value) {
        auto& controls = group.header->group_controls;
        controls.settings.*member = value;
        if (controls.changed) controls.changed(controls.settings);
      };
    };
    using Settings = mrninjam::core::MixerGroupSettings;
    strip.onEnabledChanged = change(&Settings::receive);
    strip.onPrimaryLevelChanged = change(&Settings::gain);
    strip.onSendPanChanged = change(&Settings::pan);
    strip.onSendMutedChanged = change(&Settings::muted);
    strip.onSendSoloChanged = change(&Settings::solo);
    strip.onPanChanged = change(&Settings::monitor_pan);
    strip.onAuditionSendChanged = change(&Settings::audition);
    const auto user = state.participant_user_index;
    strip.onMonitorLevelChanged = [&group, user](int, double value) {
      if (user >= 0 && group.header->onLevelChanged) group.header->onLevelChanged(user, value);
    };
    strip.onMutedChanged = [&group, user](int, bool value) {
      if (user >= 0 && group.header->onMutedChanged) group.header->onMutedChanged(user, value);
    };
    strip.onSoloChanged = [&group, user](int, bool value) {
      if (user >= 0 && group.header->onSoloChanged) group.header->onSoloChanged(user, value);
    };
  }

  std::string title_;
  visage::Frame title_bar_;
  visage::TextEditor header_level_editor_{"header-level-value"};
  RackVerticalScroll scroll_;
  RackViewport rack_;
  HorizontalRackDrag reorder_drag_;
  std::vector<int> local_rack_order_;
  std::vector<std::uint64_t> participant_order_;
  std::vector<std::uint64_t> remote_channel_order_;
  std::unique_ptr<ChannelStrip> send_group_strip_;
  std::string add_send_unavailable_;
  bool add_send_hovered_ = false;
  visage::Frame add_send_strip_{"add-send"};
  RackDisclosure send_disclosure_;
  bool disclosure_animating_ = false;
  bool send_children_collapsed_ = false;
  bool bulk_group_change_ = false;
  bool rack_settings_visible_ = false;
  RackMonitorMode rack_monitor_mode_ = RackMonitorMode::Slider;
  std::vector<std::unique_ptr<ChannelStrip>> rows_;
  std::vector<std::unique_ptr<ParticipantGroup>> remote_groups_;
  std::unordered_map<std::string, ParticipantGroup*> remote_groups_by_name_;
  std::vector<std::string> remote_signature_;
  std::unordered_map<std::string, std::string> remote_aliases_;
  double master_return_ = 1.0;
  PeakMeterBallistics master_activity_;
  double input_master_ = 1.0;
  PeakMeterBallistics input_activity_left_;
  PeakMeterBallistics input_activity_right_;
  int server_max_local_channels_ = 8;
  int active_daw_outputs_ = 4;
  bool collapsed_ = false;
  bool header_muted_ = false;
  bool header_slider_drag_active_ = false;
  bool closing_header_level_editor_ = false;
  InlineEditorCoordinator* inline_editor_coordinator_ = nullptr;
  std::chrono::steady_clock::time_point last_meter_advance_ =
      std::chrono::steady_clock::now();
};

class SessionPanel : public visage::Frame, public visage::EventTimer, public ControlHelp {
public:
  const visage::Frame& guideHost() const { return host_editor_; }

  explicit SessionPanel(std::string name = "session-panel") : Frame(std::move(name)) {
    layout().setFlexGrow(1.0f);
    configureEditor(bpm_editor_, "120.0", true);
    configureEditor(bpi_editor_, "8", true);
    configureEditor(host_editor_, "Server host", false);
    configureEditor(user_editor_, "anonymous", false);
    configureEditor(password_editor_, "Password", false);
    password_editor_.setPassword();
    addChild(bpm_editor_);
    addChild(bpi_editor_);
    addChild(host_editor_);
    addChild(user_editor_);
    addChild(password_editor_);
    metronome_level_editor_.setFont(Font(9.0f));
    metronome_level_editor_.setJustification(kNativeRack ? visage::Font::kLeft : visage::Font::kRight);
    metronome_level_editor_.setMargin(2.0f, 1.0f);
    metronome_level_editor_.setMultiLine(false);
    metronome_level_editor_.setSelectOnFocus(true);
    metronome_level_editor_.setVisible(false);
    metronome_level_editor_.setActive(false);
    metronome_level_editor_.onEnterKey() += [this] {
      commitMetronomeLevelEditor();
    };
    metronome_level_editor_.onEscapeKey() += [this] {
      closeMetronomeLevelEditor();
    };
    metronome_level_editor_.onFocusChange() += [this](bool focused, bool) {
      if (!focused && metronome_level_editor_.isVisible() &&
          !closing_metronome_level_editor_)
        commitMetronomeLevelEditor();
    };
    addChild(metronome_level_editor_);
    host_editor_.onEnterKey() += [this] { requestConnectFromKeyboard(); };
    user_editor_.onEnterKey() += [this] { requestConnectFromKeyboard(); };
    password_editor_.onEnterKey() += [this] { requestConnectFromKeyboard(); };
    startTimer(60);
  }

  void setInlineEditorCoordinator(InlineEditorCoordinator* coordinator) {
    inline_editor_coordinator_ = coordinator;
  }

  std::function<void()> onConnectRequested;
  std::function<void()> onDisconnectRequested;
  std::function<void(const ConnectionUiDraft&)> onSaveRequested;
  std::function<void()> onReloadRequested;
  std::function<void(bool)> onDiagnosticLoggingChanged;
  std::function<void()> onOpenDiagnosticLogsRequested;
  std::function<void(double)> onMetronomeLevelChanged;
  std::function<bool(double, int)> onTimingVoteRequested;
  std::function<void(int)> onTransmitModeChanged;
  std::function<void(int)> onTransmitBitrateChanged;

  void setDrawChrome(bool draw_chrome) {
    draw_chrome_ = draw_chrome;
    redraw();
  }

  void setState(const SessionUiState& state) {
    const bool first_live_state = !state_.uses_live_backend && state.uses_live_backend;
    const bool connected = state.timing_vote_enabled;
    const bool became_connected = connected && !was_connected_;
    state_ = state;
    if (!connected)
      timing_synced_for_connection_ = false;
    if (!timing_initialized_ || state.replace_form_fields ||
        (connected && state.timing_proposal_synced &&
         !timing_synced_for_connection_)) {
      const bool use_synced_proposal = connected && state.timing_proposal_synced;
      const double bpm = state.target_bpm;
      const int bpi = state.target_bpi;
      std::ostringstream text;
      text << std::fixed << std::setprecision(1) << bpm;
      bpm_editor_.setText(text.str());
      bpi_editor_.setText(std::to_string(bpi));
      timing_initialized_ = true;
      if (use_synced_proposal)
        timing_synced_for_connection_ = true;
    }
    if (!connection_editors_initialized_ || first_live_state || state.replace_form_fields) {
      host_editor_.setText(state.host);
      user_editor_.setText(state.user.empty() ? "anonymous" : state.user);
      password_editor_.setText(state.password);
      connection_editors_initialized_ = true;
    }
    if (became_connected)
      connection_expanded_ = false;
    else if (!connected && was_connected_)
      connection_expanded_ = true;
    was_connected_ = connected;
    const bool fields_enabled = state.connect_enabled || connected;
    host_editor_.setActive(fields_enabled);
    user_editor_.setActive(fields_enabled);
    password_editor_.setActive(fields_enabled);
    bpm_editor_.setActive(state.timing_vote_enabled);
    bpi_editor_.setActive(state.timing_vote_enabled);
    updateConnectionEditorVisibility();
    redraw();
  }

  void selectServer(const std::string& address) {
    if (host_editor_.text().toUtf8() != address) {
      host_editor_.setText(address);
      password_editor_.setText("");
    }
    host_editor_.requestKeyboardFocus();
  }

  ConnectionUiDraft draft() const {
    return {
        .host = host_editor_.text().toUtf8(),
        .user = user_editor_.text().toUtf8(),
        .password = password_editor_.text().toUtf8(),
    };
  }

  void resized() override {
    if (kNativeRack) {
      const float field_width = width() - 48;
      host_editor_.setBounds(24, 54, field_width, 28);
      user_editor_.setBounds(24, 102, field_width, 28);
      password_editor_.setBounds(24, 150, field_width, 28);
      bpm_editor_.setVisible(false);
      bpi_editor_.setVisible(false);
      updateConnectionEditorVisibility();
      return;
    }
    const float field_width = width() < 260.0f ? 52.0f
                                               : std::max(62.0f, (width() - 54.0f) * 0.36f);
    bpm_editor_.setBounds(18.0f, 136.0f, field_width, 34.0f);
    bpi_editor_.setBounds(24.0f + field_width, 136.0f, field_width, 34.0f);
    const float connection_width = std::max(90.0f, width() - 36.0f);
    host_editor_.setBounds(18.0f, 340.0f, connection_width, 30.0f);
    user_editor_.setBounds(18.0f, 382.0f, connection_width, 30.0f);
    password_editor_.setBounds(18.0f, 424.0f, connection_width, 30.0f);
    positionMetronomeLevelEditor();
    updateConnectionEditorVisibility();
  }

  std::vector<std::string> validateMetronomeHitTesting() {
    std::vector<std::string> errors;
    const SessionUiState original_state = state_;
    auto original_callback = std::move(onMetronomeLevelChanged);
    int change_count = 0;
    onMetronomeLevelChanged = [&change_count](double) { ++change_count; };

    visage::MouseEvent event;
    event.button_id = visage::kMouseButtonLeft;
    event.button_state = visage::kMouseButtonLeft;
    for (const float unrelated_y : {220.0f, 380.0f}) {
      event.position = {80.0f, unrelated_y};
      mouseDown(event);
      event.position = {140.0f, unrelated_y};
      mouseDrag(event);
      mouseUp(event);
    }
    if (change_count != 0)
      errors.emplace_back("non-metronome Session controls capture the metronome drag");

    const float track_width = std::max(1.0f, width() - 78.0f);
    event.position = {18.0f + track_width * 0.25f, 268.0f};
    mouseDown(event);
    event.position = {18.0f + track_width * 0.75f, 268.0f};
    mouseDrag(event);
    mouseUp(event);
    if (change_count < 2)
      errors.emplace_back("metronome track does not respond to click and drag");

    state_ = original_state;
    onMetronomeLevelChanged = std::move(original_callback);
    metronome_drag_active_ = false;
    redraw();
    return errors;
  }

  std::vector<std::string> validateTimingVoteCapability() {
    std::vector<std::string> errors;
    const SessionUiState original_state = state_;
    auto original_callback = std::move(onTimingVoteRequested);
    const int original_feedback_ticks = vote_feedback_ticks_;
    const std::string original_feedback_text = vote_feedback_text_;
    int request_count = 0;
    onTimingVoteRequested = [&request_count](double, int) {
      ++request_count;
      return true;
    };

    SessionUiState test_state = state_;
    test_state.timing_vote_enabled = false;
    test_state.timing_vote_unavailable_text = "Connect first.";
    setState(test_state);
    bpm_editor_.setText("120.0");
    bpi_editor_.setText("8");
    vote_feedback_ticks_ = 0;
    visage::MouseEvent event;
    event.button_id = visage::kMouseButtonLeft;
    event.button_state = visage::kMouseButtonLeft;
    event.position = {width() - 40.0f, 150.0f};
    mouseDown(event);
    if (request_count != 0 || vote_feedback_ticks_ != 0)
      errors.emplace_back("disconnected timing vote produced success feedback");

    test_state.timing_vote_enabled = true;
    test_state.timing_vote_unavailable_text.clear();
    setState(test_state);
    mouseDown(event);
    if (request_count != 1 || vote_feedback_ticks_ == 0)
      errors.emplace_back("connected timing vote did not report a queued request");

    state_ = original_state;
    onTimingVoteRequested = std::move(original_callback);
    vote_feedback_ticks_ = original_feedback_ticks;
    vote_feedback_text_ = original_feedback_text;
    redraw();
    return errors;
  }

  void draw(visage::Canvas& canvas) override {
    if (kNativeRack) {
      drawRackConnection(canvas);
      return;
    }
    if (draw_chrome_) {
      canvas.setColor(kPanel);
      canvas.roundedRectangle(0.0f, 0.0f, width(), height(), 16.0f);
      canvas.setColor(kCyan);
      canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1.0f, height() - 1.0f,
                                    16.0f, 1.5f);
    }
    DrawText(canvas, "LIVE SESSION", 10.0f, kCyan, 18.0f, 14.0f, 120.0f, 18.0f);
    DrawButton(canvas, "LOGS", width() - 68.0f, 10.0f, 50.0f, 24.0f,
               state_.diagnostic_logging_enabled, kCyan);
    DrawText(canvas, state_.connection_state_text, 22.0f, kText,
             18.0f, 36.0f, width() - 36.0f, 30.0f);
    DrawText(canvas, state_.session_identity_text, 11.0f, kTextMuted,
             18.0f, 68.0f, width() - 36.0f, 18.0f);
    DrawText(canvas, "PROPOSE SESSION TIMING", 9.0f, kTextMuted, 18.0f, 104.0f,
             width() - 36.0f, 14.0f);
    DrawText(canvas, "BPM", 8.0f, kAmber, 18.0f, 121.0f, 60.0f, 12.0f);
    DrawText(canvas, "BPI", 8.0f, kCyan, width() * 0.40f, 121.0f, 60.0f, 12.0f);
    DrawButton(canvas, vote_feedback_ticks_ > 0 ? "QUEUED" : "VOTE",
               width() - 72.0f, 136.0f, 54.0f, 34.0f,
               vote_feedback_ticks_ > 0, kCyan,
               state_.timing_vote_enabled);
    const std::string notice = vote_feedback_ticks_ > 0
                                   ? vote_feedback_text_
                                   : (!state_.timing_vote_enabled
                                          ? state_.timing_vote_unavailable_text
                                          : (state_.notice_text.empty()
                                                 ? state_.connection_state_text
                                                 : state_.notice_text));
    DrawText(canvas, notice, 9.0f,
             vote_feedback_ticks_ > 0 ? kCyan : kTextMuted,
             18.0f, 176.0f, width() - 36.0f, 28.0f);

    canvas.setColor(kBorder);
    canvas.roundedRectangle(18.0f, 204.0f, width() - 36.0f, 1.0f, 0.5f);
    DrawText(canvas, "CURRENT  " + state_.actual_bpm_text + " BPM  •  " +
                         state_.actual_bpi_text + " BPI",
             9.0f, kTextMuted, 18.0f, 214.0f, width() - 36.0f, 16.0f);
    DrawText(canvas, "METRONOME", 9.0f, kTextMuted, 18.0f, 238.0f,
             width() - 36.0f, 16.0f);
    const float normalized_metronome =
        SliderPositionForGain(static_cast<float>(state_.metronome_level),
                              kMaximumFaderDb);
    DrawSlider(canvas, 18.0f, 266.0f, width() - 78.0f,
               normalized_metronome, kCyan,
               SliderPositionForGain(1.0f, kMaximumFaderDb));
    if (!metronome_level_editor_.isVisible())
      DrawText(canvas, FormatLevel(static_cast<float>(state_.metronome_level)),
               9.0f, kText, width() - 58.0f, 257.0f,
               40.0f, 20.0f, visage::Font::kRight);

    DrawText(canvas, "CONNECTION", 9.0f, kTextMuted, 18.0f, 300.0f,
             width() - 36.0f, 20.0f);
    canvas.setColor(kCyan);
    DrawDisclosureArrow(canvas, 91.0f, 310.0f,
                        connection_expanded_ ? DisclosureDirection::Down
                                             : DisclosureDirection::Right,
                        4.5f);
    if (!connection_expanded_) {
      DrawText(canvas, state_.host + "  /  " +
                           (state_.user.empty() ? "anonymous" : state_.user),
               10.0f, kTextMuted, 18.0f, 326.0f, width() - 36.0f, 18.0f);
      const bool can_disconnect = state_.disconnect_enabled;
      DrawButton(canvas, can_disconnect ? "DISCONNECT" : "CONNECT", 18.0f,
                 352.0f, width() - 36.0f, 36.0f, true,
                 can_disconnect ? kRed : kGreen);
      return;
    }

    DrawText(canvas, "SERVER HOST", 8.0f, kTextMuted, 18.0f, 326.0f,
             width() - 36.0f, 12.0f);
    DrawText(canvas, "USERNAME", 8.0f, kTextMuted, 18.0f, 368.0f,
             width() - 36.0f, 12.0f);
    DrawText(canvas, "PASSWORD", 8.0f, kTextMuted, 18.0f, 410.0f,
             width() - 36.0f, 12.0f);
    DrawText(canvas, "NEW SEND DEFAULTS", 8.0f, kTextMuted, 18.0f, 460.0f,
             width() - 36.0f, 12.0f);
    const float transmission_width = (width() - 44.0f) * 0.40f;
    DrawButton(canvas, state_.transmit_mode == 0 ? "MONO" : "STEREO",
               18.0f, 476.0f, transmission_width, 32.0f);
    DrawButton(canvas, state_.transmit_bitrate_text,
               26.0f + transmission_width, 476.0f,
               width() - 44.0f - transmission_width, 32.0f);
    const bool can_disconnect = state_.disconnect_enabled;
    DrawButton(canvas, can_disconnect ? "DISCONNECT" : "CONNECT", 18.0f,
               518.0f, width() - 36.0f, 34.0f, true,
               can_disconnect ? kRed : kGreen);
    const float utility_width = (width() - 44.0f) * 0.5f;
    DrawButton(canvas, save_feedback_ticks_ > 0 ? "DEFAULT SAVED" : "SAVE DEFAULT",
               18.0f, 560.0f, utility_width, 30.0f,
               save_feedback_ticks_ > 0, kCyan);
    DrawButton(canvas, reload_feedback_ticks_ > 0 ? "DEFAULT LOADED" : "LOAD DEFAULT",
               26.0f + utility_width, 560.0f,
               width() - 44.0f - utility_width, 30.0f,
               reload_feedback_ticks_ > 0, kCyan);
  }

  void timerCallback() override {
    phase_ += 0.21f;
    if (vote_feedback_ticks_ > 0)
      --vote_feedback_ticks_;
    if (save_feedback_ticks_ > 0)
      --save_feedback_ticks_;
    if (reload_feedback_ticks_ > 0)
      --reload_feedback_ticks_;
    redraw();
  }

  std::string_view helpAt(visage::Point point) const override {
    const float inner = width() - 48;
    return HelpAt(point, {
        {host_editor_.bounds(), "Enter the NINJAM server address and port."},
        {user_editor_.bounds(), "Enter the name other participants will see."},
        {password_editor_.bounds(), "Enter a password if the server requires one."},
        {{24, 190, inner, 30}, "Connect to or disconnect from the configured server."},
        {{24, 289, inner / 2, 29}, "Choose the default mono or stereo mode for new sends."},
        {{width() / 2, 289, inner / 2, 29}, "Choose the default encoding bitrate for new sends."},
        {{24, 325, inner / 2, 28}, "Save the current connection and send defaults."},
        {{width() / 2, 325, inner / 2, 28}, "Reload the saved defaults."},
        {{24, 412, inner, 27}, "Manage diagnostic logging."},
    });
  }

  void mouseDown(const visage::MouseEvent& event) override {
    metronome_drag_active_ = false;
    if (!event.isLeftButton())
      return;
    if (kNativeRack) {
      rackConnectionMouseDown(event.position);
      return;
    }
    if (isMetronomeValuePosition(event.position)) {
      if (event.repeatClickCount() == 2)
        openMetronomeLevelEditor();
      return;
    }
    if (inline_editor_coordinator_)
      inline_editor_coordinator_->commitActive();
    if (event.position.x >= width() - 76.0f && event.position.y <= 42.0f) {
      showDiagnosticsMenu();
      return;
    }
    if (event.position.y >= 130.0f && event.position.y <= 178.0f &&
        event.position.x >= width() - 92.0f) {
      if (!state_.timing_vote_enabled)
        return;
      try {
        const double bpm = std::clamp(std::stod(bpm_editor_.text().toUtf8()), 40.0, 300.0);
        const int bpi = std::clamp(std::stoi(bpi_editor_.text().toUtf8()), 2, 64);
        if (onTimingVoteRequested && onTimingVoteRequested(bpm, bpi)) {
          std::ostringstream feedback;
          feedback << "Vote queued: " << std::fixed << std::setprecision(1) << bpm
                   << " BPM / " << bpi << " BPI";
          vote_feedback_text_ = feedback.str();
          vote_feedback_ticks_ = 28;
        }
        redraw();
      } catch (...) {
        vote_feedback_text_ = "Enter a BPM from 40–300 and BPI from 2–64";
        vote_feedback_ticks_ = 28;
      }
      return;
    }
    if (event.position.y >= 248.0f && event.position.y <= 292.0f) {
      if (event.repeatClickCount() == 2) {
        state_.metronome_level = 1.0;
        if (onMetronomeLevelChanged) onMetronomeLevelChanged(1.0);
        redraw();
        return;
      }
      metronome_drag_active_ = true;
      updateMetronomeLevel(event.position.x);
      return;
    }
    if (event.position.y >= 294.0f && event.position.y <= 326.0f) {
      connection_expanded_ = !connection_expanded_;
      updateConnectionEditorVisibility();
      redraw();
      return;
    }
    if (!connection_expanded_) {
      if (event.position.y >= 344.0f && event.position.y <= 398.0f)
        requestConnectionAction();
      return;
    }
    if (event.position.y >= 468.0f && event.position.y <= 512.0f) {
      showTransmissionMenu(event.position.x);
      return;
    }
    if (event.position.y >= 512.0f && event.position.y <= 556.0f) {
      requestConnectionAction();
      return;
    }
    if (event.position.y >= 554.0f && event.position.y <= 600.0f) {
      if (event.position.x < width() * 0.5f) {
        if (state_.save_enabled && onSaveRequested) {
          save_feedback_ticks_ = 24;
          onSaveRequested(draft());
        }
      }
      else if (state_.reload_enabled && onReloadRequested) {
        reload_feedback_ticks_ = 24;
        onReloadRequested();
      }
    }
  }

  void mouseDrag(const visage::MouseEvent& event) override {
    if (metronome_drag_active_ && height() > 300.0f)
      updateMetronomeLevel(event.position.x);
  }

  void mouseUp(const visage::MouseEvent&) override { metronome_drag_active_ = false; }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Pointing);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

private:
  void drawRackConnection(visage::Canvas& canvas) {
    const float body_width = width() - 24;
    canvas.setColor(kPanelRaised);
    for (const auto& bounds : {visage::Bounds(12, 10, body_width, 223),
                               visage::Bounds(12, 243, body_width, 127),
                               visage::Bounds(12, 380, body_width, 109)})
      canvas.roundedRectangle(bounds.x(), bounds.y(), bounds.width(), bounds.height(), 8);
    const bool connected = state_.connection_state_text == "Connected";
    DrawText(canvas, connected ? "Connected to NINJAM" : state_.connection_state_text,
             13, connected ? kGreen : kText, 24, 17, width() - 48, 20);
    DrawText(canvas, "SERVER HOST", 9, kTextMuted, 24, 37, width() - 48, 14);
    DrawText(canvas, "USERNAME", 9, kTextMuted, 24, 85, width() - 48, 14);
    DrawText(canvas, "PASSWORD", 9, kTextMuted, 24, 133, width() - 48, 14);
    DrawButton(canvas, state_.disconnect_enabled ? "DISCONNECT" : "CONNECT",
               24, 190, width() - 48, 30, true, state_.disconnect_enabled ? kRed : kGreen,
               state_.connect_enabled || state_.disconnect_enabled);
    DrawText(canvas, "Default send settings", 12, kText, 24, 250, width() - 48, 21);
    const float half = (width() - 55) / 2;
    DrawText(canvas, "MODE", 9, kTextMuted, 24, 274, half, 14);
    DrawText(canvas, "BITRATE", 9, kTextMuted, 31 + half, 274, half, 14);
    DrawDropdown(canvas, state_.transmit_mode == 0 ? "MONO" : "STEREO", 24, 289, half, 29);
    DrawDropdown(canvas, state_.transmit_bitrate_text, 31 + half, 289, half, 29);
    DrawButton(canvas, save_feedback_ticks_ > 0 ? "SAVED" : "SAVE", 24, 325, half, 28,
               false, kCyan, state_.save_enabled);
    DrawButton(canvas, reload_feedback_ticks_ > 0 ? "LOADED" : "RELOAD", 31 + half, 325, half, 28,
               false, kCyan, state_.reload_enabled);
    DrawText(canvas, "Connection tools", 12, kText, 24, 386, width() - 48, 20);
    DrawButton(canvas, "Diagnostic logs", 24, 412, width() - 48, 27);
    DrawText(canvas, state_.notice_text, 10, kTextMuted, 24, 447, width() - 48, 32);
  }

  void rackConnectionMouseDown(visage::Point point) {
    if (point.x < 24 || point.x > width() - 24) return;
    if (point.y >= 190 && point.y <= 220) requestConnectionAction();
    else if (point.y >= 289 && point.y <= 318) showTransmissionMenu(point.x);
    else if (point.y >= 325 && point.y <= 353) {
      if (point.x < width() / 2 && state_.save_enabled && onSaveRequested) {
        save_feedback_ticks_ = 24;
        onSaveRequested(draft());
      } else if (point.x >= width() / 2 && state_.reload_enabled && onReloadRequested) {
        reload_feedback_ticks_ = 24;
        onReloadRequested();
      }
    } else if (point.y >= 412 && point.y <= 439) showDiagnosticsMenu();
  }

  bool isMetronomeValuePosition(visage::Point position) const {
    return position.x >= width() - 62.0f && position.x <= width() - 14.0f &&
           position.y >= 252.0f && position.y <= 282.0f;
  }

  void positionMetronomeLevelEditor() {
    metronome_level_editor_.setBounds(width() - 62.0f, 256.0f, 44.0f, 20.0f);
  }

  void openMetronomeLevelEditor() {
    positionMetronomeLevelEditor();
    if (inline_editor_coordinator_) {
      inline_editor_coordinator_->begin(
          &metronome_level_editor_,
          [this] { commitMetronomeLevelEditor(); });
    }
    metronome_level_editor_.setText(
        FormatLevelCompact(static_cast<float>(state_.metronome_level)));
    metronome_level_editor_.setActive(true);
    metronome_level_editor_.setVisible(true);
    metronome_level_editor_.requestKeyboardFocus();
    metronome_level_editor_.selectAll();
    redraw();
  }

  void commitMetronomeLevelEditor() {
    if (!metronome_level_editor_.isVisible())
      return;
    if (const auto gain =
            ParseGain(metronome_level_editor_.text().toUtf8())) {
      const double value = static_cast<double>(*gain);
      const bool changed = std::abs(state_.metronome_level - value) > 0.000001;
      state_.metronome_level = value;
      if (changed && onMetronomeLevelChanged)
        onMetronomeLevelChanged(value);
    }
    closeMetronomeLevelEditor();
  }

  void closeMetronomeLevelEditor() {
    if (!metronome_level_editor_.isVisible())
      return;
    if (inline_editor_coordinator_)
      inline_editor_coordinator_->end(&metronome_level_editor_);
    closing_metronome_level_editor_ = true;
    metronome_level_editor_.setActive(false);
    metronome_level_editor_.setVisible(false);
    closing_metronome_level_editor_ = false;
    requestKeyboardFocus();
    redraw();
  }

  static void configureEditor(visage::TextEditor& editor,
                              const std::string& placeholder,
                              bool number_entry) {
    editor.setDefaultText(placeholder);
    StyleTextField(editor, 12, 10, 8);
    editor.setSelectOnFocus(false);
    if (number_entry)
      editor.setNumberEntry();
  }

  void updateConnectionEditorVisibility() {
    host_editor_.setVisible(kNativeRack || connection_expanded_);
    user_editor_.setVisible(kNativeRack || connection_expanded_);
    password_editor_.setVisible(kNativeRack || connection_expanded_);
  }

  void requestConnectFromKeyboard() {
    requestKeyboardFocus();
    if (state_.connect_enabled && onConnectRequested)
      onConnectRequested();
  }

  void requestConnectionAction() {
    if (state_.disconnect_enabled) {
      if (onDisconnectRequested) onDisconnectRequested();
    }
    else if (state_.connect_enabled && onConnectRequested) {
      onConnectRequested();
    }
  }

  void showTransmissionMenu(float x) {
    const float transmission_width = (width() - 44.0f) * 0.40f;
    if (x < (kNativeRack ? width() * 0.5f : 22.0f + transmission_width)) {
      visage::PopupMenu menu;
      menu.addOption(0, "Mono").select(state_.transmit_mode == 0);
      menu.addOption(1, "Stereo").select(state_.transmit_mode == 1);
      menu.onSelection() += [this](int value) {
        state_.transmit_mode = value;
        if (onTransmitModeChanged) onTransmitModeChanged(value);
        redraw();
      };
      menu.show(this, {18.0f, kNativeRack ? 319.0f : 508.0f});
      return;
    }
    visage::PopupMenu menu;
    constexpr int rates[] = {80, 96, 112, 128, 160, 192, 256};
    for (int index = 0; index < 7; ++index)
      menu.addOption(index, std::to_string(rates[index]) + " kbps")
          .select(index == state_.transmit_bitrate_index);
    menu.onSelection() += [this](int value) {
      state_.transmit_bitrate_index = value;
      if (onTransmitBitrateChanged) onTransmitBitrateChanged(value);
      redraw();
    };
    menu.show(this, {26.0f + transmission_width, kNativeRack ? 319.0f : 508.0f});
  }

  void showDiagnosticsMenu() {
    visage::PopupMenu menu;
    menu.addOption(0, state_.diagnostic_logging_enabled
                          ? "Disable diagnostic logging"
                          : "Enable diagnostic logging");
    menu.addOption(1, "Open diagnostic log folder");
    menu.onSelection() += [this](int value) {
      if (value == 0) {
        state_.diagnostic_logging_enabled = !state_.diagnostic_logging_enabled;
        if (onDiagnosticLoggingChanged)
          onDiagnosticLoggingChanged(state_.diagnostic_logging_enabled);
        redraw();
      } else if (value == 1 && onOpenDiagnosticLogsRequested) {
        onOpenDiagnosticLogsRequested();
      }
    };
    menu.show(this, {width() - 188.0f, 38.0f});
  }

  void updateMetronomeLevel(float x) {
    const float track_width = std::max(1.0f, width() - 78.0f);
    state_.metronome_level = static_cast<double>(GainForSliderPosition(
        (x - 18.0f) / track_width, kMaximumFaderDb));
    redraw();
    if (onMetronomeLevelChanged)
      onMetronomeLevelChanged(state_.metronome_level);
  }

  float phase_ = 0.0f;
  SessionUiState state_;
  bool metronome_drag_active_ = false;
  bool closing_metronome_level_editor_ = false;
  InlineEditorCoordinator* inline_editor_coordinator_ = nullptr;
  visage::TextEditor metronome_level_editor_{"metronome-level-value"};
  visage::TextEditor bpm_editor_{"session-target-bpm"};
  visage::TextEditor bpi_editor_{"session-target-bpi"};
  visage::TextEditor host_editor_{"session-host"};
  visage::TextEditor user_editor_{"session-user"};
  visage::TextEditor password_editor_{"session-password"};
  bool timing_initialized_ = false;
  bool timing_synced_for_connection_ = false;
  bool connection_editors_initialized_ = false;
  bool connection_expanded_ = true;
  bool was_connected_ = false;
  int vote_feedback_ticks_ = 0;
  int save_feedback_ticks_ = 0;
  int reload_feedback_ticks_ = 0;
  std::string vote_feedback_text_;
  bool draw_chrome_ = true;
};

class ServerBrowser : public visage::Frame, public visage::EventTimer, public ControlHelp {
public:
  static constexpr float kClosedWidth = 74;
  static constexpr float kOpenWidth = 268;

  ServerBrowser() : Frame("server-browser") {
    TrackSurfaceHover(*this, browse_hovered_);
    filter_.setDefaultText("Filter rooms");
    StyleTextField(filter_, 11);
    filter_.onTextChange() += [this] { updateRows(true); };
    addChild(filter_, false);
    for (auto* pane : {&public_pane_, &recent_pane_}) {
      pane->scroll.addScrolledChild(pane->body);
      addChild(pane->scroll, false);
      pane->body.onDraw() = [this, pane](visage::Canvas& canvas) { drawRows(canvas, *pane); };
      pane->body.onMouseDown() += [this, pane](const visage::MouseEvent& event) {
        if (!event.isLeftButton()) return;
        for (const auto& row : pane->rows) {
          if (row.address.empty() || event.position.y < row.y ||
              event.position.y >= row.y + kRowHeight) continue;
          selected_ = row.address;
          if (onAddress) onAddress(row.address);
          public_pane_.body.redraw();
          recent_pane_.body.redraw();
          return;
        }
      };
      pane->body.onMouseMove() += [pane](const visage::MouseEvent& event) {
        pane->hover_y = event.position.y;
        pane->body.redraw();
      };
      pane->body.onMouseExit() += [pane](const auto&) {
        pane->hover_y = -1;
        pane->body.redraw();
      };
    }
    addChild(divider_, false);
    divider_.onCommit = [this](float share) { if (onSplitCommit) onSplitCommit(share); };
    startTimer(80);
  }

  std::function<void(bool)> onToggle;
  std::function<void(float)> onSplitCommit;

  void setSplit(float share) { share_ = share; resized(); }
  std::function<void(const std::string&)> onAddress;

  const visage::Frame& guideFilter() const { return filter_; }

  float preferredWidth() const { return open_ ? kOpenWidth : kClosedWidth; }
  bool opened() const { return open_; }

  void setOpen(bool value, bool request = true) {
    if (value == open_) return;
    open_ = value;
    filter_.setVisible(value);
    for (auto* pane : {&public_pane_, &recent_pane_}) pane->scroll.setVisible(value);
    divider_.setVisible(value);
    if (value && request && !requested_) refresh();
    if (onToggle) onToggle(value);
    if (open_) filter_.requestKeyboardFocus();
    redraw();
  }

  void remember(const std::string& address) {
    if (address.empty()) return;
    std::erase(recent_, address);
    recent_.insert(recent_.begin(), address);
    if (recent_.size() > 6) recent_.resize(6);
    updateRows(false);
  }

  void setPreviewRooms(std::vector<DirectoryRoom> rooms) {
    public_ = std::move(rooms);
    updateRows(true);
  }

  void resized() override {
    filter_.setBounds(12, 51, std::max(0.0f, width() - 24), 29);
    constexpr float top = 89;
    constexpr float heading = 23;
    const float pane_width = std::max(0.0f, width() - 24);
    const float room = std::max(0.0f, height() - top - 10 - VerticalSplitGrip::kHeight);
    const float public_height = std::round(room * share_);
    const float recent_y = top + public_height + VerticalSplitGrip::kHeight;
    public_pane_.scroll.setBounds(12, top + heading, pane_width,
                                 std::max(0.0f, public_height - heading));
    divider_.setBounds(12, top + public_height, pane_width, VerticalSplitGrip::kHeight);
    recent_heading_y_ = recent_y;
    recent_pane_.scroll.setBounds(12, recent_y + heading, pane_width,
                                 std::max(0.0f, room - public_height - heading));
    updateRows(false);
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(open_ ? kPanel : browse_hovered_ ? BlendColor(kPanelRaised, kCyan, 0.13f)
                                                     : kPanelRaised);
    canvas.roundedRectangle(0, 0, width(), height(), 8);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1, height() - 1, 8, 1);
    if (open_) {
      DrawHeading(canvas, "Server Browser", 14, kText, 12, 8, width() - 102, 31);
      DrawButton(canvas, "Refresh", width() - 96, 12, 58, 24, false, kCyan, !loading_);
      DrawButton(canvas, "×", width() - 33, 12, 24, 24);
      DrawHeading(canvas, "Public rooms", 11, kText, 12, 89, 94, 20);
      DrawText(canvas, "NINJAM directory", 9, kTextMuted, 106, 89, 115, 20);
      DrawHeading(canvas, "Recent servers", 11, kText, 12, recent_heading_y_, 126, 22);
      DrawButton(canvas, "Clear", width() - 68, recent_heading_y_, 56, 21,
                 false, kCyan, !recent_.empty());
      return;
    }
    const float x = width() * 0.5f;
    const float y = height() * 0.5f - 21;
    canvas.setColor(kCyan);
    canvas.roundedRectangleBorder(x - 9, y - 9, 15, 15, 7.5f, 2);
    canvas.segment(x + 4, y + 4, x + 10, y + 10, 2, true);
    DrawText(canvas, "BROWSE", 10, kTextMuted, 0, y + 15, width(), 16, visage::Font::kCenter);
    DrawText(canvas, "SERVERS", 10, kTextMuted, 0, y + 30, width(), 16, visage::Font::kCenter);
  }

  std::string_view helpAt(visage::Point point) const override {
    if (!open_) return "Browse public rooms and previously used servers.";
    const auto help = HelpAt(point, {
        {filter_.bounds(), "Filter public rooms by name or address."},
        {{width() - 96, 12, 58, 24}, "Refresh the public room directory."},
        {{width() - 33, 12, 24, 24}, "Close the Server Browser."},
    });
    if (help.empty() && (public_pane_.scroll.bounds().contains(point) ||
                         recent_pane_.scroll.bounds().contains(point)))
      return "Choose a room to fill in its server address.";
    return help;
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton()) return;
    if (!open_) setOpen(true);
    else if (visage::Bounds(width() - 33, 12, 24, 24).contains(event.position)) setOpen(false);
    else if (visage::Bounds(width() - 96, 12, 58, 24).contains(event.position)) refresh();
    if (open_ && !recent_.empty() &&
        visage::Bounds(width() - 68, recent_heading_y_, 56, 21).contains(event.position)) {
      recent_.clear();
      updateRows(false);
      redraw();
    }
  }

  void timerCallback() override {
    if (!loading_) return;
    if (auto result = request_.takeResult()) {
      loading_ = false;
      status_ = std::move(result->error);
      if (status_.empty()) public_ = std::move(result->rooms);
      updateRows(false);
      redraw();
    }
  }

private:
  struct Row {
    float y;
    std::string address;
    std::string detail;
  };
  struct Pane {
    explicit Pane(const std::string& name) : scroll(name + "-scroll"), body(name + "-rows") {}
    RackVerticalScroll scroll;
    visage::Frame body;
    std::vector<Row> rows;
    float hover_y = -1;
  };
  static constexpr float kRowHeight = 40;

  static std::string lower(std::string text) {
    for (char& c : text)
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return text;
  }

  void refresh() {
    if (loading_) return;
    loading_ = requested_ = true;
    status_ = "Loading public rooms…";
    request_.start();
    updateRows(false);
    redraw();
  }

  void updateRows(bool reset_scroll) {
    if (public_pane_.scroll.width() <= 0) return;
    const auto query = lower(filter_.text().toUtf8());
    public_pane_.rows.clear();
    recent_pane_.rows.clear();
    const auto append = [](Pane& pane, std::string address, std::string detail) {
      const float y = static_cast<float>(pane.rows.size()) * (kRowHeight + 4);
      pane.rows.push_back({y, std::move(address), std::move(detail)});
    };
    if (!status_.empty()) append(public_pane_, {}, status_);
    for (const auto& room : public_) {
      if (!query.empty() && lower(room.address + " " + room.timing + " " + room.occupancy)
                                .find(query) == std::string::npos) continue;
      append(public_pane_, room.address, room.occupancy + " players · " + room.timing);
    }
    if (public_pane_.rows.empty())
      append(public_pane_, {}, query.empty() ? "No public rooms listed." : "No matching rooms.");
    for (const auto& address : recent_)
      append(recent_pane_, address, "Previously connected");
    if (recent_pane_.rows.empty()) append(recent_pane_, {}, "No recent servers.");
    for (auto* pane : {&public_pane_, &recent_pane_}) {
      const float extent = static_cast<float>(pane->rows.size()) * (kRowHeight + 4);
      pane->body.setBounds(0, 0, std::max(0.0f, pane->scroll.width() - 8), extent);
      pane->scroll.setScrollableHeight(extent, pane->scroll.height());
      pane->body.redraw();
    }
    if (reset_scroll) public_pane_.scroll.setYPosition(0);
    redraw();
  }

  void drawRows(visage::Canvas& canvas, const Pane& pane) const {
    const float width = pane.body.width();
    for (const auto& row : pane.rows) {
      if (row.address.empty()) {
        DrawText(canvas, row.detail, 10, kTextMuted, 2, row.y, width - 4, 21);
        continue;
      }
      const bool selected = selected_ == row.address;
      const bool hovered = pane.hover_y >= row.y && pane.hover_y < row.y + kRowHeight;
      canvas.setColor(BlendColor(kPanelRaised, kCyan, selected ? 0.20f : hovered ? 0.10f : 0));
      canvas.roundedRectangle(0, row.y, width, kRowHeight, 5);
      if (selected) {
        canvas.setColor(kCyan);
        canvas.roundedRectangleBorder(0.5f, row.y + 0.5f, width - 1, kRowHeight - 1, 5, 1);
      }
      DrawText(canvas, row.address, 11, kText, 8, row.y + 3, width - 16, 18);
      DrawText(canvas, row.detail, 9, kTextMuted, 8, row.y + 21, width - 16, 15);
    }
  }

  visage::TextEditor filter_{"server-filter"};
  Pane public_pane_{"public-rooms"};
  Pane recent_pane_{"recent-servers"};
  float share_ = 0.50f;
  VerticalSplitGrip divider_{"server-split", *this, share_};
  ServerDirectoryRequest request_;
  std::vector<DirectoryRoom> public_;
  std::vector<std::string> recent_;
  std::string status_;
  std::string selected_;
  float recent_heading_y_ = 0;
  bool browse_hovered_ = false;
  bool open_ = false;
  bool loading_ = false;
  bool requested_ = false;
};

void DrawRecordingCard(visage::Canvas& canvas, const visage::Bounds& bounds,
                       bool round_top = true, bool round_bottom = true) {
  constexpr float radius = 8;
  const float top = bounds.y() - (round_top ? 0 : radius);
  const float height = bounds.bottom() - top + (round_bottom ? 0 : radius);
  canvas.saveState();
  canvas.trimClampBounds(bounds.x(), bounds.y(), bounds.width(), bounds.height());
  canvas.setColor(0xff192e37);
  canvas.roundedRectangle(bounds.x(), top, bounds.width(), height, radius);
  canvas.setColor(0xff354f5b);
  canvas.roundedRectangleBorder(bounds.x() + 0.5f, top + 0.5f,
                                bounds.width() - 1, height - 1, radius, 1);
  canvas.restoreState();
}

class NotesPanel : public visage::Frame, public ControlHelp {
public:
  explicit NotesPanel(std::string name = "notes-panel") : Frame(std::move(name)) {
    layout().setFlexGrow(1.0f);
    path_editor_.setDefaultText("Recordings folder");
    if (kNativeRack) {
      StyleTextField(path_editor_, 10);
    } else {
      path_editor_.setFont(Font(10));
      path_editor_.setMultiLine(false);
    }
    path_editor_.onEnterKey() += [this] {
      if (onPathChanged) onPathChanged(path_editor_.text().toUtf8());
      requestKeyboardFocus();
    };
    addChild(path_editor_);
  }

  visage::Bounds guideCaptureBounds() const {
    const auto first = optionBounds(0);
    return {first.x(), first.y(), first.width(), optionBounds(2).bottom() - first.y()};
  }

  static constexpr float kNativeHeight = 454;

  std::function<void(bool)> onRecordingChanged;
  std::function<void(bool)> onSessionMixChanged;
  std::function<void(bool)> onStemsChanged;
  std::function<void(bool)> onRemixChanged;
  std::function<void(int)> onBitsPerSampleChanged;
  std::function<void(const std::string&)> onPathChanged;
  std::function<std::string(const std::string&)> onBrowsePathRequested;
  std::function<void()> onReviewRecovery;
  std::function<void(const std::string&)> onRevealSaved;
  std::function<void()> onImportRawSession;

  void setDrawChrome(bool draw_chrome) {
    draw_chrome_ = draw_chrome;
    redraw();
  }

  void resized() override {
    path_editor_.setBounds(folderBounds());
  }

  void setState(const SessionUiState& state) {
    recording_ = state.recording_requested;
    recording_active_ = state.recording_active;
    record_enabled_ = state.record_button_enabled;
    session_mix_ = state.session_capture_enabled;
    stems_ = state.wav_stem_export_enabled;
    remix_ = state.multitrack_capture_enabled;
    raw_session_capture_available_ = state.raw_session_capture_available;
    status_ = state.recording_status_text;
    const bool has_reveal = !saved_path_.empty();
    saved_path_ = state.saved_recording_path;
    if (kNativeRack && has_reveal != !saved_path_.empty()) {
      layout().setHeight(visage::Dimension(kNativeHeight + revealSpace()));
      if (parent()) parent()->computeLayout();
    }
    path_ = state.recordings_path;
    if (!path_editor_.hasKeyboardFocus())
      path_editor_.setText(path_);
    bits_per_sample_ = state.session_capture_bits_per_sample;
    project_sample_rate_ = state.project_sample_rate;
    incomplete_count_ =
        static_cast<int>(state.incomplete_session_captures.size());
    redraw();
  }

  std::vector<std::string> validateInteractions() {
    std::vector<std::string> errors;
    const bool original_recording = recording_;
    const bool original_stems = stems_;
    const bool original_record_enabled = record_enabled_;
    const bool original_remix = remix_;
    const bool original_raw_available = raw_session_capture_available_;
    record_enabled_ = true;
    visage::MouseEvent event;
    event.button_id = visage::kMouseButtonLeft;
    event.button_state = visage::kMouseButtonLeft;
    const auto center = [](const visage::Bounds& bounds) {
      return visage::Point(bounds.xCenter(), bounds.yCenter());
    };
    event.position = center(recordBounds());
    mouseDown(event);
    if (recording_ == original_recording)
      errors.emplace_back("record transport does not respond to a click");
    event.position = center(optionBounds(1));
    mouseDown(event);
    if (stems_ == original_stems)
      errors.emplace_back("recording format option does not respond to a click");
    raw_session_capture_available_ = false;
    event.position = center(optionBounds(2));
    mouseDown(event);
    if (remix_ != original_remix)
      errors.emplace_back("unavailable RAW recording option changed while offline");
    recording_ = original_recording;
    stems_ = original_stems;
    record_enabled_ = original_record_enabled;
    remix_ = original_remix;
    raw_session_capture_available_ = original_raw_available;
    redraw();
    return errors;
  }

  void draw(visage::Canvas& canvas) override {
    if (kNativeRack) {
      drawNative(canvas);
      return;
    }
    if (draw_chrome_) {
      canvas.setColor(kPanel);
      canvas.roundedRectangle(0.0f, 0.0f, width(), height(), 16.0f);
      canvas.setColor(kAmber);
      canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1.0f, height() - 1.0f,
                                    16.0f, 1.5f);
    }
    DrawText(canvas, "RECORDING", 10.0f, kAmber, 18.0f, 16.0f,
             width() - 36.0f, 18.0f);
    DrawText(canvas, recording_active_ ? "Recording"
                      : status_ == "Exporting" ? "Exporting WAV stems"
                      : status_ == "Recording error" ? "Recording error"
                      : record_enabled_ ? "Ready to capture"
                                        : "Recording unavailable",
             17.0f, recording_active_ ? kRed : kText, 18.0f, 40.0f,
             width() - 36.0f, 26.0f);
    drawOption(canvas, "Session mix WAV", session_mix_, true, 82.0f);
    drawOption(canvas, "WAV stems", stems_, true, 112.0f);
    drawOption(canvas,
               raw_session_capture_available_
                   ? "Keep RAW session"
                   : "Keep RAW session — connect first",
               remix_, raw_session_capture_available_, 142.0f);
    DrawFolderButton(canvas, width() - 54.0f, 174.0f, 36.0f, 28.0f, false);
    DrawButton(canvas, recording_ ? "STOP" : "RECORD",
               18.0f, 208.0f,
               width() - 36.0f, 36.0f, recording_, kRed, record_enabled_);
    DrawText(canvas, status_.empty() ? "Record ready" : status_,
             10.0f, recording_active_ ? kRed : kAmber, 18.0f, 256.0f,
             width() - 36.0f, 18.0f);
    canvas.setColor(kBorder);
    canvas.roundedRectangle(18.0f, 286.0f, width() - 36.0f, 1.0f, 0.5f);
    DrawText(canvas, "Outputs are selected independently from Record/Stop.", 10.0f,
             kTextMuted, 18.0f, 304.0f, width() - 36.0f, 34.0f);
    if (height() > 390.0f) {
      DrawText(canvas, "PROJECT SAMPLE RATE", 9.0f, kTextMuted, 18.0f, 340.0f,
               width() - 36.0f, 16.0f);
      DrawText(canvas, FormatSampleRate(project_sample_rate_) + " • set by DAW/project",
               10.0f, kText, 18.0f, 358.0f, width() - 36.0f, 18.0f);
      DrawText(canvas, "SESSION MIX FORMAT", 9.0f, kTextMuted, 18.0f, 382.0f,
               width() - 36.0f, 16.0f);
      const auto format = "WAV " + std::to_string(bits_per_sample_) +
                          (bits_per_sample_ == 32 ? "-bit float" : "-bit PCM");
      DrawButton(canvas, format, 18, 400, width() - 36, 34);
    }
    if (height() > 500.0f) {
      canvas.setColor(kBorder);
      canvas.roundedRectangle(18.0f, 446.0f, width() - 36.0f, 1.0f, 0.5f);
      DrawText(canvas, "RECOVERY & EXPORT", 9.0f, kTextMuted, 18.0f, 460.0f,
               width() - 36.0f, 16.0f);
      const std::string review =
          incomplete_count_ == 0
              ? "NO INCOMPLETE RECORDINGS"
              : std::to_string(incomplete_count_) +
                    " INCOMPLETE — REVIEW";
      DrawButton(canvas, review,
                 18.0f, 480.0f, width() - 36.0f, 34.0f,
                 incomplete_count_ > 0, incomplete_count_ > 0 ? kAmber : kCyan);
      DrawButton(canvas, "RAW SESSION EXPORTER…", 18.0f, 520.0f,
                 width() - 36.0f, 34.0f);
    }
  }

  std::string_view helpAt(visage::Point point) const override {
    if (!saved_path_.empty() && revealBounds().contains(point))
      return "Show the saved recording in your file browser.";
    return HelpAt(point, {
        {optionBounds(0), "Save the session mix as one WAV file."},
        {optionBounds(1), "Save separate WAV tracks for the session."},
        {optionBounds(2), "Keep the original NINJAM session files."},
        {folderBounds(), "Set the destination folder for recordings."},
        {browseBounds(), "Choose the destination folder for recordings."},
        {recordBounds(), "Start or stop recording with the selected outputs."},
        {formatBounds(), "Choose the bit depth of the session mix WAV."},
        {recoveryBounds(), "Review recordings that were interrupted before completion."},
    });
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton())
      return;
    if (browseBounds().contains(event.position)) {
      if (onBrowsePathRequested) {
        const std::string selected = onBrowsePathRequested(path_editor_.text().toUtf8());
        if (!selected.empty()) {
          path_editor_.setText(selected);
          if (onPathChanged) onPathChanged(selected);
        }
      }
      return;
    }
    if (kNativeRack && !saved_path_.empty() && revealBounds().contains(event.position)) {
      if (onRevealSaved)
        onRevealSaved(saved_path_);
      return;
    }
    if (formatBounds().contains(event.position)) {
      visage::PopupMenu menu;
      for (int bits : {16, 24, 32})
        menu.addOption(bits, "WAV " + std::to_string(bits) +
                                 (bits == 32 ? "-bit float" : "-bit PCM"))
            .select(bits == bits_per_sample_);
      menu.onSelection() += [this](int bits) {
        bits_per_sample_ = bits;
        if (onBitsPerSampleChanged) onBitsPerSampleChanged(bits);
        redraw();
      };
      menu.show(this, {formatBounds().x(), formatBounds().bottom()});
      return;
    }
    if (recoveryBounds().contains(event.position)) {
      if (onReviewRecovery)
        onReviewRecovery();
      return;
    }
    if (!kNativeRack && height() > 500.0f && event.position.y >= 518.0f &&
        event.position.y <= 558.0f) {
      if (onImportRawSession)
        onImportRawSession();
      return;
    }
    if (recordBounds().contains(event.position)) {
      if (!record_enabled_)
        return;
      recording_ = !recording_;
      if (onRecordingChanged) onRecordingChanged(recording_);
      redraw();
      return;
    }
    if (optionBounds(0).contains(event.position)) {
      session_mix_ = !session_mix_;
      if (onSessionMixChanged) onSessionMixChanged(session_mix_);
    } else if (optionBounds(1).contains(event.position)) {
      stems_ = !stems_;
      if (onStemsChanged) onStemsChanged(stems_);
    } else if (raw_session_capture_available_ && optionBounds(2).contains(event.position)) {
      remix_ = !remix_;
      if (onRemixChanged) onRemixChanged(remix_);
    } else {
      return;
    }
    redraw();
  }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Pointing);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

private:
  float revealSpace() const { return saved_path_.empty() ? 0.0f : 40.0f; }
  visage::Bounds control(float native_y, float legacy_y, float native_h, float legacy_h) const {
    const float inset = kNativeRack ? 26 : 18;
    return {inset, kNativeRack ? native_y : legacy_y, width() - 2 * inset,
            kNativeRack ? native_h : legacy_h};
  }
  visage::Bounds optionBounds(int index) const {
    return control(48 + 27 * index, 82 + 30 * index, 24, 30);
  }
  visage::Bounds folderBounds() const {
    const auto row = control(252, 174, 31, 28);
    return {row.x(), row.y(), std::max(0.0f, row.width() - 42), row.height()};
  }
  visage::Bounds browseBounds() const {
    const auto row = control(252, 174, 31, 28);
    return {row.right() - 36, row.y(), 36, row.height()};
  }
  visage::Bounds formatBounds() const { return control(195, 400, 33, 34); }
  visage::Bounds recordBounds() const { return control(296, 208, 44, 36); }
  visage::Bounds recoveryBounds() const { return control(419 + revealSpace(), 480, 33, 34); }
  visage::Bounds revealBounds() const { return control(368, 298, 32, 34); }

  void drawNative(visage::Canvas& canvas) {
    DrawRecordingCard(canvas, {14, 14, width() - 28, 360 + revealSpace()});
    const float recovery_top = 383 + revealSpace();
    DrawRecordingCard(canvas, {14, recovery_top, width() - 28, height() - recovery_top},
                      true, false);
    DrawHeading(canvas, "Capture outputs", 13, kText, 26, 24, width() - 52, 18);
    DrawHeading(canvas, "Recovery & export", 13, kText, 26, 393 + revealSpace(), width() - 52, 19);

    const std::array<std::string_view, 3> labels{"Session mix WAV", "WAV stems", "Keep RAW session"};
    const std::array values{session_mix_, stems_, remix_};
    for (int index = 0; index < 3; ++index) {
      const auto row = optionBounds(index);
      const bool available = index != 2 || raw_session_capture_available_;
      const bool checked = values[index] && available;
      const float x = row.x();
      const float y = row.y() + 5;
      canvas.setColor(checked ? kAmber : kTrack);
      canvas.roundedRectangle(x, y, 14, 14, 2);
      canvas.setColor(checked ? kPage : kBorder);
      if (checked) {
        canvas.segment(x + 3, y + 7, x + 6, y + 10, 1.5f, true);
        canvas.segment(x + 6, y + 10, x + 11, y + 4, 1.5f, true);
      } else {
        canvas.roundedRectangleBorder(x + 0.5f, y + 0.5f, 13, 13, 2, 1);
      }
      const std::string label = available ? std::string(labels[index]) : "Keep RAW session — connect first";
      DrawText(canvas, label, 12, available ? 0xffc9dade : kTextMuted,
               x + 22, row.y(), row.width() - 22, row.height());
    }
    DrawHeading(canvas, "SAMPLE RATE", 9, kTextMuted, 26, 134, width() - 52, 14);
    DrawText(canvas, FormatSampleRate(project_sample_rate_) + " · Set by DAW", 11, kTextMuted,
             26, 151, width() - 52, 18);
    DrawHeading(canvas, "SESSION WAV FORMAT", 9, kTextMuted, 26, 178, width() - 52, 14);
    const auto format = formatBounds();
    DrawDropdown(canvas, std::to_string(bits_per_sample_) +
                 (bits_per_sample_ == 32 ? "-bit float" : "-bit PCM"),
                 format.x(), format.y(), format.width(), format.height());
    DrawHeading(canvas, "RECORDING FOLDER", 9, kTextMuted, 26, 235, width() - 52, 14);
    const auto browse = browseBounds();
    DrawFolderButton(canvas, browse.x(), browse.y(), browse.width(), browse.height(), true);

    const auto record = recordBounds();
    const bool pressed = record_enabled_ && canvas.pointerPressedIn(record);
    const bool hovered = record_enabled_ && canvas.pointerHoveredIn(record);
    canvas.setColor(recording_ || pressed ? 0xff4f2c35 : hovered ? 0xff402931 : 0xff281e23);
    canvas.roundedRectangle(record.x(), record.y(), record.width(), record.height(), 7);
    canvas.setColor(record_enabled_ ? 0xffe5767e : kBorder);
    canvas.roundedRectangleBorder(record.x() + 0.5f, record.y() + 0.5f,
                                  record.width() - 1, record.height() - 1, 7, 1);
    const std::string label = recording_ ? "STOP RECORDING" : "START RECORDING";
    const auto label_font = Font(13, TextWeight::Bold).withDpiScale(dpiScale());
    const float label_width = label_font.stringWidth(visage::String(label).toUtf32());
    const float start = record.xCenter() - (label_width + 15) / 2;
    canvas.setColor(0xfff66e79);
    canvas.circle(start, record.yCenter() - 4, 8);
    DrawHeading(canvas, label, 13, record_enabled_ ? 0xffffdadb : kTextMuted,
                start + 15, record.y(), label_width + 2, record.height());
    DrawText(canvas, status_.empty() ? "Ready to capture" : status_, 11,
             recording_active_ ? kRed : 0xff9db7bf, 26, 346, width() - 52, 18);
    if (!saved_path_.empty()) {
      const auto reveal = revealBounds();
      DrawButton(canvas, "Reveal Saved Recording", reveal.x(), reveal.y(), reveal.width(), reveal.height());
    }
    const auto recovery = recoveryBounds();
    DrawButton(canvas, "Recover Incomplete Recordings", recovery.x(), recovery.y(),
               recovery.width(), recovery.height(), incomplete_count_ > 0, kAmber);
  }

  void drawOption(visage::Canvas& canvas, const std::string& label, bool enabled,
                  bool available, float y) {
    DrawToggle(canvas, enabled, 18.0f, y + 1.0f, available);
    DrawText(canvas, label, 11.0f,
             available && enabled ? kText : kTextMuted, 60.0f, y,
             width() - 78.0f, 20.0f);
  }

  bool recording_ = false;
  bool session_mix_ = true;
  bool stems_ = false;
  bool remix_ = true;
  bool raw_session_capture_available_ = false;
  bool recording_active_ = false;
  bool record_enabled_ = true;
  std::string status_;
  std::string path_;
  std::string saved_path_;
  int bits_per_sample_ = 32;
  double project_sample_rate_ = 0.0;
  int incomplete_count_ = 0;
  bool draw_chrome_ = true;
  visage::TextEditor path_editor_{"recordings-path"};
};

class ServerLicenseOverlay : public visage::Frame {
public:
  ServerLicenseOverlay() : Frame("server-license-overlay") {
    setVisible(false);
    setOnTop(true);
    layout().setWidth(0_px);
    layout().setHeight(0_px);
    layout().setFlexGrow(0.0f);
    layout().setFlexShrink(0.0f);
    agreement_text_render_.setFont(Font(11.0f));
    agreement_text_render_.setJustification(visage::Font::kTopLeft);
    agreement_text_render_.setMultiLine(true);
  }

  std::function<void()> onAccept;
  std::function<void()> onDecline;
  std::function<void()> onDismiss;

  visage::Bounds dialogBounds() const {
    const float w = std::clamp(width() - 28, 0.0f, 440.0f);
    const float h = std::clamp(height() - 24, 0.0f, 350.0f);
    return {(width() - w) / 2, (height() - h) / 2, w, h};
  }

  void setAgreement(const mrninjam::core::ServerLicenseAgreement& agreement) {
    if (agreement_ == agreement) return;
    agreement_ = agreement;
    scroll_y_ = 0.0f;
    agreement_text_render_.setText(agreement.text);
    setVisible(agreement.RequiresDecision());
    if (isVisible()) setOnTop(true);
    redraw();
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(kOverlay);
    canvas.fill(0.0f, 0.0f, width(), height());
    const auto card = dialogBounds();
    const float x = card.x(), y = card.y(), w = card.width(), h = card.height();
    canvas.setColor(kPanel);
    canvas.roundedRectangle(x, y, w, h, 11.0f);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f,
                                  11.0f, 1.0f);
    DrawHeading(canvas, "Server licence agreement", 16.0f, kText,
             x + 24.0f, y + 20.0f, w - 110.0f, 26.0f);
    DrawButton(canvas, "CLOSE", x + w - 82.0f, y + 16.0f, 62.0f, 30.0f);
    DrawText(canvas, "Server: " + agreement_.server, 11.0f, kTextMuted,
             x + 24.0f, y + 56.0f, w - 48.0f, 22.0f);
    if (agreement_.state ==
        mrninjam::core::ServerLicenseAgreement::State::kOversized) {
      DrawText(canvas,
               "The server supplied an agreement larger than MrNinjam can safely display. "
               "The connection has been refused.",
               12.0f, kRed, x + 24.0f, y + 100.0f, w - 48.0f, 70.0f);
    } else {
      canvas.setColor(kTrack);
      canvas.roundedRectangle(x + 24.0f, y + 88.0f, w - 48.0f,
                              std::max(40.0f, h - 164.0f), 8.0f);
      const float text_x = x + 36.0f;
      const float text_y = y + 100.0f;
      const float text_width = std::max(24.0f, w - 84.0f);
      const float viewport_height = std::max(24.0f, h - 188.0f);
      const visage::String display_text(agreement_.text);
      const auto display_font = Font(11.0f).withDpiScale(dpiScale());
      const auto line_breaks = display_font.lineBreaks(
          display_text.c_str(), static_cast<int>(display_text.length()), text_width);
      content_height_ = std::max(
          viewport_height,
          (static_cast<float>(line_breaks.size()) + 1.0f) *
                  display_font.lineHeight() +
              8.0f);
      scroll_y_ = std::clamp(scroll_y_, 0.0f, maxScroll(viewport_height));
      canvas.saveState();
      canvas.trimClampBounds(x + 32.0f, y + 96.0f, w - 64.0f,
                             viewport_height + 8.0f);
      canvas.setColor(kText);
      canvas.text(&agreement_text_render_, text_x, text_y - scroll_y_,
                  text_width, content_height_);
      canvas.restoreState();
      if (content_height_ > viewport_height + 1.0f) {
        const float track_x = x + w - 36.0f;
        canvas.setColor(kBorder);
        canvas.roundedRectangle(track_x, text_y, 5.0f, viewport_height, 2.5f);
        const float thumb_height = std::max(
            28.0f, viewport_height * viewport_height / content_height_);
        const float thumb_y = text_y +
            (viewport_height - thumb_height) *
                (scroll_y_ / maxScroll(viewport_height));
        canvas.setColor(kTextMuted);
        canvas.roundedRectangle(track_x, thumb_y, 5.0f, thumb_height, 2.5f);
      }
    }
    const float button_y = y + h - 52.0f;
    DrawButton(canvas, "DECLINE", x + 24.0f, button_y, 96.0f, 32.0f,
               true, kRed);
    DrawButton(canvas, "ACCEPT", x + w - 120.0f, button_y, 96.0f, 32.0f,
               agreement_.CanAccept(), kGreen);
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton()) return;
    const auto card = dialogBounds();
    const float x = card.x(), y = card.y(), w = card.width(), h = card.height();
    const float text_y = y + 100.0f;
    const float viewport_height = std::max(24.0f, h - 188.0f);
    if (event.position.x >= x + w - 44.0f &&
        event.position.x <= x + w - 24.0f &&
        event.position.y >= text_y &&
        event.position.y <= text_y + viewport_height &&
        content_height_ > viewport_height + 1.0f) {
      dragging_scrollbar_ = true;
      setScrollFromScrollbar(event.position.y, text_y, viewport_height);
    } else if (visage::Bounds(x + w - 82, y + 16, 62, 30).contains(event.position)) {
      setVisible(false);
      if (onDismiss) onDismiss();
    } else if (visage::Bounds(x + 24, y + h - 52, 96, 32).contains(event.position)) {
      setVisible(false);
      if (onDecline) onDecline();
    } else if (agreement_.CanAccept() &&
               visage::Bounds(x + w - 120, y + h - 52, 96, 32).contains(event.position)) {
      setVisible(false);
      if (onAccept) onAccept();
    }
  }

  bool mouseWheel(const visage::MouseEvent& event) override {
    if (!agreement_.CanAccept()) return false;
    const float delta = event.precise_wheel_delta_y != 0.0f
                            ? event.precise_wheel_delta_y
                            : event.wheel_delta_y;
    const auto card = dialogBounds();
    const float h = card.height();
    const float viewport_height = std::max(24.0f, h - 188.0f);
    scroll_y_ = std::clamp(scroll_y_ - delta * 80.0f,
                           0.0f, maxScroll(viewport_height));
    redraw();
    return true;
  }

  void mouseDrag(const visage::MouseEvent& event) override {
    if (!dragging_scrollbar_) return;
    const auto card = dialogBounds();
    const float y = card.y(), h = card.height();
    const float text_y = y + 100.0f;
    const float viewport_height = std::max(24.0f, h - 188.0f);
    setScrollFromScrollbar(event.position.y, text_y, viewport_height);
  }

  void mouseUp(const visage::MouseEvent& /*event*/) override {
    dragging_scrollbar_ = false;
  }

private:
  float maxScroll(const float viewport_height) const {
    return std::max(0.0f, content_height_ - viewport_height);
  }

  void setScrollFromScrollbar(const float pointer_y, const float text_y,
                              const float viewport_height) {
    const float maximum = maxScroll(viewport_height);
    if (maximum <= 0.0f) return;
    const float thumb_height = std::max(
        28.0f, viewport_height * viewport_height / content_height_);
    const float travel = std::max(1.0f, viewport_height - thumb_height);
    const float thumb_top = std::clamp(
        pointer_y - text_y - thumb_height * 0.5f, 0.0f, travel);
    scroll_y_ = maximum * thumb_top / travel;
    redraw();
  }

  mrninjam::core::ServerLicenseAgreement agreement_;
  visage::Text agreement_text_render_;
  float scroll_y_ = 0.0f;
  float content_height_ = 0.0f;
  bool dragging_scrollbar_ = false;
};

class RecoveryExportOverlay : public visage::Frame, public ControlHelp {
public:
  enum class Mode { Recovery, RawImport };

  RecoveryExportOverlay() : Frame("recovery-export-overlay") {
    setVisible(false);
    setOnTop(true);
    layout().setWidth(0_px);
    layout().setHeight(0_px);
    layout().setFlexGrow(0.0f);
    layout().setFlexShrink(0.0f);
  }

  std::function<void(const std::string&)> onFinalizeRecovery;
  std::function<void(const std::string&)> onRevealFile;
  std::function<void(const std::string&)> onRawSessionSelected;
  std::function<std::string()> onBrowseRawSession;
  std::function<std::string(const std::string&)> onBrowseOutput;
  std::function<void(const RawExportUiOptions&)> onExportRaw;

  static constexpr float kInlineHeight = 524.0f;
  visage::Bounds guideBrowseBounds() const { return {width() / 2 - 72, 72, 144, 27}; }

  void configureInline() {
    inline_raw_ = true;
    mode_ = Mode::RawImport;
    setVisible(true);
    setOnTop(false);
    layout().setWidth(visage::Dimension{});
    layout().setHeight(524_px);
  }

  void showRecovery() {
    mode_ = Mode::Recovery;
    recovery_scroll_y_ = 0.0f;
    show_recovery_results_ = recovery_running_;
    show_recovery_history_ = false;
    setVisible(true);
    setOnTop(true);
    redraw();
  }

  void showRawImport() {
    mode_ = Mode::RawImport;
    raw_scroll_y_ = 0.0f;
    setVisible(true);
    setOnTop(true);
    redraw();
  }

  void setState(const SessionUiState& state) {
    captures_ = state.incomplete_session_captures;
    if (recovery_status_ != state.recovery_status || recovery_running_ != state.recovery_running ||
        recovered_files_ != state.recovered_files || recovery_gaps_ != state.recovery_gaps) {
      if (!show_recovery_results_ || (recovery_running_ && !state.recovery_running))
        recovery_scroll_y_ = 0.0f;
      show_recovery_results_ = !state.recovery_status.empty();
      show_recovery_history_ = false;
      if (recovered_files_ != state.recovered_files || recovery_gaps_ != state.recovery_gaps)
        groupRecoveryResults(state.recovered_files, state.recovery_gaps);
      if (!state.recovery_running && !state.recovered_files.empty()) {
        last_successful_results_ = recovery_results_;
        last_successful_status_ = state.recovery_status;
      }
    }
    recovered_files_ = state.recovered_files;
    recovery_gaps_ = state.recovery_gaps;
    recovery_running_ = state.recovery_running;
    recovery_status_ = state.recovery_status;
    raw_ = state.raw_session_import;
    redraw();
  }

  const std::string& rawOutputDestination() const {
    return raw_options_.output_directory;
  }

  void draw(visage::Canvas& canvas) override {
    if (inline_raw_) {
      DrawRecordingCard(canvas, {14, 0, width() - 28, height()}, false, true);
      canvas.setColor(0xff20343e);
      canvas.roundedRectangle(26, 8, width() - 52, height() - 18, 8);
      canvas.setColor(0xff486675);
      canvas.roundedRectangleBorder(26.5f, 8.5f, width() - 53, height() - 19, 8, 1);
      canvas.setColor(kTrack);
      canvas.roundedRectangle(35, 18, width() - 70, 92, 6);
      canvas.setColor(raw_drag_active_ ? kCyan : kBorder);
      canvas.roundedRectangleBorder(35.5f, 18.5f, width() - 71, 91, 6, 1);
      DrawHeading(canvas, "RAW NINJAM SESSION", 11, kCyan, 26, 27, width() - 52, 18,
                  visage::Font::kCenter);
      DrawText(canvas, "Drop a .ninjam folder here or open one", 10, kTextMuted,
               26, 48, width() - 52, 17, visage::Font::kCenter);
      const auto browse = guideBrowseBounds();
      DrawButton(canvas, "Open .ninjam folder…", browse.x(), browse.y(), browse.width(), browse.height());
      const auto raw = inlineRawLayout();
      drawRawImport(canvas, raw.x(), raw.y(), raw.width(), raw.height());
      return;
    }
    canvas.setColor(kOverlay);
    canvas.fill(0.0f, 0.0f, width(), height());
    const auto card = overlayCardBounds();
    const auto card_x = card.x();
    const auto card_y = card.y();
    const auto card_w = card.width();
    const auto card_h = card.height();
    canvas.setColor(kPanel);
    canvas.roundedRectangle(card_x, card_y, card_w, card_h, 18.0f);
    canvas.setColor(kNativeRack && mode_ == Mode::Recovery ? kBorder
                                                            : mode_ == Mode::Recovery ? kAmber : kCyan);
    canvas.roundedRectangleBorder(card_x + 0.5f, card_y + 0.5f,
                                  card_w - 1.0f, card_h - 1.0f,
                                  18.0f, 1.5f);
    DrawHeading(canvas,
             mode_ == Mode::Recovery ? (show_recovery_results_ ? "Recording recovery" : "Incomplete recordings")
                                     : "RAW NINJAM SESSION EXPORTER",
             17.0f, kText, card_x + 24.0f, card_y + 20.0f,
             card_w - (mode_ == Mode::RawImport ? 254.0f : 100.0f), 26.0f);
    if (mode_ == Mode::RawImport)
      DrawButton(canvas, "Open .ninjam folder…", card_x + card_w - 231.0f,
                 card_y + 16.0f, 141.0f, 30.0f);
    DrawButton(canvas, "CLOSE", card_x + card_w - 82.0f, card_y + 16.0f,
               62.0f, 30.0f);
    if (mode_ == Mode::Recovery) {
      drawRecovery(canvas, card_x, card_y, card_w, card_h);
    } else {
      raw_scroll_y_ = std::min(raw_scroll_y_, rawMaxScroll(card_h));
      canvas.saveState();
      canvas.trimClampBounds(card_x + 1.0f, card_y + 52.0f,
                             card_w - 2.0f, std::max(0.0f, card_h - 66.0f));
      drawRawImport(canvas, card_x, card_y - raw_scroll_y_,
                    card_w, kRawContentHeight);
      canvas.restoreState();
      drawRawScrollBar(canvas, card_x, card_y, card_w, card_h);
    }
  }

  visage::Bounds inlineRawLayout() const { return {8, -6, width() - 16, kInlineHeight}; }

  std::string_view helpAt(visage::Point point) const override {
    if (!inline_raw_) return {};
    const auto raw = inlineRawLayout();
    const float left = raw.x() + 28;
    const float content_width = raw.width() - 56;
    const float export_y = raw.y() + (raw_.active || raw_.succeeded ? 478 : 398);
    return HelpAt(point, {
        {guideBrowseBounds(), "Choose a RAW NINJAM session folder to export."},
        {{35, 18, width() - 70, 92}, "Drop a RAW NINJAM session folder here."},
        {{left, raw.y() + 174, content_width, 38}, "Include tracks recorded from your local sends."},
        {{left, raw.y() + 212, content_width, 36}, "Include tracks recorded from remote participants."},
        {rawFormatBounds(left, raw.y(), content_width), "Choose the bit depth of the exported WAV tracks."},
        {rawFolderBounds(left, raw.y(), content_width), "Choose a destination folder for the exported tracks."},
        {{left, export_y, content_width, 38}, "Export the selected tracks as WAV files."},
    });
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton())
      return;
    if (inline_raw_) {
      if (guideBrowseBounds().contains(event.position))
        browseRawSession();
      else {
        const auto raw = inlineRawLayout();
        handleRawClick(event.position.x, event.position.y, raw.x(), raw.y(), raw.width(), raw.height());
      }
      return;
    }
    const auto card = overlayCardBounds();
    const auto card_x = card.x();
    const auto card_y = card.y();
    const auto card_w = card.width();
    const auto card_h = card.height();
    if (event.position.x >= card_x + card_w - 92.0f &&
        event.position.y >= card_y + 8.0f &&
        event.position.y <= card_y + 56.0f) {
      setVisible(false);
      return;
    }
    if (mode_ == Mode::RawImport &&
        event.position.x >= card_x + card_w - 231.0f &&
        event.position.x < card_x + card_w - 90.0f &&
        event.position.y >= card_y + 8.0f &&
        event.position.y <= card_y + 56.0f) {
      browseRawSession();
      return;
    }
    if (mode_ == Mode::Recovery)
      handleRecoveryClick(event.position.x, event.position.y,
                          card_x, card_y, card_w, card_h);
    else if (event.position.y >= card_y + 52.0f &&
             event.position.y <= card_y + card_h - 14.0f)
      handleRawClick(event.position.x, event.position.y,
                     card_x, card_y - raw_scroll_y_,
                     card_w, kRawContentHeight);
  }

  bool mouseWheel(const visage::MouseEvent& event) override {
    if (inline_raw_) return false;
    const float wheel = event.precise_wheel_delta_y != 0.0f
                            ? event.precise_wheel_delta_y : event.wheel_delta_y;
    if (mode_ == Mode::Recovery) {
      const auto list = recoveryListBounds(overlayCardBounds());
      if (!list.contains(event.position)) return false;
      recovery_scroll_y_ = std::clamp(recovery_scroll_y_ - wheel * 70.0f,
                                      0.0f, recoveryMaxScroll(list));
      redraw();
      return true;
    }
    const float card_y = std::max(12.0f, height() * 0.05f);
    const float card_h = height() - card_y * 2.0f;
    const float maximum = rawMaxScroll(card_h);
    if (maximum <= 0.0f)
      return false;
    const float next =
        std::clamp(raw_scroll_y_ - wheel * 100.0f, 0.0f, maximum);
    if (next == raw_scroll_y_)
      return false;
    raw_scroll_y_ = next;
    redraw();
    return true;
  }

  void mouseDrag(const visage::MouseEvent& event) override {
    if (recovery_scroll_dragging_)
      scrollRecoveryTo(event.position.y, recoveryListBounds(overlayCardBounds()));
  }

  void mouseUp(const visage::MouseEvent&) override {
    recovery_scroll_dragging_ = false;
  }

  bool receivesDragDropFiles() override {
    return mode_ == Mode::RawImport;
  }

  std::string dragDropFileExtensionRegex() override {
    return R"(\.ninjam)";
  }

  void dragFilesEnter(const std::vector<std::string>&) override {
    raw_drag_active_ = true;
    redraw();
  }

  void dragFilesExit() override {
    raw_drag_active_ = false;
    redraw();
  }

  void dropFiles(const std::vector<std::string>& paths) override {
    raw_drag_active_ = false;
    if (paths.size() == 1 && onRawSessionSelected)
      onRawSessionSelected(paths.front());
    redraw();
  }

  void mouseEnter(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Pointing);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

private:
  visage::Bounds overlayCardBounds() const {
    const float inset_x = std::max(12.0f, width() * 0.06f);
    const float inset_y = std::max(12.0f, height() * 0.05f);
    const float available_width = std::max(1.0f, width() - 2 * inset_x);
    const float available_height = std::max(1.0f, height() - 2 * inset_y);
    const bool native_recovery = kNativeRack && mode_ == Mode::Recovery;
    const float card_width = native_recovery ? std::min(available_width, 680.0f) : available_width;
    const float minimum_height = canViewLastRecovery() && captures_.empty() ? 174.0f : 140.0f;
    const float ideal_height = std::clamp(140.0f + recoveryContentHeight(), minimum_height, 546.0f);
    const float card_height = native_recovery ? std::min(available_height, ideal_height)
                                              : available_height;
    return {(width() - card_width) / 2, (height() - card_height) / 2, card_width, card_height};
  }

  void browseRawSession() {
    if (!onBrowseRawSession || !onRawSessionSelected)
      return;
    const std::string selected = onBrowseRawSession();
    if (!selected.empty())
      onRawSessionSelected(selected);
  }

  static constexpr float kRawContentHeight = 520.0f;

  static std::string DurationText(const double seconds) {
    const int total = std::max(0, static_cast<int>(seconds + 0.5));
    const int hours = total / 3600;
    const int minutes = (total / 60) % 60;
    const int remainder = total % 60;
    std::ostringstream text;
    if (hours > 0)
      text << hours << ':';
    text << std::setfill('0') << std::setw(2) << minutes << ':'
         << std::setw(2) << remainder;
    return text.str();
  }

  static constexpr float kCaptureRowHeight = 104.0f;
  static constexpr float kGapRowHeight = 19.0f;
  struct RecoveryResult {
    std::string path;
    std::vector<std::string> gaps;
    bool recovered = false;
    float height() const { return 60.0f + kGapRowHeight * static_cast<float>(gaps.size()); }
  };

  void groupRecoveryResults(const std::vector<std::string>& files,
                            const std::vector<mrninjam::core::StemGap>& gaps) {
    recovery_results_.clear();
    std::unordered_map<std::string, std::size_t> by_path;
    for (const auto& path : files) {
      if (by_path.emplace(path, recovery_results_.size()).second)
        recovery_results_.push_back({path, {}, true});
    }
    for (const auto& gap : gaps) {
      const auto [entry, inserted] = by_path.emplace(gap.output_path, recovery_results_.size());
      if (inserted) recovery_results_.push_back({gap.output_path, {}, false});
      recovery_results_[entry->second].gaps.push_back(mrninjam::core::DescribeStemGap(gap));
    }
  }

  float recoveryContentHeight() const {
    if (!show_recovery_results_) return kCaptureRowHeight * static_cast<float>(captures_.size());
    float height = 0;
    for (const auto& result : visibleRecoveryResults()) height += result.height();
    return height;
  }

  static visage::Bounds recoveryFolderButton(float right, float row_y) {
    return {right - 140.0f, row_y + 10.0f, 100.0f, 28.0f};
  }

  static visage::Bounds recoveryListBounds(const visage::Bounds& card) {
    return {card.x() + 20.0f, card.y() + 82.0f,
            std::max(1.0f, card.width() - 36.0f), std::max(0.0f, card.height() - 138.0f)};
  }

  float recoveryMaxScroll(const visage::Bounds& list) const {
    return std::max(0.0f, recoveryContentHeight() - list.height());
  }

  float recoveryThumbHeight(const visage::Bounds& list) const {
    return std::min(list.height(), std::max(20.0f, list.height() * list.height() /
                                                        recoveryContentHeight()));
  }

  void scrollRecoveryTo(float y, const visage::Bounds& list) {
    const float travel = list.height() - recoveryThumbHeight(list);
    if (travel <= 0.0f) return;
    recovery_scroll_y_ = std::clamp((y - list.y() - recovery_scroll_grab_) / travel,
                                    0.0f, 1.0f) * recoveryMaxScroll(list);
    redraw();
  }

  const std::vector<RecoveryResult>& visibleRecoveryResults() const {
    return show_recovery_history_ ? last_successful_results_ : recovery_results_;
  }

  bool canViewLastRecovery() const {
    return !show_recovery_results_ && !recovery_running_ && !last_successful_results_.empty();
  }

  static visage::Bounds recoveryHistoryButton(const visage::Bounds& card) {
    return {card.x() + 24.0f, card.bottom() - 44.0f, 142.0f, 30.0f};
  }

  static visage::Bounds recoveryFooterButton(const visage::Bounds& card) {
    return {card.right() - 142.0f, card.bottom() - 44.0f, 122.0f, 30.0f};
  }

  float rawMaxScroll(const float card_h) const {
    return std::max(0.0f, kRawContentHeight - card_h);
  }

  void drawRawScrollBar(visage::Canvas& canvas, const float x, const float y,
                        const float w, const float h) const {
    const float maximum = rawMaxScroll(h);
    if (maximum > 0.0f) {
      const float track_y = y + 58.0f;
      const float track_h = std::max(30.0f, h - 78.0f);
      const float viewport_h = std::max(1.0f, h - 66.0f);
      const float thumb_h =
          std::max(28.0f, track_h * viewport_h / kRawContentHeight);
      const float travel = std::max(0.0f, track_h - thumb_h);
      const float thumb_y = track_y + travel * raw_scroll_y_ / maximum;
      canvas.setColor(kTrack);
      canvas.roundedRectangle(x + w - 12.0f, track_y, 5.0f, track_h, 2.5f);
      canvas.setColor(kTextMuted);
      canvas.roundedRectangle(x + w - 12.0f, thumb_y, 5.0f, thumb_h, 2.5f);
    }
    if (raw_drag_active_) {
      canvas.setColor(kCyan);
      canvas.roundedRectangleBorder(x + 8.0f, y + 54.0f, w - 16.0f,
                                    h - 66.0f, 12.0f, 2.0f);
      DrawText(canvas, "DROP RAW NINJAM SESSION", 14.0f, kCyan,
               x + 24.0f, y + h - 52.0f, w - 48.0f, 24.0f);
    }
  }

  void drawRecovery(visage::Canvas& canvas, float x, float y,
                    float w, float h) {
    const visage::Bounds card{x, y, w, h};
    if (!show_recovery_results_ && captures_.empty()) {
      DrawText(canvas, "Nothing to recover in the recording folder.",
               12.0f, kText, x + 24.0f, y + 62.0f, w - 48.0f, 24.0f);
      DrawText(canvas, "Recovery checks for unfinished WAVs and remote stems it can rebuild.",
               10.0f, kTextMuted, x + 24.0f, y + 94.0f, w - 48.0f, 20.0f);
      if (canViewLastRecovery()) {
        const auto history = recoveryHistoryButton(card);
        DrawButton(canvas, "View last recovery", history.x(), history.y(),
                   history.width(), history.height());
      }
      return;
    }
    const auto& result_status = show_recovery_history_ ? last_successful_status_ : recovery_status_;
    DrawText(canvas, show_recovery_results_ ? result_status :
                 "Finalize one take or recover all available files.",
             10.0f, kTextMuted, x + 24.0f, y + 54.0f, w - 48.0f, 20.0f);

    const auto list = recoveryListBounds(card);
    const auto maximum = recoveryMaxScroll(list);
    recovery_scroll_y_ = std::clamp(recovery_scroll_y_, 0.0f, maximum);
    canvas.saveState();
    canvas.trimClampBounds(list.x(), list.y(), list.width(), list.height());
    if (show_recovery_results_) {
      float row_y = list.y() - recovery_scroll_y_;
      for (const auto& result : visibleRecoveryResults()) {
        if (row_y >= list.bottom()) break;
        if (row_y + result.height() > list.y())
          drawRecoveryResult(canvas, result, list, x, w, row_y);
        row_y += result.height();
      }
    }
    const auto capture_count = show_recovery_results_ ? 0 : captures_.size();
    for (std::size_t index = static_cast<std::size_t>(recovery_scroll_y_ / kCaptureRowHeight);
         index < capture_count; ++index) {
      const float row_y = list.y() + static_cast<float>(index) * kCaptureRowHeight - recovery_scroll_y_;
      if (row_y >= list.bottom()) break;
      canvas.setColor(kPanelRaised);
      canvas.roundedRectangle(x + 20.0f, row_y, w - 49.0f, kCaptureRowHeight - 10.0f, 10.0f);
      const auto& item = captures_[index];
      DrawText(canvas, item.file_name, 12.0f, kText,
               x + 34.0f, row_y + 10.0f, w - 250.0f, 20.0f);
      const std::string details =
          (item.channel_count ? DurationText(item.duration_seconds) + "  •  " : "") +
          std::to_string(item.sample_rate) + " Hz  •  " +
          (item.channel_count ? std::to_string(item.channel_count) + " ch  •  " : "") +
          std::to_string(item.bits_per_sample) + "-bit";
      DrawText(canvas, details, 10.0f, kTextMuted,
               x + 34.0f, row_y + 34.0f, w - 250.0f, 18.0f);
      DrawText(canvas, item.validation_message, 9.0f,
               item.recoverable ? kGreen : kRed,
               x + 34.0f, row_y + 56.0f, w - 250.0f, 18.0f);
      if (item.recoverable) {
        DrawButton(canvas, "SHOW", x + w - 215.0f, row_y + 18.0f, 72.0f, 30.0f);
        DrawButton(canvas, "FINALIZE TAKE", x + w - 135.0f, row_y + 18.0f,
                   92.0f, 30.0f, true, kAmber);
      }
    }
    canvas.restoreState();

    if (maximum > 0.0f) {
      const float thumb = recoveryThumbHeight(list);
      canvas.setColor(kTrack);
      canvas.roundedRectangle(list.right() - 8.0f, list.y(), 6.0f, list.height(), 3.0f);
      canvas.setColor(kTextMuted);
      canvas.roundedRectangle(list.right() - 8.0f,
                              list.y() + recovery_scroll_y_ / maximum * (list.height() - thumb),
                              6.0f, thumb, 3.0f);
    }

    const auto button = recoveryFooterButton(card);
    if (show_recovery_results_ && !recovery_running_)
      DrawButton(canvas, captures_.empty() ? "Back to scan" : "Review remaining",
                 button.x(), button.y(), button.width(), button.height());
    if (canViewLastRecovery()) {
      const auto history = recoveryHistoryButton(card);
      DrawButton(canvas, "View last recovery", history.x(), history.y(),
                 history.width(), history.height());
    }
    if (!show_recovery_results_ && std::any_of(captures_.begin(), captures_.end(),
                                                [](const auto& item) { return item.recoverable; }))
      DrawButton(canvas, "RECOVER ALL", button.x(), button.y(), button.width(), button.height(),
                 true, kAmber);
  }

  void drawRecoveryResult(visage::Canvas& canvas, const RecoveryResult& result,
                          const visage::Bounds& list, float x, float w, float y) {
    canvas.setColor(kPanelRaised);
    canvas.roundedRectangle(x + 20.0f, y, w - 49.0f, result.height() - 10.0f, 10.0f);
    const std::filesystem::path file(result.path);
    DrawText(canvas, file.filename().string(), 11.0f, kText,
             x + 34.0f, y + 6.0f, w - 190.0f, 20.0f);
    DrawText(canvas, result.recovered ? file.parent_path().string() : "WAV could not be created.",
             9.0f, kTextMuted, x + 34.0f, y + 25.0f, w - 190.0f, 16.0f);
    if (result.recovered) {
      const auto button = recoveryFolderButton(x + w, y);
      DrawButton(canvas, "OPEN FOLDER", button.x(), button.y(), button.width(), button.height());
    }
    if (result.gaps.empty()) return;
    const float first_y = y + 48.0f;
    canvas.setColor(kAmber);
    canvas.roundedRectangle(x + 36.0f, first_y, 2.0f,
                            kGapRowHeight * static_cast<float>(result.gaps.size()) - 4.0f, 1.0f);
    for (std::size_t i = 0; i < result.gaps.size(); ++i) {
      const float gap_y = first_y + static_cast<float>(i) * kGapRowHeight;
      if (gap_y >= list.bottom()) break;
      if (gap_y + kGapRowHeight > list.y())
        DrawText(canvas, result.gaps[i], 10.0f, kAmber,
                 x + 46.0f, gap_y, w - 90.0f, 16.0f);
    }
  }

  void drawRawImport(visage::Canvas& canvas, float x, float y,
                     float w, float /*h*/) {
    const float left = x + 28.0f;
    const float content_w = w - 56.0f;
    if (!inline_raw_)
      DrawText(canvas, "DROP A .NINJAM SESSION FOLDER HERE, OR USE BROWSE.",
               10.0f, kCyan, left, y + 58.0f, content_w, 20.0f);
    const std::string source = raw_.session_directory.empty() ? "No RAW session selected."
                                                               : raw_.session_directory;
    DrawText(canvas, source, 10, raw_.valid ? kText : kTextMuted,
             left, y + (inline_raw_ ? 121.0f : 82.0f), content_w, 18);
    DrawText(canvas, raw_.validation_message, 10.0f,
             raw_.valid ? (raw_.missing_clip_count > 0 ? kAmber : kGreen) : kRed,
             left, y + (inline_raw_ ? 140.0f : 108.0f), content_w, inline_raw_ ? 16 : 34);
    const std::string summary =
        std::to_string(raw_.track_count) + " tracks  •  " +
        std::to_string(raw_.clip_count) + " clips  •  approx " +
        DurationText(raw_.estimated_duration_seconds);
    DrawText(canvas, summary, 11.0f, kText,
             left, y + (inline_raw_ ? 156.0f : 146.0f), content_w, 20.0f);
    drawRawOption(canvas, "LOCAL TRACKS", raw_options_.include_local_tracks,
                  left, y + 182.0f);
    drawRawOption(canvas, "REMOTE TRACKS", raw_options_.include_remote_tracks,
                  left, y + 218.0f);
    DrawText(canvas, "WAV FORMAT", 9.0f, kTextMuted,
             left, y + 262.0f, 100.0f, 16.0f);
    const auto format = std::to_string(raw_options_.bits_per_sample) +
        (raw_options_.bits_per_sample == 32 ? "-bit float" : "-bit PCM");
    const auto format_bounds = rawFormatBounds(left, y, content_w);
    if (inline_raw_)
      DrawDropdown(canvas, format, format_bounds.x(), format_bounds.y(),
                   format_bounds.width(), format_bounds.height());
    else
      DrawButton(canvas, format, format_bounds.x(), format_bounds.y(),
                 format_bounds.width(), format_bounds.height());
    DrawText(canvas, "OUTPUT FOLDER", 9, kTextMuted, left, y + 328, 100, 16);
    const auto folder = rawFolderBounds(left, y, content_w);
    const float path_width = folder.x() - left - 8;
    canvas.setColor(kTrack);
    canvas.roundedRectangle(left, folder.y(), path_width, folder.height(), 6);
    if (inline_raw_) {
      canvas.setColor(kBorder);
      canvas.roundedRectangleBorder(left + .5f, folder.y() + .5f, path_width - 1,
                                    folder.height() - 1, 6, 1);
    }
    DrawText(canvas,
             raw_options_.output_directory.empty() ? "Default recordings folder" : raw_options_.output_directory,
             10, kTextMuted, left + 8, folder.y(), path_width - 16, folder.height());
    if (inline_raw_)
      DrawFolderButton(canvas, folder.x(), folder.y(), folder.width(), folder.height(), true);
    else
      DrawButton(canvas, "FOLDER", folder.x(), folder.y(), folder.width(), folder.height());
    if (raw_.active) {
      const std::string progress =
          "Track " + std::to_string(raw_.tracks_completed) + " / " +
          std::to_string(raw_.tracks_total) + "  •  clips " +
          std::to_string(raw_.clips_completed) + " / " +
          std::to_string(raw_.clips_total);
      DrawText(canvas, progress, 11.0f, kCyan,
               left, y + 404.0f, content_w, 20.0f);
      const auto elapsed_seconds = raw_.elapsed_milliseconds / 1000;
      const std::string activity =
          raw_.current_track_name + "  •  " +
          std::to_string(elapsed_seconds / 60) + "m " +
          std::to_string(elapsed_seconds % 60) + "s  •  skipped " +
          std::to_string(raw_.skipped_clip_count);
      DrawText(canvas, activity, 10.0f, kTextMuted,
               left, y + 428.0f, content_w, 20.0f);
      if (!raw_.output_directory.empty())
        DrawText(canvas, "Writing to " + raw_.output_directory, 9.0f,
                 kTextMuted, left, y + 452.0f, content_w, 20.0f);
    } else if (raw_.succeeded) {
      DrawText(canvas,
               raw_.partial ? "Export finished with gaps. See Stem gaps.txt in the export folder."
                            : "Export finished successfully.",
               11.0f, raw_.partial ? kAmber : kGreen,
               left, y + 404.0f, content_w, 24.0f);
      if (!raw_.output_directory.empty())
        DrawText(canvas, raw_.output_directory, 9.0f, kTextMuted,
                 left, y + 430.0f, content_w, 20.0f);
    }
    const float export_y =
        (raw_.active || raw_.succeeded) ? y + 478.0f : y + 398.0f;
    DrawButton(canvas, raw_.active ? "EXPORTING…" : "EXPORT WAV STEMS",
               left, export_y, content_w, 38.0f,
               raw_.active, kCyan,
               raw_.valid && !raw_.active &&
                   (raw_options_.include_local_tracks ||
                    raw_options_.include_remote_tracks));
  }

  void drawRawOption(visage::Canvas& canvas, const std::string& label,
                     const bool value, const float x, const float y) {
    DrawToggle(canvas, value, x, y);
    DrawText(canvas, label, 10.0f, value ? kText : kTextMuted,
             x + 44.0f, y, 260.0f, 20.0f);
  }

  void handleRecoveryClick(float px, float py, float x, float y,
                           float w, float h) {
    const visage::Bounds card{x, y, w, h};
    const visage::Point point{px, py};
    if (canViewLastRecovery() && recoveryHistoryButton(card).contains(point)) {
      show_recovery_results_ = true;
      show_recovery_history_ = true;
      recovery_scroll_y_ = 0.0f;
      redraw();
      return;
    }
    if (recoveryFooterButton(card).contains(point)) {
      if (show_recovery_results_ && !recovery_running_) {
        show_recovery_results_ = false;
        show_recovery_history_ = false;
        recovery_scroll_y_ = 0.0f;
        redraw();
      } else if (!show_recovery_results_ && onFinalizeRecovery &&
                 std::any_of(captures_.begin(), captures_.end(),
                             [](const auto& item) { return item.recoverable; })) {
        onFinalizeRecovery({});
      }
      return;
    }
    const auto list = recoveryListBounds(card);
    if (!list.contains(point)) return;
    const auto maximum = recoveryMaxScroll(list);
    if (maximum > 0.0f && px >= list.right() - 12.0f) {
      const float thumb = recoveryThumbHeight(list);
      const float thumb_y = list.y() + recovery_scroll_y_ / maximum * (list.height() - thumb);
      recovery_scroll_grab_ = py >= thumb_y && py <= thumb_y + thumb
          ? py - thumb_y : thumb / 2.0f;
      recovery_scroll_dragging_ = true;
      scrollRecoveryTo(py, list);
      return;
    }
    if (show_recovery_results_) {
      if (!onRevealFile) return;
      float row_y = list.y() - recovery_scroll_y_;
      for (const auto& result : visibleRecoveryResults()) {
        if (row_y > py) break;
        if (result.recovered && recoveryFolderButton(x + w, row_y).contains(point)) {
          onRevealFile(result.path);
          return;
        }
        row_y += result.height();
      }
      return;
    }
    const float offset = py - list.y() + recovery_scroll_y_;
    const auto index = static_cast<std::size_t>(offset / kCaptureRowHeight);
    const float row_y = list.y() + static_cast<float>(index) * kCaptureRowHeight - recovery_scroll_y_;
    if (index >= captures_.size() || !captures_[index].recoverable) return;
    const auto& item = captures_[index];
    if (onRevealFile && visage::Bounds{x + w - 215.0f, row_y + 18.0f, 72.0f, 30.0f}.contains(point))
      onRevealFile(item.proposed_final_file_path);
    if (onFinalizeRecovery && visage::Bounds{x + w - 135.0f, row_y + 18.0f, 92.0f, 30.0f}.contains(point))
      onFinalizeRecovery(item.partial_file_path);
  }

  visage::Bounds rawFormatBounds(float left, float y, float width) const {
    return {left, y + 282, inline_raw_ ? width : 160.0f, 32};
  }

  visage::Bounds rawFolderBounds(float left, float y, float width) const {
    const float button_width = inline_raw_ ? 36.0f : 80.0f;
    return {left + width - button_width, y + 348, button_width, 34};
  }

  void handleRawClick(float px, float py, float x, float y,
                      float w, float /*h*/) {
    const float left = x + 28.0f;
    const float content_w = w - 56.0f;
    if (px >= left && px <= left + 300.0f) {
      if (py >= y + 174.0f && py < y + 212.0f)
        raw_options_.include_local_tracks = !raw_options_.include_local_tracks;
      else if (py >= y + 212.0f && py < y + 248.0f)
        raw_options_.include_remote_tracks = !raw_options_.include_remote_tracks;
      else if (rawFormatBounds(left, y, content_w).contains({px, py})) {
        visage::PopupMenu menu;
        for (int bits : {16, 24, 32})
          menu.addOption(bits, std::to_string(bits) +
                                   (bits == 32 ? "-bit float" : "-bit PCM"))
              .select(bits == raw_options_.bits_per_sample);
        menu.onSelection() += [this](int bits) {
          raw_options_.bits_per_sample = bits;
          redraw();
        };
        menu.show(this, {left, y + 314.0f});
        return;
      }
      redraw();
    }
    if (rawFolderBounds(left, y, content_w).contains({px, py})) {
      if (onBrowseOutput) {
        const std::string selected =
            onBrowseOutput(raw_options_.output_directory);
        if (!selected.empty())
          raw_options_.output_directory = selected;
      }
      redraw();
      return;
    }
    const float export_y =
        (raw_.active || raw_.succeeded) ? y + 478.0f : y + 398.0f;
    if (py >= export_y - 8.0f && py <= export_y + 46.0f &&
        px >= left && px <= left + content_w && !raw_.active &&
        raw_.valid &&
        (raw_options_.include_local_tracks ||
         raw_options_.include_remote_tracks)) {
      if (onExportRaw)
        onExportRaw(raw_options_);
    }
  }

  Mode mode_ = Mode::Recovery;
  std::vector<IncompleteCaptureUiState> captures_;
  RawSessionImportUiState raw_;
  RawExportUiOptions raw_options_;
  std::vector<std::string> recovered_files_;
  std::vector<mrninjam::core::StemGap> recovery_gaps_;
  std::vector<RecoveryResult> recovery_results_;
  std::vector<RecoveryResult> last_successful_results_;
  std::string last_successful_status_;
  bool show_recovery_history_ = false;
  std::string recovery_status_;
  float recovery_scroll_y_ = 0.0f;
  float recovery_scroll_grab_ = 0.0f;
  bool recovery_scroll_dragging_ = false;
  bool recovery_running_ = false;
  bool show_recovery_results_ = false;
  float raw_scroll_y_ = 0.0f;
  bool raw_drag_active_ = false;
  bool inline_raw_ = false;
};

// Embedded plugin hosts can reserve Space as a transport shortcut. Visage
// normally receives text input before the key callback, but a host may only
// deliver the Space key callback. Supply the missing character without
// duplicating it when the normal text-input callback already ran.
class ChatTextEditor : public visage::TextEditor {
public:
  using visage::TextEditor::TextEditor;

  void textInput(const std::string& text) override {
    received_space_text_input_ = text == " ";
    visage::TextEditor::textInput(text);
  }

  bool keyPress(const visage::KeyEvent& key) override {
    if (key.keyCode() == visage::KeyCode::Space && key.modifierMask() == 0) {
      if (!received_space_text_input_)
        insertTextAtCaret(" ");
      received_space_text_input_ = false;
      return true;
    }
    received_space_text_input_ = false;
    return visage::TextEditor::keyPress(key);
  }

private:
  bool received_space_text_input_ = false;
};

class ChatFeedContent : public visage::Frame {
public:
  ChatFeedContent() : Frame("chat-feed-content") {
    setIgnoresMouseEvents(true, true);
  }

  void setText(const std::string& value) {
    value_ = value;
    rebuildLines();
    redraw();
  }

  void setFontSizeIndex(int index) {
    font_size_index_ = std::clamp(index, 0, 2);
    rebuildLines();
    redraw();
  }

  float requiredHeight(float available_width) const {
    float height = 8.0f;
    for (const auto& line : lines_)
      height += lineHeight(line.value, available_width);
    return std::max(28.0f, height + 4.0f);
  }

  void draw(visage::Canvas& canvas) override {
    float y = 4.0f;
    for (auto& line : lines_) {
      const float line_height = lineHeight(line.value, width());
      canvas.setColor(line.color);
      canvas.text(&line.text, 8.0f, y, std::max(20.0f, width() - 18.0f),
                  line_height);
      y += line_height;
    }
  }

private:
  struct StyledLine {
    std::string value;
    visage::Text text;
    unsigned int color = kTextMuted;
  };

  float fontSize() const {
    return ChatFontSize(font_size_index_);
  }

  float lineHeight(const std::string& value, float available_width) const {
    const float text_width = std::max(20.0f, available_width - 18.0f);
    const float average_character_width = fontSize() * 0.56f;
    const std::size_t characters_per_line = static_cast<std::size_t>(
        std::max(12.0f, std::floor(text_width / average_character_width)));
    const std::size_t visual_lines = std::max<std::size_t>(
        1, (value.size() + characters_per_line - 1) / characters_per_line);
    return static_cast<float>(visual_lines) * (fontSize() + 5.0f);
  }

  static bool IsServerMessage(const std::string& line) {
    return line.rfind("***", 0) == 0 || line.rfind("Topic is:", 0) == 0 ||
           line.rfind("Welcome", 0) == 0 ||
           line.find("joined the server") != std::string::npos ||
           line.find("left the server") != std::string::npos;
  }

  static unsigned int ParticipantColor(const std::string& line) {
    if (IsServerMessage(line))
      return kTextMuted;
    const std::size_t separator = line.find(':');
    if (separator == std::string::npos || separator == 0)
      return kTextMuted;
    const std::string participant = line.substr(0, separator);
    std::uint32_t hash = 2166136261u;
    for (char character : participant) {
      hash ^= static_cast<unsigned char>(character);
      hash *= 16777619u;
    }
    constexpr std::array<unsigned int, 5> palette{
        kCyan, kGreen, kYellow, kMeterOrange, kAmber};
    return BlendColor(palette[hash % palette.size()], kText, 0.18f);
  }

  void rebuildLines() {
    lines_.clear();
    std::size_t line_start = 0;
    do {
      const std::size_t line_end = value_.find('\n', line_start);
      const std::string line =
          value_.substr(line_start, line_end == std::string::npos
                                        ? std::string::npos
                                        : line_end - line_start);
      StyledLine styled;
      styled.value = line;
      styled.text.setText(line);
      styled.text.setFont(Font(fontSize()));
      styled.text.setJustification(visage::Font::kTopLeft);
      styled.text.setMultiLine(true);
      styled.color = ParticipantColor(line);
      lines_.push_back(std::move(styled));
      if (line_end == std::string::npos)
        break;
      line_start = line_end + 1;
    } while (line_start <= value_.size());
  }

  std::vector<StyledLine> lines_;
  std::string value_;
  int font_size_index_ = 1;
};

class ChatPanel : public visage::Frame, public ControlHelp {
public:
  const visage::Frame& guideMessageField() const { return editor_; }

  ChatPanel() : Frame("chat-panel") {
    layout().setFlexGrow(0.20f);
    feed_scroll_.addScrolledChild(feed_content_);
    addChild(feed_scroll_);
    editor_.setDefaultText("Type a message…");
    StyleTextField(editor_, 11);
    editor_.onEnterKey() += [this] { send(); };
    addChild(editor_);
  }

  std::function<bool(const std::string&)> onSend;
  std::function<void(bool)> onCollapsedChanged;
  std::function<void(int)> onFontSizeChanged;

  void setReaperKeyboardHint(bool visible) {
    show_reaper_keyboard_hint_ = visible;
    resized();
    redraw();
  }

  void setCollapsed(bool value) {
    collapsed_ = value;
    layout().setHeight(collapsed_ ? 56_px : visage::Dimension{});
    layout().setFlexGrow(collapsed_ ? 0.0f : 0.20f);
    if (parent()) parent()->computeLayout();
    resized();
    redraw();
  }

  void setFontSizeIndex(int value) {
    font_size_index_ = std::clamp(value, 0, 2);
    feed_content_.setFontSizeIndex(font_size_index_);
    layoutFeed(false, feed_scroll_.yPosition());
    redraw();
  }

  void setState(const SessionUiState& state) {
    feed_ = state.session_feed_text;
    const float old_position = feed_scroll_.yPosition();
    const float old_max = std::max(0.0f,
                                   feed_scroll_.scrollableHeight() - feed_scroll_.height());
    const bool follow_latest = old_position >= old_max - 4.0f;
    feed_content_.setText(feed_.empty() ? "No session messages yet" : feed_);
    layoutFeed(follow_latest, old_position);
    send_enabled_ = state.chat_send_enabled;
    editor_.setActive(send_enabled_);
    redraw();
  }

  void resized() override {
    if (kNativeRack) {
      const float compose_y = rackComposeY();
      const float feed_y = 29.0f;
      feed_scroll_.setBounds(9, feed_y, std::max(0.0f, width() - 18),
                             std::max(0.0f, compose_y - feed_y - 5));
      editor_.setBounds(9, compose_y, std::max(0.0f, width() - 73), rackComposeHeight());
      editor_.setVisible(height() >= 42);
      feed_scroll_.setVisible(height() >= 77);
      layoutFeed(true, feed_scroll_.yPosition());
      return;
    }
    const bool show_hint = show_reaper_keyboard_hint_ && !collapsed_ && height() >= 140.0f;
    const float compose_y = height() - (show_hint ? 56.0f : 42.0f);
    feed_scroll_.setBounds(18.0f, 42.0f, std::max(40.0f, width() - 36.0f),
                           std::max(20.0f, compose_y - 50.0f));
    editor_.setBounds(18.0f, compose_y, std::max(40.0f, width() - 96.0f), 30.0f);
    const bool show_compose = !collapsed_ && height() >= 90.0f;
    const bool show_feed = !collapsed_ && height() >= 140.0f;
    editor_.setVisible(show_compose);
    feed_scroll_.setVisible(show_feed);
    layoutFeed(true, feed_scroll_.yPosition());
  }

  void draw(visage::Canvas& canvas) override {
    if (kNativeRack) {
      const float compose_y = rackComposeY();
      canvas.setColor(kPanelRaised);
      canvas.roundedRectangle(0, 0, width(), height(), 8);
      DrawHeading(canvas, "CHAT", 10, kTextMuted, 9, 3, width() - 90, 22);
      DrawDropdown(canvas, std::string("TEXT ") + "SML"[font_size_index_],
                   width() - 76, 4, 67, 20);
      DrawButton(canvas, "SEND", width() - 57, compose_y, 48, rackComposeHeight(),
                 false, kGreen, send_enabled_);
      if (rackShowHostHint())
        DrawText(canvas, "REAPER: use Shift+Space to type a space", 8, kTextMuted,
                 9, height() - 16, width() - 18, 13);
      return;
    }
    canvas.setColor(collapsed_ ? BlendColor(kPanel, kCyan, 0.06f) : kPanel);
    canvas.roundedRectangle(0.0f, 0.0f, width(), height(), 16.0f);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1.0f, height() - 1.0f,
                                  16.0f, 1.0f);
    canvas.setColor(kCyan);
    DrawDisclosureTriangle(canvas, 26.0f, 25.0f, !collapsed_, 5.0f);
    DrawText(canvas, "CHAT", 18.0f, kText, 38.0f, 12.0f,
             width() - 56.0f, 26.0f);
    if (collapsed_) {
      const std::size_t last_line = feed_.find_last_of('\n');
      const std::string latest =
          feed_.empty() ? "No session messages yet"
                        : feed_.substr(last_line == std::string::npos ? 0 : last_line + 1);
      if (width() >= 340.0f)
        DrawText(canvas, latest, ChatFontSize(font_size_index_), kTextMuted,
                 118.0f, 13.0f,
                 width() - 204.0f, 20.0f);
      DrawButton(canvas, "SEND", width() - 68.0f, 15.0f, 50.0f, 28.0f,
                 false, kCyan, send_enabled_);
      return;
    }
    if (showFontControl())
      DrawButton(canvas, std::string("TEXT ") + "SML"[font_size_index_] + " ▾",
                 width() - 98.0f, 8.0f, 80.0f, 28.0f);
    if (height() < 140.0f) {
      const float compose_y = height() - 38.0f;
      const std::size_t last_line = feed_.find_last_of('\n');
      DrawText(canvas,
               feed_.empty() ? "No session messages yet"
                             : feed_.substr(last_line == std::string::npos ? 0 : last_line + 1),
               ChatFontSize(font_size_index_), kTextMuted,
               18.0f, 39.0f, width() - 100.0f,
               std::max(16.0f, compose_y - 42.0f));
      DrawButton(canvas, "SEND", width() - 68.0f, compose_y, 50.0f, 28.0f,
                 false, kCyan, send_enabled_);
      return;
    }
    const float compose_y = std::max(92.0f, height() - 42.0f);
    const float adjusted_compose_y = show_reaper_keyboard_hint_ ? compose_y - 14.0f : compose_y;
    DrawButton(canvas, "SEND", width() - 68.0f, adjusted_compose_y, 50.0f, 30.0f,
               false, kCyan, send_enabled_);
    if (show_reaper_keyboard_hint_) {
      DrawText(canvas, "REAPER: use Shift+Space to type a space", 9.0f, kTextMuted,
               18.0f, height() - 18.0f, width() - 36.0f, 12.0f);
    }
  }

  std::string_view helpAt(visage::Point point) const override {
    return HelpAt(point, {
        {editor_.bounds(), "Type a message for the room. Press Enter to send it."},
        {{width() - 76, 4, 67, 20}, "Change the size of the chat text."},
        {{width() - 57, rackComposeY(), 48, rackComposeHeight()}, "Send the message to the room."},
    });
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (kNativeRack) {
      if (!event.isLeftButton()) return;
      if (event.position.x >= width() - 76 && event.position.y <= 26) showFontMenu();
      else if (event.position.x >= width() - 57 && event.position.y >= rackComposeY() &&
               event.position.y <= rackComposeY() + rackComposeHeight()) send();
      return;
    }
    if (event.isLeftButton() && showFontControl() &&
        event.position.x >= width() - 110.0f &&
        event.position.y <= 42.0f) {
      showFontMenu();
      return;
    }
    if (event.isLeftButton() && event.position.y < 42.0f &&
        (event.repeatClickCount() == 2 || event.position.x <= 36.0f)) {
      setCollapsed(!collapsed_);
      if (onCollapsedChanged) onCollapsedChanged(collapsed_);
      return;
    }
    if (event.isLeftButton() && event.position.x > width() - 82.0f &&
        event.position.y > height() - 56.0f) {
      send();
    }
  }

  void mouseMove(const visage::MouseEvent& event) override {
    const bool header_control = !kNativeRack && event.position.y < 42.0f && event.position.x <= 36.0f;
    const bool font_control = showFontControl() &&
                              event.position.y < 42.0f &&
                              event.position.x >= width() - 110.0f;
    const bool send_control = send_enabled_ &&
                              event.position.x > width() - 82.0f &&
                              event.position.y > height() - 56.0f;
    setCursorStyle(header_control || font_control || send_control
                       ? visage::MouseCursor::Pointing
                       : visage::MouseCursor::Arrow);
  }

  void mouseExit(const visage::MouseEvent&) override {
    setCursorStyle(visage::MouseCursor::Arrow);
  }

private:
  bool rackShowHostHint() const { return show_reaper_keyboard_hint_ && height() >= 130; }
  float rackComposeHeight() const { return height() < 70 ? 20.0f : 27.0f; }
  float rackComposeY() const {
    if (height() < 70) return std::max(22.0f, height() - 23.0f);
    return std::max(26.0f, height() - (rackShowHostHint() ? 49.0f : 35.0f));
  }

  bool showFontControl() const {
    return !collapsed_ && width() >= 360.0f && height() >= 80.0f;
  }

  void showFontMenu() {
    visage::PopupMenu menu;
    constexpr std::array<const char*, 3> labels{"Small", "Medium", "Large"};
    for (int index = 0; index < 3; ++index)
      menu.addOption(index + 1, labels[static_cast<std::size_t>(index)])
          .select(index == font_size_index_);
    menu.onSelection() += [this](int id) {
      setFontSizeIndex(id - 1);
      if (onFontSizeChanged)
        onFontSizeChanged(font_size_index_);
    };
    menu.show(this, {width() - (kNativeRack ? 76.0f : 98.0f), kNativeRack ? 24.0f : 36.0f});
  }

  void layoutFeed(bool follow_latest, float previous_position) {
    if (feed_scroll_.width() <= 0.0f || feed_scroll_.height() <= 0.0f)
      return;
    const float content_height = feed_content_.requiredHeight(feed_scroll_.width());
    feed_content_.setBounds(0.0f, 0.0f, feed_scroll_.width(), content_height);
    feed_scroll_.setScrollableHeight(content_height, feed_scroll_.height());
    const float maximum = std::max(0.0f, content_height - feed_scroll_.height());
    feed_scroll_.setYPosition(follow_latest ? maximum
                                            : std::clamp(previous_position, 0.0f, maximum));
  }

  void send() {
    const std::string text = editor_.text().toUtf8();
    if (send_enabled_ && !text.empty() && onSend && onSend(text))
      editor_.setText("");
    editor_.requestKeyboardFocus();
  }
  ChatTextEditor editor_{"session-chat-compose"};
  RackVerticalScroll feed_scroll_{"chat-feed-scroll"};
  ChatFeedContent feed_content_;
  std::string feed_;
  bool send_enabled_ = false;
  bool show_reaper_keyboard_hint_ = false;
  bool collapsed_ = false;
  int font_size_index_ = 1;
};

class TimingVotePane : public visage::Frame, public ControlHelp {
public:
  TimingVotePane() : Frame("timing-vote") {
    for (auto* editor : {&bpm_, &bpi_}) {
      StyleTextField(*editor, 11, 7);
      editor->setNumberEntry();
      editor->onEnterKey() += [this] { vote(); };
      addChild(*editor);
    }
  }

  std::function<bool(double, int)> onVote;

  void setState(const SessionUiState& state) {
    const bool connected = state.timing_vote_enabled;
    if (!connected) synced_ = false;
    if (!initialized_ || state.replace_form_fields ||
        (connected && state.timing_proposal_synced && !synced_)) {
      std::ostringstream text;
      text << std::fixed << std::setprecision(1) << state.target_bpm;
      bpm_.setText(text.str());
      bpi_.setText(std::to_string(state.target_bpi));
      initialized_ = true;
      synced_ = connected && state.timing_proposal_synced;
    }
    if (enabled_ != connected) feedback_.clear();
    enabled_ = connected;
    bpm_.setActive(enabled_);
    bpi_.setActive(enabled_);
    current_ = state.actual_bpm_text + " BPM · " + state.actual_bpi_text + " BPI";
    unavailable_ = state.timing_vote_unavailable_text;
    redraw();
  }

  void resized() override {
    bpm_.setBounds(9, fieldY(), fieldWidth(), 24);
    bpi_.setBounds(15 + fieldWidth(), fieldY(), fieldWidth(), 24);
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(kPanelRaised);
    canvas.roundedRectangle(0, 0, width(), height(), 8);
    DrawHeading(canvas, "VOTE", 11, kTextMuted, 9, 4, 45, 19);
    DrawText(canvas, current_, 10, kText, 55, 4, width() - 64, 19, visage::Font::kRight);
    DrawText(canvas, "NEW BPM", 9, kTextMuted, 9, fieldY() - 15, fieldWidth(), 15);
    DrawText(canvas, "NEW BPI", 9, kTextMuted, 15 + fieldWidth(), fieldY() - 15, fieldWidth(), 15);
    DrawButton(canvas, "Vote for Timing", width() - 111, fieldY(), 102, 24, true,
               0xffd19cda, enabled_);
    const auto& message = enabled_ ? feedback_ : unavailable_;
    DrawText(canvas, message, 9, kTextMuted, 9, 69, width() - 18, 15);
  }

  std::string_view helpAt(visage::Point point) const override {
    return HelpAt(point, {
        {bpm_.bounds(), "Enter the proposed tempo in beats per minute."},
        {bpi_.bounds(), "Enter the proposed number of beats per interval."},
        {{width() - 111, fieldY(), 102, 24}, "Submit the proposed timing to the room."},
    });
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (event.isLeftButton() && visage::Bounds(width() - 111, fieldY(), 102, 24).contains(event.position))
      vote();
  }

  bool validateVote() {
    const auto previous_handler = onVote;
    const auto previous_bpm = bpm_.text();
    const auto previous_bpi = bpi_.text();
    const bool previous_enabled = enabled_;
    const auto previous_feedback = feedback_;
    int count = 0;
    onVote = [&](double bpm, int bpi) {
      if (bpm == 126.5 && bpi == 12) ++count;
      return true;
    };
    bpm_.setText("126.5");
    bpi_.setText("12");
    enabled_ = false;
    vote();
    enabled_ = true;
    vote();
    onVote = previous_handler;
    bpm_.setText(previous_bpm);
    bpi_.setText(previous_bpi);
    enabled_ = previous_enabled;
    feedback_ = previous_feedback;
    return count == 1;
  }

private:
  float fieldY() const { return height() < 80 ? 35.0f : 43.0f; }
  float fieldWidth() const { return std::max(0.0f, (width() - 129) / 2); }

  void vote() {
    if (!enabled_ || !onVote) return;
    try {
      const auto bpm_text = bpm_.text().toUtf8();
      const auto bpi_text = bpi_.text().toUtf8();
      std::size_t bpm_end = 0;
      std::size_t bpi_end = 0;
      const double bpm = std::stod(bpm_text, &bpm_end);
      const int bpi = std::stoi(bpi_text, &bpi_end);
      if (bpm_end != bpm_text.size() || bpi_end != bpi_text.size() ||
          bpm < 40 || bpm > 300 || !std::isfinite(bpm) || bpi < 2 || bpi > 64) {
        feedback_ = "Use 40–300 BPM and 2–64 BPI.";
      } else {
        feedback_ = onVote(bpm, bpi) ? "Vote queued." : "Vote could not be sent.";
      }
    } catch (const std::exception&) {
      feedback_ = "Enter a BPM and BPI.";
    }
    redraw();
  }

  visage::TextEditor bpm_{"vote-bpm"};
  visage::TextEditor bpi_{"vote-bpi"};
  std::string current_;
  std::string unavailable_;
  std::string feedback_;
  bool initialized_ = false;
  bool synced_ = false;
  bool enabled_ = false;
};

class ChatVotePanel : public RackVerticalScroll {
public:
  enum View : std::size_t { Beat, Vote, Chat };

  ChatVotePanel() : RackVerticalScroll("chat-vote") {
    addScrolledChild(body_);
    beat_.setBeatGuide();
    body_.addChild(beat_);
    body_.addChild(vote);
    divider_.onCommit = [this](float share) { if (onSplitChanged) onSplitChanged(share); };
    body_.addChild(divider_);
  }

  void attachChat(ChatPanel& chat) {
    chat_ = &chat;
    body_.addChild(chat);
  }

  std::function<void(float)> onSplitChanged;

  void setLayout(int mask, float fraction) {
    for (std::size_t view = 0; view < views_.size(); ++view)
      views_[view] = (mask & (1 << view)) != 0;
    fraction_ = std::clamp(fraction, 0.15f, 0.80f);
    resized();
  }

  int viewMask() const {
    int result = 0;
    for (std::size_t view = 0; view < views_.size(); ++view)
      if (views_[view]) result |= 1 << view;
    return result;
  }

  bool validLayout() const {
    if (!isVisible() || height() <= 0) return true;
    return (!views_[Vote] || vote.bottom() <= body_.height() + 0.5f) &&
           (!views_[Chat] || !chat_ || (chat_->bottom() <= body_.height() + 0.5f &&
                                      chat_->height() >= 48.0f)) &&
           viewMask() != 0;
  }

  const visage::Frame& guideBeat() const { return beat_; }

  bool isViewActive(std::size_t view) const { return views_[view]; }

  bool toggle(std::size_t view) {
    if (views_[view] && std::count(views_.begin(), views_.end(), true) == 1)
      return false;
    views_[view] = !views_[view];
    resized();
    redraw();
    return true;
  }

  void setState(const SessionUiState& state) {
    beat_.setState(state);
    vote.setState(state);
  }

  void resized() override {
    RackVerticalScroll::resized();
    if (!chat_) return;
    constexpr float padding = 9;
    constexpr float gap = 5;
    const float width = std::max(0.0f, this->width() - 2 * padding);
    const float viewport_room = std::max(0.0f, height() - 2 * padding);
    const bool beat = views_[Beat];
    const bool voting = views_[Vote];
    const bool chat = views_[Chat];
    const bool show_divider = chat && (beat || voting);
    const float vote_height = voting ? (viewport_room < 225 ? 64.0f : 86.0f) : 0.0f;
    const float vote_gap = voting && (beat || chat) ? gap : 0.0f;
    const float divider_height = show_divider ? 9.0f : 0.0f;
    const float minimum = vote_height + vote_gap + divider_height +
                          (beat ? 20.0f : 0.0f) + (chat ? 48.0f : 0.0f);
    const float room = std::max(viewport_room, minimum);
    const float content_height = room + 2 * padding;
    body_.setBounds(0, 0, this->width(), content_height);
    setScrollableHeight(content_height, height());
    const float flexible = std::max(0.0f, room - vote_height - vote_gap - divider_height);
    const float beat_height = !beat ? 0.0f : !chat ? flexible :
        std::clamp(flexible * fraction_, std::min(20.0f, flexible),
                   std::max(std::min(20.0f, flexible), flexible - 69.0f));
    float y = padding;
    beat_.setVisible(beat);
    beat_.setBounds(padding, y, width, beat_height);
    if (beat) y += beat_height + (voting ? gap : 0.0f);
    vote.setVisible(voting);
    vote.setBounds(padding, y, width, vote_height);
    if (voting) y += vote_height + (!beat && chat ? gap : 0.0f);
    if (show_divider && !beat)
      y += std::clamp(room * fraction_ - vote_height, 0.0f, std::max(0.0f, flexible - 69.0f));
    divider_.setVisible(show_divider);
    divider_.setBounds(padding, y, width, divider_height);
    y += divider_height;
    chat_->setVisible(chat);
    chat_->setBounds(padding, y, width, chat ? std::max(0.0f, padding + room - y) : 0);
  }

  TimingVotePane vote;

private:
  visage::Frame body_{"chat-vote-content"};
  IntervalDisplay beat_;
  float fraction_ = 0.55f;
  VerticalSplitGrip divider_{"beat-chat-divider", *this, fraction_, 0.15f, 0.80f};
  ChatPanel* chat_ = nullptr;
  std::array<bool, 3> views_{false, true, true};
};

bool Contains(const visage::Frame& parent, const visage::Frame& child) {
  constexpr float tolerance = 1.0f;
  const auto bounds = parent.relativeBounds(&child);
  return bounds.x() >= -tolerance && bounds.y() >= -tolerance &&
         bounds.right() <= parent.width() + tolerance &&
         bounds.bottom() <= parent.height() + tolerance;
}

bool Overlaps(const visage::Frame& first, const visage::Frame& second) {
  return first.x() < second.right() && first.right() > second.x() &&
         first.y() < second.bottom() && first.bottom() > second.y();
}

enum class CompactFocus { None, Session, Recording };

}  // namespace

constexpr unsigned int kGuideAccent = 0xffa0d690;
constexpr unsigned int kGuideJump = 0xff76f69d;
constexpr unsigned int kGuideLink = 0xffcea9f4;

class TutorialHighlight : public visage::Frame, public visage::EventTimer {
public:
  TutorialHighlight() : Frame("tutorial-control-highlight") {
    setOnTop(true);
    setIgnoresMouseEvents(true, false);
  }

  void show(std::function<visage::Bounds()> bounds) {
    target_ = std::move(bounds);
    expires_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(2400);
    setVisible(true);
    timerCallback();
    startTimer(33);
  }

  void clear() {
    stopTimer();
    target_ = {};
    setVisible(false);
    outline_ = {};
  }

  visage::Bounds outline() const { return outline_; }

  void timerCallback() override {
    if (!target_ || std::chrono::steady_clock::now() >= expires_) {
      clear();
      return;
    }
    const auto next = target_();
    if (next == outline_) return;
    outline_ = next;
    redraw();
  }

  void draw(visage::Canvas& canvas) override {
    if (outline_.width() < 2 || outline_.height() < 2) return;
    canvas.setColor(kGuideJump);
    canvas.roundedRectangleBorder(outline_.x(), outline_.y(), outline_.width(),
                                  outline_.height(), 6, 2);
  }

private:
  std::function<visage::Bounds()> target_;
  std::chrono::steady_clock::time_point expires_;
  visage::Bounds outline_;
};

class TutorialPanel : public visage::Frame, public ControlHelp {
public:
  TutorialPanel() : Frame("tutorial-document") {
    addChild(scroll_);
    scroll_.addScrolledChild(document_);
    scroll_.setScrollBarRounding(3);
    addChild(search_, false);
    search_.setDefaultText("Search tutorials");
    StyleTextField(search_, 11);
    search_.onTextChange() += [this] { rebuild(true); };
    document_.onDpiChange() += [this] { rebuild(false); };
    document_.onDraw() += [this](visage::Canvas& canvas) { drawDocument(canvas); };
    document_.onMouseDown() += [this](const visage::MouseEvent& event) {
      if (!event.isLeftButton()) return;
      activateLink(event.position);
    };
    document_.onMouseMove() += [this](const visage::MouseEvent& event) {
      const bool link = std::any_of(links_.begin(), links_.end(), [&](const auto& item) {
        return item.bounds.contains(event.position);
      });
      document_.setCursorStyle(link ? visage::MouseCursor::Pointing : visage::MouseCursor::Arrow);
    };
  }

  std::function<void(tutorial::Target)> onTarget;

  void selectChapter(std::size_t chapter, std::size_t step = 0) {
    if (chapter >= tutorial::kChapters.size())
      return;
    const Location previous{chapter_, topics_ ? article_scroll_ : scroll_.yPosition()};
    showChapter(chapter);
    const float target = step == 0 || step >= step_positions_.size() ? 0 : step_positions_[step];
    scrollTo(target);
    if (previous.chapter != chapter_ || previous.scroll != scroll_.yPosition()) {
      if (history_.size() == 32)
        history_.erase(history_.begin());
      history_.push_back(previous);
    }
    redraw();
  }

  bool validateNavigation() {
    const auto history = history_;
    const auto chapter = chapter_;
    const auto previous_scroll = scroll_.yPosition();
    showChapter(static_cast<std::size_t>(tutorial::ChapterId::GettingStarted));
    scrollTo(scroll_.scrollableHeight() - scroll_.height());
    const auto starting_scroll = scroll_.yPosition();
    const auto next = std::find_if(links_.begin(), links_.end(), [](const auto& link) {
      return link.text_link && link.color == kGuideLink;
    });
    bool passed = false;
    if (next != links_.end()) {
      activateLink({next->bounds.x() + 1, next->bounds.y() + 1});
      const bool opened_inputs = chapter_ == static_cast<std::size_t>(tutorial::ChapterId::Inputs);
      const auto back = backBounds();
      visage::MouseEvent event;
      event.button_id = visage::kMouseButtonLeft;
      event.position = {back.x() + 1, back.y() + 1};
      mouseDown(event);
      passed = opened_inputs && chapter_ == static_cast<std::size_t>(tutorial::ChapterId::GettingStarted) &&
               std::abs(scroll_.yPosition() - starting_scroll) < 1.0f;
    }
    const auto followsConceptLink = [this](tutorial::ChapterId source, tutorial::ChapterId concept_id) {
      const auto destination = static_cast<std::size_t>(concept_id);
      showChapter(static_cast<std::size_t>(source));
      const auto link = std::find_if(links_.begin(), links_.end(), [&](const auto& item) {
        return item.text_link && item.color == kGuideLink &&
               item.label == tutorial::kChapters[destination].title;
      });
      if (link == links_.end()) return false;
      activateLink({link->bounds.x() + 1, link->bounds.y() + 1});
      return chapter_ == destination;
    };
    passed = followsConceptLink(tutorial::ChapterId::Inputs, tutorial::ChapterId::FaderColours) &&
             followsConceptLink(tutorial::ChapterId::Record, tutorial::ChapterId::CaptureOutputs) &&
             passed;
    for (std::size_t index = 0; index < tutorial::kChapters.size(); ++index) {
      showChapter(index);
      for (const auto& link : links_) {
        if (!link.text_link) continue;
        if (link.bounds.right() > width() - 23)
          passed = false;
        for (const auto& line : lines_) {
          if (line.y >= link.bounds.bottom() || line.y + line.height <= link.bounds.y()) continue;
          if (link.bounds.x() + 0.01f < 12 + line.width)
            passed = false;
        }
      }
    }
    history_ = history;
    showChapter(chapter);
    scrollTo(previous_scroll);
    return passed;
  }

  void resized() override {
    search_.setBounds(12, 46, std::max(1.0f, width() - 24), 28);
    const float top = topics_ ? 80.0f : 42.0f;
    scroll_.setBounds(0, top, width(), std::max(1.0f, height() - top));
    rebuild(false);
    redraw();
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(0xff203626);
    canvas.saveState();
    canvas.trimClampBounds(0, 1, width() - 1, 39);
    canvas.roundedRectangle(-10, 1, width() + 9, 50, 9);
    canvas.restoreState();
    canvas.setColor(0xff3f6346);
    canvas.fill(0, 40, width(), 1);
    DrawFittedHeading(canvas, tutorial::kChapters[chapter_].title, 14, 10, dpiScale(),
                      kText, headingBounds());
    if (!history_.empty()) {
      const auto back = backBounds();
      DrawButton(canvas, "‹", back.x(), back.y(), back.width(), back.height());
    }
    const auto topics = topicsBounds();
    DrawButton(canvas, "", topics.x(), topics.y(), topics.width(), topics.height(),
               topics_, kGuideAccent);
    canvas.setColor(topics_ ? ActiveButtonBorder(kGuideAccent) : kText);
    for (float y : {15, 20, 25})
      canvas.roundedRectangle(width() - 30, y, 12, 1.5f, 0.75f);
  }

  std::string_view helpAt(visage::Point point) const override {
    if (topicsBounds().contains(point)) return "Browse or search tutorial topics.";
    if (!history_.empty() && backBounds().contains(point)) return "Return to the previous tutorial location.";
    if (topics_ && search_.bounds().contains(point)) return "Search tutorial titles and steps.";
    if (headingBounds().contains(point)) return tutorial::kChapters[chapter_].title;
    if (scroll_.bounds().contains(point)) {
      const auto document_point = point - relativeBounds(&document_).topLeft();
      for (const auto& link : links_) {
        if (link.bounds.contains(document_point))
          return link.color == kGuideJump ? "Reveal the control in the rack."
                                         : "Open this tutorial topic.";
      }
    }
    return {};
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton())
      return;
    if (!history_.empty() && backBounds().contains(event.position)) {
      const auto previous = history_.back();
      history_.pop_back();
      showChapter(previous.chapter);
      scrollTo(previous.scroll);
      return;
    }
    if (!topicsBounds().contains(event.position))
      return;
    if (!topics_)
      article_scroll_ = scroll_.yPosition();
    topics_ = !topics_;
    search_.setVisible(topics_);
    if (topics_)
      search_.requestKeyboardFocus();
    resized();
    scrollTo(topics_ ? 0 : article_scroll_);
  }

private:
  struct Location {
    std::size_t chapter;
    float scroll;
  };

  void activateLink(visage::Point position) {
    const auto link = std::find_if(links_.begin(), links_.end(), [position](const auto& item) {
      return item.bounds.contains(position);
    });
    if (link != links_.end()) {
      const auto action = link->action;
      action();
    }
  }

  visage::Bounds headingBounds() const {
    return {12, 0, width() - (history_.empty() ? 60 : 94), 40};
  }

  visage::Bounds backBounds() const { return {width() - 72, 7, 28, 27}; }
  visage::Bounds topicsBounds() const { return {width() - 38, 7, 28, 27}; }

  void showChapter(std::size_t chapter) {
    chapter_ = expanded_ = chapter;
    topics_ = false;
    search_.setVisible(false);
    resized();
  }

  struct Line {
    visage::Text text;
    float y;
    float height;
    float width;
    unsigned int color;
  };
  struct Link {
    std::string label;
    visage::Bounds bounds;
    unsigned int color;
    std::function<void()> action;
    bool text_link = false;
    std::string row_label;
  };

  static std::string lower(std::string_view value) {
    std::string result(value);
    for (char& c : result)
      c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return result;
  }

  void scrollTo(float position) {
    scroll_.setYPosition(std::clamp(position, 0.0f,
        std::max(0.0f, scroll_.scrollableHeight() - scroll_.height())));
  }

  // Measure at the document's actual DPI, then draw these exact rows.
  // Letting Canvas wrap the paragraph again can create an extra line after
  // font hinting, leaving its last words underneath the next inline link.
  static std::vector<std::u32string> wrapRows(const visage::Font& font,
                                            const std::u32string& text, float width) {
    auto boundaries = font.lineBreaks(text.data(), static_cast<int>(text.size()), width);
    boundaries.push_back(static_cast<int>(text.size()));
    std::vector<std::u32string> rows;
    int start = 0;
    for (int end : boundaries) {
      auto row = text.substr(start, end - start);
      while (!row.empty() && (row.back() == U' ' || row.back() == U'\n')) row.pop_back();
      if (!row.empty()) rows.push_back(std::move(row));
      start = end;
    }
    return rows;
  }

  visage::Point addText(std::string_view value, float size, unsigned int color, float& y,
                        TextWeight weight = TextWeight::Regular) {
    const auto font = Font(size, weight);
    const auto measured = font.withDpiScale(document_.dpiScale());
    const visage::String text{std::string(value)};
    const float row_height = measured.lineHeight() + 2;
    visage::Point end{12, y};
    for (auto& row : wrapRows(measured, text.toUtf32(), std::max(16.0f, width() - 36))) {
      const float row_width = measured.stringWidth(row);
      end = {12 + row_width, y};
      lines_.push_back({visage::Text(visage::String(std::move(row)), font, visage::Font::kTopLeft, false),
                        y, row_height, row_width, color});
      y += row_height;
    }
    return end;
  }

  void addLink(std::string_view label, float x, float& y, unsigned int color,
               std::function<void()> action) {
    links_.push_back({std::string(label), {x, y, std::max(1.0f, width() - x - 18), 27},
                      color, std::move(action)});
    y += 32;
  }

  void addTextLink(std::string_view label, visage::Point& end, float& y, unsigned int color,
                   std::function<void()> action) {
    const auto font = Font(12).withDpiScale(document_.dpiScale());
    const auto characters = visage::String(std::string(label)).toUtf32();
    const float row_height = font.lineHeight() + 2;
    constexpr float gap = 5;
    const float max_width = std::max(16.0f, width() - 36);
    auto rows = wrapRows(font, characters, max_width);
    if (rows.empty()) return;
    if (rows.size() > 1 || end.x + gap + font.stringWidth(rows.front()) > width() - 24)
      end = {12 - gap, y};
    for (auto& row : rows) {
      const float x = end.x + gap;
      const float text_width = font.stringWidth(row);
      links_.push_back({std::string(label), {x, end.y, text_width, row_height},
                        color, action, true, visage::String(std::move(row)).toUtf8()});
      end = {12 - gap, end.y + row_height};
      y = std::max(y, end.y);
    }
    const auto& last = links_.back().bounds;
    end = {last.right(), last.y()};
  }

  void rebuild(bool reset_scroll) {
    if (width() < 40) return;
    const float previous = reset_scroll ? 0 : scroll_.yPosition();
    lines_.clear();
    links_.clear();
    step_positions_.clear();
    float y = 12;
    if (topics_) {
      const auto query = lower(search_.text().toUtf8());
      bool introduced_concepts = false;
      for (std::size_t i = 0; i < tutorial::kChapters.size(); ++i) {
        const auto& chapter = tutorial::kChapters[i];
        const bool matches_chapter = query.empty() || lower(chapter.title).find(query) != std::string::npos;
        const auto matches_step = [&](const tutorial::Step& step) {
          return matches_chapter || lower(step.title).find(query) != std::string::npos ||
                 lower(step.body).find(query) != std::string::npos;
        };
        if (!std::any_of(chapter.steps.begin(), chapter.steps.end(), matches_step))
          continue;
        if (i >= tutorial::kConceptsBegin && !introduced_concepts) {
          if (!links_.empty()) y += 9;
          addText("Concepts", 12, kGuideAccent, y, TextWeight::Bold);
          y += 5;
          introduced_concepts = true;
        }
        const bool expanded = expanded_ == i;
        addLink(std::string(expanded ? "−  " : "+  ") + std::string(chapter.title),
                12, y, i == chapter_ ? kGuideAccent : kText,
                [this, i, expanded] {
                  expanded_ = expanded ? tutorial::kChapters.size() : i;
                  rebuild(false);
                });
        if (expanded || !query.empty()) {
          for (std::size_t j = 0; j < chapter.steps.size(); ++j)
            if (matches_step(chapter.steps[j]))
              addLink(chapter.steps[j].title, 25, y, kGuideLink,
                      [this, i, j] { selectChapter(i, j); });
        }
      }
      if (links_.empty())
        addText("No matching topics.", 11, kTextMuted, y);
    } else {
      const auto& chapter = tutorial::kChapters[chapter_];
      for (const auto& step : chapter.steps) {
        step_positions_.push_back(y - 8);
        const std::string prefix = chapter_ < tutorial::kConceptsBegin
            ? std::to_string(step_positions_.size()) + ". " : "";
        addText(prefix + std::string(step.title), 13, kText, y, TextWeight::Bold);
        auto end = addText(step.body, 12, kTextMuted, y);
        if (step.target != tutorial::Target::None)
          addTextLink(step.link, end, y, kGuideJump,
                      [this, target = step.target] { if (onTarget) onTarget(target); });
        if (step.related != tutorial::ChapterId::Count) {
          const auto related = static_cast<std::size_t>(step.related);
          const auto& destination = tutorial::kChapters[related];
          const auto label = step.related_step == 0 ? destination.title
                                                    : destination.steps[step.related_step].title;
          addTextLink(label, end, y, kGuideLink,
                      [this, related, index = step.related_step] { selectChapter(related, index); });
        }
        y += 19;
      }
      if (chapter_ + 1 < tutorial::kConceptsBegin)
        addLink("Next · " + std::string(tutorial::kChapters[chapter_ + 1].title), 12, y, kGuideLink,
                [this] { selectChapter(chapter_ + 1); });
    }
    document_.setBounds(0, 0, scroll_.width(), y + 8);
    scroll_.setScrollableHeight(y + 8);
    scroll_.setYPosition(std::min(previous, std::max(0.0f, y + 8 - scroll_.height())));
    document_.redraw();
  }

  void drawDocument(visage::Canvas& canvas) {
    for (auto& line : lines_) {
      canvas.setColor(line.color);
      canvas.text(&line.text, 12, line.y, width() - 36, line.height);
    }
    for (const auto& link : links_) {
      const auto& b = link.bounds;
      if (link.text_link) {
        DrawText(canvas, link.row_label, 12, link.color, b.x(), b.y(), b.width() + 1, b.height(),
                 visage::Font::kTopLeft);
        canvas.setColor(link.color);
        canvas.fill(b.x(), b.bottom() - 2, b.width(), 1);
        continue;
      }
      canvas.setColor(BlendColor(kPanelRaised, link.color, 0.11f));
      canvas.roundedRectangle(b.x(), b.y(), b.width(), b.height(), 6);
      DrawText(canvas, link.label, 11, link.color, b.x() + 7, b.y(), b.width() - 14, b.height());
    }
  }

  RackVerticalScroll scroll_{"tutorial-scroll"};
  visage::Frame document_{"tutorial-article"};
  visage::TextEditor search_{"tutorial-search"};
  std::vector<Line> lines_;
  std::vector<Link> links_;
  std::vector<float> step_positions_;
  std::vector<Location> history_;
  float article_scroll_ = 0;
  std::size_t chapter_ = 0;
  std::size_t expanded_ = 0;
  bool topics_ = false;
};

class RackVisibilityMenu : public visage::Frame {
public:
  struct Item {
    int id;
    const char* label;
    bool visible;
  };

  RackVisibilityMenu() : Frame("show-hide-sections") { setOnTop(true); }

  std::function<void(int)> onToggle;
  std::function<void()> onDismiss;

  void show(visage::Point anchor, std::vector<Item> items) {
    items_ = std::move(items);
    hover_ = -1;
    const float x = std::clamp(anchor.x - kWidth, 0.0f, std::max(0.0f, width() - kWidth));
    const float height = 32 + kRowHeight * static_cast<float>(items_.size()) + 6;
    panel_ = {x, std::clamp(anchor.y, 0.0f, std::max(0.0f, this->height() - height)),
              kWidth, height};
    setVisible(true);
    redraw();
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(kPanelRaised);
    canvas.roundedRectangle(panel_.x(), panel_.y(), panel_.width(), panel_.height(), 8);
    canvas.setColor(kBorder);
    canvas.roundedRectangleBorder(panel_.x(), panel_.y(), panel_.width(), panel_.height(), 8, 1);
    DrawHeading(canvas, "SHOW / HIDE SECTIONS", 10, kTextMuted, panel_.x() + 13,
             panel_.y() + 5, panel_.width() - 26, 22);
    for (std::size_t i = 0; i < items_.size(); ++i) {
      const auto b = row(i);
      const auto& item = items_[i];
      if (hover_ == static_cast<int>(i)) {
        canvas.setColor(BlendColor(kPanelRaised, kCyan, 0.15f));
        canvas.roundedRectangle(b.x(), b.y(), b.width(), b.height(), 5);
      }
      const float cx = b.x() + 14;
      const float cy = b.y() + b.height() / 2;
      DrawVisibilityEye(canvas, cx, cy, item.visible);
      DrawText(canvas, item.label, 13, kText, b.x() + 31, b.y(), b.width() - 34, b.height());
    }
  }

  void mouseEnter(const visage::MouseEvent& event) override { mouseMove(event); }

  void mouseExit(const visage::MouseEvent&) override {
    hover_ = -1;
    setCursorStyle(visage::MouseCursor::Arrow);
    redraw();
  }

  bool validateOrder(std::span<const int> expected) const {
    return expected.size() == items_.size() &&
        std::equal(expected.begin(), expected.end(), items_.begin(),
                   [](int id, const Item& item) { return id == item.id; });
  }

  void clickItemForVerification(int id) {
    const auto item = std::find_if(items_.begin(), items_.end(),
                                   [id](const Item& candidate) { return candidate.id == id; });
    if (item == items_.end()) return;
    const auto bounds = row(static_cast<std::size_t>(item - items_.begin()));
    visage::MouseEvent event;
    event.button_id = visage::kMouseButtonLeft;
    event.position = {bounds.xCenter(), bounds.yCenter()};
    mouseDown(event);
  }

  void mouseMove(const visage::MouseEvent& event) override {
    const int next = hit(event.position);
    if (next == hover_) return;
    hover_ = next;
    setCursorStyle(hover_ >= 0 ? visage::MouseCursor::Pointing : visage::MouseCursor::Arrow);
    redraw();
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (!event.isLeftButton()) return;
    const int index = hit(event.position);
    if (index < 0) {
      if (!panel_.contains(event.position) && onDismiss) onDismiss();
      return;
    }
    auto& item = items_[static_cast<std::size_t>(index)];
    item.visible = !item.visible;
    if (onToggle) onToggle(item.id);
    redraw();
  }

private:
  visage::Bounds row(std::size_t index) const {
    return {panel_.x() + 6, panel_.y() + 30 + kRowHeight * static_cast<float>(index),
            panel_.width() - 12, kRowHeight};
  }

  int hit(visage::Point point) const {
    for (std::size_t i = 0; i < items_.size(); ++i)
      if (row(i).contains(point)) return static_cast<int>(i);
    return -1;
  }

  static constexpr float kWidth = 242;
  static constexpr float kRowHeight = 28;
  visage::Bounds panel_;
  std::vector<Item> items_;
  int hover_ = -1;
};

class WorkspaceFooter : public visage::Frame, public visage::EventTimer {
public:
  WorkspaceFooter() : Frame("workspace-footer") {
    layout().setFlexShrink(0.0f);
  }

  std::function<void()> onStatusVisibilityChanged;

  bool hasStatus() const { return audio_paused_ || !status_.empty(); }
  bool audioPaused() const { return audio_paused_; }

  void setAudioPaused(bool paused) {
    if (audio_paused_ == paused) return;
    audio_paused_ = paused;
    redraw();
  }

  void showStatus(const std::string& status) {
    status_ = status;
    startTimer(4200);
    redraw();
  }

  void setHelp(std::string_view help) {
    if (help_ == help)
      return;
    help_ = help;
    if (!hasStatus()) redraw();
  }

  std::string_view message() const {
    if (audio_paused_) return "Audio processing paused · Check the DAW audio engine";
    return status_.empty() ? std::string_view(help_) : std::string_view(status_);
  }

  void setOverlay(bool overlay) {
    overlay_ = overlay;
    setIgnoresMouseEvents(!overlay_ || audio_paused_, false);
    redraw();
  }

  void mouseDown(const visage::MouseEvent& event) override {
    if (overlay_ && !audio_paused_ && event.isLeftButton())
      timerCallback();
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(kBorder);
    if (overlay_) {
      canvas.setColor(audio_paused_ ? kTrack : 0xff393321);
      canvas.roundedRectangle(0, 0, width(), height(), 6);
      canvas.setColor(audio_paused_ ? kAmber : 0xff98824d);
      canvas.roundedRectangleBorder(0.5f, 0.5f, width() - 1, height() - 1, 6, 1);
    } else {
      canvas.fill(0, 0, width(), 1);
    }
    const auto text_color = audio_paused_ ? kAmber : overlay_ ? 0xffebd8a2
                                                            : hasStatus() ? kText : kTextMuted;
    DrawText(canvas, std::string(message()), 10, text_color,
             overlay_ ? 8 : 4, 1, width() - (overlay_ ? 16 : 8), height() - 1);
  }

  void timerCallback() override {
    stopTimer();
    status_.clear();
    redraw();
    if (onStatusVisibilityChanged)
      onStatusVisibilityChanged();
  }

private:
  std::string status_;
  std::string help_;
  bool audio_paused_ = false;
  bool overlay_ = false;
};

class MixerEditor::Content : public visage::Frame, public visage::EventTimer {
public:
  Content(MixerScenario scenario, bool persist_layout_preferences,
          std::string rack_layout, std::function<void(std::string)> on_layout_changed)
      : Frame("mixer-content"), input_panel_("SEND"),
        remote_panel_("RECEIVE"),
        session_tab_("session-tab", PanelTab::Side::Left, kCyan),
        recording_tab_("recording-tab", PanelTab::Side::Right, kAmber),
        first_row_divider_("input-remote-divider"),
        second_row_divider_("remote-chat-divider") {
    persist_layout_preferences_ = persist_layout_preferences;
    on_layout_changed_ = std::move(on_layout_changed);
    if (on_layout_changed_) layout_preferences_ = readHostLayout(rack_layout);
    if (persist_layout_preferences_) {
      layout_preferences_path_ = DefaultLayoutPreferencesPath();
      if (kNativeRack && !layout_preferences_path_.empty())
        layout_preferences_path_ += ".native-rack";
      layout_preferences_ = kNativeRack
          ? LoadNativeRackLayoutPreferences(layout_preferences_path_)
          : LoadLayoutPreferences(layout_preferences_path_);
    }

    if (kNativeRack && (persist_layout_preferences_ || on_layout_changed_)) {
      for (std::size_t i = 0; i < rack_visible_.size(); ++i)
        rack_visible_[i] = !(layout_preferences_.hidden_rack_sections & (1 << i));
      tutorial_visible_ = !(layout_preferences_.hidden_rack_sections & (1 << 6));
      tutorial_open_ = layout_preferences_.tutorial_open;
      tutorial_side_ = layout_preferences_.tutorial_side;
      sends_width_ = static_cast<float>(layout_preferences_.sends_width);
      receive_width_ = static_cast<float>(layout_preferences_.receive_width);
      tutorial_width_ = static_cast<float>(layout_preferences_.tutorial_width);
      zoom_percent_ = layout_preferences_.rack_zoom_percent;
      header_.setZoomPercent(zoom_percent_);
      input_panel_.setLocalRackOrder(layout_preferences_.local_send_order);
      remote_panel_.setRemoteRackOrder(layout_preferences_.remote_participant_order,
                                      layout_preferences_.remote_track_order);
    }
    setFlexLayout(true);
    input_panel_.setInlineEditorCoordinator(&inline_editor_coordinator_);
    remote_panel_.setInlineEditorCoordinator(&inline_editor_coordinator_);
    session_panel_.setInlineEditorCoordinator(&inline_editor_coordinator_);
    layout().setPadding(10_px);
    layout().setFlexGap(8_px);

    addChild(header_area_);
    addChild(workspace_);
    if (kNativeRack) {
      addChild(footer_);
      addChild(compact_notifications_, false);
      compact_notifications_.setOnTop(true);
      compact_notifications_.setIgnoresMouseEvents(true, true);
      visibility_menu_.onDismiss = [this] {
        visibility_menu_.setVisible(false);
        header_.setVisibilityMenuActive(false);
        if (rack_compact_) peekHeader(false);
      };
      visibility_menu_.onToggle = [this](int id) {
        if (id == 6) {
          tutorial_visible_ = !tutorial_visible_;
          if (!tutorial_visible_ && tutorial_pin_) setTutorialPin(0);
        } else {
          const auto index = static_cast<std::size_t>(id);
          rack_visible_[index] = !rack_visible_[index];
        }
        applyPanelLayout(false);
        saveNativeLayout();
      };
      footer_.onStatusVisibilityChanged = [this] { updateFooterLayout(); };
      footer_.layout().setHeight(22_px);
      setReceiveChildMouseEvents(true);
      const auto update_help = [this](const visage::MouseEvent& event) {
        footer_.setHelp(helpForPointer(event));
      };
      onMouseEnter() += update_help;
      onMouseMove() += update_help;
      onMouseExit() += [this](const visage::MouseEvent&) { footer_.setHelp({}); };
    }
    if (kNativeRack)
      header_area_.onResize() += [this] { layoutHeaderRows(); };
    else
      header_area_.setFlexLayout(true);
    header_area_.layout().setHeight(60_px);
    header_area_.layout().setFlexShrink(0.0f);
    header_area_.layout().setFlexGap(0_px);
    header_area_.addChild(header_);
    if (!kNativeRack) header_area_.addChild(audio_processing_warning_);
    header_.layout().setHeight(60_px);
    header_.layout().setFlexShrink(0.0f);
    audio_processing_warning_.layout().setHeight(44_px);
    audio_processing_warning_.layout().setFlexShrink(0.0f);
    header_.onSession = [this] {
      if (kNativeRack && session_ui_state_.disconnect_enabled && ui_callbacks_.on_disconnect_requested)
        ui_callbacks_.on_disconnect_requested();
      else if (kNativeRack && session_ui_state_.connect_enabled && ui_callbacks_.on_connect_requested)
        ui_callbacks_.on_connect_requested(session_panel_.draft());
      else
        toggleSessionPanel();
    };
    header_.onIo = [this] { showPluginIoMenu(); };
    header_.onRecord = [this] {
      if (kNativeRack && session_ui_state_.record_button_enabled && ui_callbacks_.on_recording_requested_changed)
        ui_callbacks_.on_recording_requested_changed(!session_ui_state_.recording_requested);
      else
        toggleRecordingPanel();
    };
    header_.onFoldAll = [this] { toggleAllRackSections(); };
    header_.onVisibility = [this] { showRackVisibility(); };
    header_.onTutorial = [this] {
      if (tutorial_open_ && tutorial_visible_) closeTutorial();
      else openTutorial();
      saveNativeLayout();
    };
    header_.onCompact = [this] { toggleRackCompact(); saveNativeLayout(); };
    header_.onZoom = [this](int step) {
      setWorkspaceZoom(zoom_percent_ + step);
      saveNativeLayout();
    };
    if (kNativeRack) {
      addChild(compact_chrome_);
      addChild(visibility_menu_, false);
      addChild(tutorial_highlight_, false);
      compact_chrome_.setOnTop(true);
      compact_chrome_.setIgnoresMouseEvents(true, true);
      compact_chrome_.addChild(header_reveal_);
      header_reveal_.onMouseEnter() += [this](const auto&) { peekHeader(true); };
      header_.onMouseExit() += [this](const auto&) {
        if (!visibility_menu_.isVisible()) peekHeader(false);
      };
      compact_chrome_.setVisible(false);
    }
    header_.onMetronomeEnabledChanged = [this](bool value) {
      session_ui_state_.metronome_enabled = value;
      if (ui_callbacks_.on_metronome_enabled_changed)
        ui_callbacks_.on_metronome_enabled_changed(value);
    };
    const auto disconnect_requested = [this]() {
      if (ui_callbacks_.on_disconnect_requested)
        ui_callbacks_.on_disconnect_requested();
    };
    const auto metronome_changed = [this](double value) {
      session_ui_state_.metronome_level = value;
      if (ui_callbacks_.on_metronome_level_changed)
        ui_callbacks_.on_metronome_level_changed(value);
    };
    session_panel_.onConnectRequested = [this]() {
      if (ui_callbacks_.on_connect_requested)
        ui_callbacks_.on_connect_requested(session_panel_.draft());
    };
    session_panel_.onDisconnectRequested = disconnect_requested;
    session_panel_.onMetronomeLevelChanged = metronome_changed;
    session_panel_.onTimingVoteRequested = [this](double bpm, int bpi) {
      return ui_callbacks_.on_timing_vote_requested &&
             ui_callbacks_.on_timing_vote_requested(bpm, bpi);
    };
    chat_vote_.vote.onVote = session_panel_.onTimingVoteRequested;
    session_panel_.onSaveRequested = [this](const ConnectionUiDraft& draft) {
      if (ui_callbacks_.on_save_requested)
        ui_callbacks_.on_save_requested(draft);
    };
    session_panel_.onReloadRequested = [this]() {
      if (ui_callbacks_.on_reload_requested)
        ui_callbacks_.on_reload_requested();
    };
    session_panel_.onDiagnosticLoggingChanged = [this](bool enabled) {
      session_ui_state_.diagnostic_logging_enabled = enabled;
      if (ui_callbacks_.on_diagnostic_logging_changed)
        ui_callbacks_.on_diagnostic_logging_changed(enabled);
    };
    session_panel_.onOpenDiagnosticLogsRequested = [this]() {
      if (ui_callbacks_.on_open_diagnostic_logs_requested)
        ui_callbacks_.on_open_diagnostic_logs_requested();
    };
    session_panel_.onTransmitModeChanged = [this](int value) {
      if (ui_callbacks_.on_transmit_mode_changed)
        ui_callbacks_.on_transmit_mode_changed(value);
    };
    session_panel_.onTransmitBitrateChanged = [this](int value) {
      if (ui_callbacks_.on_transmit_bitrate_changed)
        ui_callbacks_.on_transmit_bitrate_changed(value);
    };

    workspace_.setName("workspace");
    workspace_.setFlexLayout(true);
    workspace_.layout().setFlexRows(false);
    workspace_.layout().setFlexGrow(1.0f);
    workspace_.layout().setFlexGap(8_px);
    workspace_.layout().setPaddingLeft(12_px);
    workspace_.layout().setPaddingRight(12_px);
    if (kNativeRack) {
      workspace_.addChild(panel_rack_);
      workspace_.addChild(panel_rack_track_);
      connect_section_.attach(connection_body_, [this] {
        animateRackSection(connect_section_, !sessionPanelVisible(), true);
        toggleSessionPanel();
      });
      connection_body_.addChild(left_column_);
      connection_body_.addChild(server_browser_);
      connection_body_.onResize() += [this] {
        const float height = connection_body_.height();
        left_column_.setBounds(0, 0, 326, height);
        server_browser_.setBounds(331, 8, server_browser_.preferredWidth(), std::max(0.0f, height - 16));
      };
      server_browser_.onToggle = [this](bool open) {
        layoutPanelRack();
        if (open) {
          const float start = connect_section_.x() + RackSection::kRailWidth + server_browser_.x();
          const float end = start + server_browser_.width();
          if (end > panel_rack_.offset() + panel_rack_.width())
            panel_rack_.setOffset(std::min(start, end - panel_rack_.width()));
        }
      };
      server_browser_.setSplit(layout_preferences_.server_split);
      server_browser_.onSplitCommit = [this](float share) {
        layout_preferences_.server_split = share;
        saveNativeLayout();
      };
      server_browser_.onAddress = [this](const std::string& address) {
        session_panel_.selectServer(address);
      };
      chat_vote_.attachChat(chat_panel_);
      attachAnimatedRackSection(chat_section_, chat_vote_, layout_preferences_.chat_collapsed);
      static constexpr std::array<std::string_view, 3> chat_help{
          "Show or hide Beat.", "Show or hide Vote.", "Show or hide Chat."};
      chat_section_.setViewActions("BVC", chat_help,
          [this](int index) { return chat_vote_.isViewActive(static_cast<std::size_t>(index)); },
          [this](int index) {
            if (!chat_vote_.toggle(static_cast<std::size_t>(index))) return;
            layout_preferences_.chat_views = chat_vote_.viewMask();
            saveNativeLayout();
          });
      chat_vote_.setLayout(layout_preferences_.chat_views, layout_preferences_.beat_chat_split);
      chat_vote_.onSplitChanged = [this](float split) {
        layout_preferences_.beat_chat_split = split;
        saveNativeLayout();
      };
      attachAnimatedRackSection(masters_section_, monitor_masters_, layout_preferences_.masters_collapsed);
      static constexpr std::array<std::string_view, 2> monitor_help{
          "Show or hide monitor faders.", "Show or hide channel audition."};
      masters_section_.setViewActions("MA", monitor_help,
          [this](int index) { return monitor_masters_.active(index); },
          [this](int index) {
            if (!monitor_masters_.toggle(index)) return;
            layout_preferences_.monitor_views = monitor_masters_.viewMask();
            saveNativeLayout();
          });
      monitor_masters_.setLayout(layout_preferences_.monitor_views, layout_preferences_.monitor_split);
      monitor_masters_.onSplitCommit([this](float share) {
        layout_preferences_.monitor_split = share;
        saveNativeLayout();
      });
      attachAnimatedRackSection(sends_section_, input_panel_, layout_preferences_.input_collapsed);
      attachAnimatedRackSection(receive_section_, remote_panel_, layout_preferences_.remote_collapsed);
      record_section_.attach(recording_column_, [this] {
        animateRackSection(record_section_, !recordingPanelVisible(), true);
        toggleRecordingPanel();
      });
      for (auto* section : rackSections())
        if (section != &tutorial_section_) panel_rack_.addStrip(section);
      tutorial_section_.attach(tutorial_panel_, [this] {
        if (tutorial_open_) closeTutorial();
        else openTutorial();
        saveNativeLayout();
      });
      tutorial_section_.onPin = [this](int side) {
        if (tutorial_pin_ == side) setTutorialPin(0);
        else setTutorialPin(side);
        saveNativeLayout();
      };
      tutorial_panel_.onTarget = [this](tutorial::Target target) { jumpFromTutorial(target); };
      const std::array panels = {&connect_section_, &chat_section_, &masters_section_,
                                 &sends_section_, &receive_section_, &record_section_};
      using tutorial::ChapterId;
      const std::array chapters = {ChapterId::Connection, ChapterId::Chat, ChapterId::Monitors,
                                   ChapterId::Inputs, ChapterId::Remote, ChapterId::Record};
      for (std::size_t i = 0; i < panels.size(); ++i)
        panels[i]->onHelp = [this, chapter = chapters[i]] {
          if (!tutorial_open_) setTutorialPin(tutorial_side_);
          tutorial_panel_.selectChapter(static_cast<std::size_t>(chapter));
          openTutorial();
        };
      tutorial_section_.onHelp = [this] {
        tutorial_panel_.selectChapter(static_cast<std::size_t>(ChapterId::GettingStarted));
        openTutorial();
      };
      panel_rack_.addStrip(&tutorial_section_);
      panel_rack_.addStrip(&tutorial_grip_);
      for (auto* section : rackSections()) {
        section->draggable = true;
        rack_drag_.attach(*section, panel_rack_,
            [this, section](auto point) {
              return section->railDragArea(point) &&
                     (section != &tutorial_section_ || !tutorial_pin_);
            },
            [this] {
              HorizontalRackDrag::Items items;
              const auto sections = rackSections();
              for (int id : layout_preferences_.rack_order)
                if (id != 6 || !tutorial_pin_) items.push_back(sections[static_cast<std::size_t>(id)]);
              return items;
            },
            [this](auto* source, auto* before) {
              const auto sections = rackSections();
              if (MoveRackItemBefore(layout_preferences_.rack_order, [&](int id) {
                    return sections[static_cast<std::size_t>(id)];
                  }, source, before)) {
                if (source == &tutorial_section_) {
                  const auto position = std::find(layout_preferences_.rack_order.begin(),
                                                  layout_preferences_.rack_order.end(), 6);
                  tutorial_side_ = position - layout_preferences_.rack_order.begin() < 3 ? -1 : 1;
                }
                layoutPanelRack();
                saveNativeLayout();
              }
            },
            [section] { section->clickRail(); },
            [this](const auto* handle) -> HorizontalRackDrag::Items {
              if (handle == &sends_section_) return {&sends_grip_};
              if (handle == &receive_section_) return {&receive_grip_};
              if (handle == &tutorial_section_) return {&tutorial_grip_};
              return {};
            },
            [section] { return section->rackDragCaption(); });
      }
      workspace_.addChild(tutorial_overlay_, false);
      tutorial_overlay_.setIgnoresMouseEvents(true, true);
      tutorial_overlay_.setOnTop(true);
      tutorial_grip_.currentWidth = [this] { return tutorialBodyWidth(); };
      tutorial_grip_.onWidthCommitted = [this] { saveNativeLayout(); };
      tutorial_grip_.onWidth = [this](float value) {
        tutorial_width_ = value == 0 ? 390.0f :
            std::clamp(value * workspace_.windowScale(), 240.0f, 810.0f);
        layoutPanelRack();
      };
      sends_section_.setChildrenAction([this] { return input_panel_.rackChildrenCollapsed(); },
                                       [this] { input_panel_.toggleRackChildren(); });
      receive_section_.setChildrenAction([this] { return remote_panel_.rackChildrenCollapsed(); },
                                         [this] { remote_panel_.toggleRackChildren(); });
      input_panel_.onSettingsTabToggled = [this] {
        sends_section_.setSettingsActive(input_panel_.rackSettingsVisible());
      };
      remote_panel_.onSettingsTabToggled = [this] {
        receive_section_.setSettingsActive(remote_panel_.rackSettingsVisible());
      };
      sends_section_.setSettingsAction([this] {
        input_panel_.toggleRackSettings();
        sends_section_.setSettingsActive(input_panel_.rackSettingsVisible());
        saveNativeLayout();
      });
      receive_section_.setSettingsAction([this] {
        remote_panel_.toggleRackSettings();
        receive_section_.setSettingsActive(remote_panel_.rackSettingsVisible());
        saveNativeLayout();
      });
      if (layout_preferences_.send_settings_open) {
        input_panel_.toggleRackSettings();
        sends_section_.setSettingsActive(true);
      }
      if (layout_preferences_.receive_settings_open) {
        remote_panel_.toggleRackSettings();
        receive_section_.setSettingsActive(true);
      }
      input_panel_.onRackOrderChanged = [this] { saveNativeLayout(); };
      remote_panel_.onRackOrderChanged = [this] { saveNativeLayout(); };
      const auto configure_grip = [this](PanelWidthGrip& grip, RackSection& section, float& body_width) {
        panel_rack_.addStrip(&grip);
        grip.currentWidth = [&section] { return section.width() - RackSection::kRailWidth; };
        grip.onWidthCommitted = [this] { saveNativeLayout(); };
        grip.onWidth = [this, &body_width](float value) {
          body_width = value;
          layoutPanelRack();
        };
      };
      configure_grip(sends_grip_, sends_section_, sends_width_);
      configure_grip(receive_grip_, receive_section_, receive_width_);
      input_panel_.onRackExtentChanged = [this] {
        layoutPanelRack();
        if (pending_send_jump_ && !input_panel_.rackChildrenAnimating())
          jumpFromTutorial(tutorial::Target::SendSettings);
      };
      remote_panel_.onRackExtentChanged = [this] { layoutPanelRack(); };
      panel_rack_.onPositionChanged = [this] { panel_rack_track_.redraw(); };
      panel_rack_track_.onDraw() = [this](visage::Canvas& canvas) {
        const float limit = panel_rack_.maximumOffset();
        if (limit <= 0) return;
        const float travel = panel_rack_track_.width() - panelRackThumb();
        canvas.setColor(kTrack);
        canvas.roundedRectangle(0, 2, panel_rack_track_.width(), 7, 3.5f);
        canvas.setColor(kTextMuted);
        canvas.roundedRectangle(travel * panel_rack_.offset() / limit, 2,
                                panelRackThumb(), 7, 3.5f);
      };
      panel_rack_track_.onMouseDown() += [this](const auto& event) {
        if (event.isLeftButton()) movePanelRackThumb(event.position.x);
      };
      panel_rack_track_.onMouseDrag() += [this](const auto& event) {
        if (event.isLeftButtonCurrentlyDown()) movePanelRackThumb(event.position.x);
      };
      workspace_.onResize() += [this] { layoutPanelRack(); };
    } else {
      workspace_.addChild(left_column_);
      workspace_.addChild(right_column_);
      workspace_.addChild(recording_column_);
    }
    workspace_.addChild(recovery_export_overlay_);
    addChild(server_license_overlay_, false);
    if (!kNativeRack) {
      addChild(session_tab_);
      addChild(recording_tab_);
    }
    session_tab_.onPressed = [this]() { toggleSessionPanel(); };
    recording_tab_.onPressed = [this]() { toggleRecordingPanel(); };
    recovery_export_overlay_.onFinalizeRecovery = [this](const std::string& path) {
      if (ui_callbacks_.on_recovery_finalize_requested)
        ui_callbacks_.on_recovery_finalize_requested(path);
    };
    recovery_export_overlay_.onRevealFile = [this](const std::string& path) {
      if (ui_callbacks_.on_reveal_file_requested)
        ui_callbacks_.on_reveal_file_requested(path);
    };
    auto& exporter = rawExporter();
    exporter.onRawSessionSelected =
        [this](const std::string& path) { openRawSession(path); };
    exporter.onBrowseRawSession = [this]() {
      return ui_callbacks_.on_raw_session_browse_requested
                 ? ui_callbacks_.on_raw_session_browse_requested()
                 : std::string{};
    };
    exporter.onBrowseOutput = [this](const std::string& current) {
      return ui_callbacks_.on_raw_output_browse_requested
                 ? ui_callbacks_.on_raw_output_browse_requested(current)
                 : std::string{};
    };
    exporter.onExportRaw = [this](const RawExportUiOptions& options) {
      if (ui_callbacks_.on_raw_export_requested)
        ui_callbacks_.on_raw_export_requested(options);
    };
    server_license_overlay_.onAccept = [this]() {
      if (ui_callbacks_.on_server_license_accepted)
        ui_callbacks_.on_server_license_accepted();
    };
    server_license_overlay_.onDecline = [this]() {
      if (ui_callbacks_.on_server_license_declined)
        ui_callbacks_.on_server_license_declined();
    };
    server_license_overlay_.onDismiss = [this]() {
      if (ui_callbacks_.on_server_license_dismissed)
        ui_callbacks_.on_server_license_dismissed();
    };
    remote_panel_.onMasterReturnChanged = [this](double value) {
      if (ui_callbacks_.on_remote_return_changed)
        ui_callbacks_.on_remote_return_changed(value);
    };
    input_panel_.send_controls.changed = [this](const auto& settings) {
      if (ui_callbacks_.on_group_changed) ui_callbacks_.on_group_changed(-1, settings);
    };
    remote_panel_.onGroupChanged = [this](int index, const auto& settings) {
      if (ui_callbacks_.on_group_changed) ui_callbacks_.on_group_changed(index, settings);
    };
    input_panel_.onAddRequested = [this] {
      if (!kNativeRack) {
        showAddSessionSendMenu();
        return;
      }
      if (const auto mapping = nextSendMapping(); mapping && ui_callbacks_.on_local_input_add_mapping_requested)
        ui_callbacks_.on_local_input_add_mapping_requested(mapping->first, mapping->second);
    };
    input_panel_.onInputMasterChanged = [this](double value) {
      if (ui_callbacks_.on_local_monitor_master_changed)
        ui_callbacks_.on_local_monitor_master_changed(value);
    };
    input_panel_.onMonitorMuteChanged = [this](bool value) {
      for (const auto& route : session_ui_state_.local_inputs) {
        if (route.route_index >= 0 &&
            ui_callbacks_.on_local_input_monitor_muted_changed)
          ui_callbacks_.on_local_input_monitor_muted_changed(route.route_index, value);
      }
    };
    remote_panel_.onMonitorMuteChanged = [this](bool value) {
      for (const auto& route : session_ui_state_.remote_channels) {
        if (route.choice_index >= 0 &&
            ui_callbacks_.on_remote_channel_monitor_muted_changed)
          ui_callbacks_.on_remote_channel_monitor_muted_changed(route.choice_index, value);
      }
    };
    monitor_masters_.local.onGain = input_panel_.onInputMasterChanged;
    monitor_masters_.remote.onGain = remote_panel_.onMasterReturnChanged;
    monitor_masters_.click.onGain = metronome_changed;
    using Buses = mrninjam::core::MonitorBusSettings;
    const auto wire_bus = [this](MonitorMasterStrip& strip, Buses::Bus bus) {
      strip.onPan = [this, bus](double value) {
        session_ui_state_.monitor_buses.pan[bus] = value;
        publishMonitorBusSettings();
      };
      strip.onSolo = [this, bus](bool value) {
        setMonitorBusFlag(session_ui_state_.monitor_buses.solo_mask, bus, value);
      };
      strip.onMuted = [this, bus](bool value) {
        if (bus == Buses::Click) {
          if (header_.onMetronomeEnabledChanged) header_.onMetronomeEnabledChanged(!value);
        } else {
          setMonitorBusFlag(session_ui_state_.monitor_buses.mute_mask, bus, value);
        }
      };
    };
    wire_bus(monitor_masters_.local, Buses::Local);
    input_panel_.onSendGroupMonitorMuted = [this](bool value) {
      monitor_masters_.local.onMuted(value);
    };
    input_panel_.onSendGroupMonitorSolo = [this](bool value) {
      monitor_masters_.local.onSolo(value);
    };
    wire_bus(monitor_masters_.remote, Buses::Remote);
    wire_bus(monitor_masters_.click, Buses::Click);
    monitor_masters_.click.onOutput = [this](int route) {
      session_ui_state_.monitor_buses.click_output_route = route;
      publishMonitorBusSettings();
    };
    monitor_masters_.onAudition = [this](bool remote, int index, bool value) {
      const auto& callback = remote ? ui_callbacks_.on_remote_channel_audition_record_changed
                                    : ui_callbacks_.on_local_input_audition_send_changed;
      if (callback) callback(index, value);
    };
    input_panel_.onCollapsedChanged = [this](bool value) {
      layout_preferences_.input_collapsed = value;
      applyRowLayout(true);
    };
    remote_panel_.onCollapsedChanged = [this](bool value) {
      layout_preferences_.remote_collapsed = value;
      applyRowLayout(true);
    };
    chat_panel_.onCollapsedChanged = [this](bool value) {
      layout_preferences_.chat_collapsed = value;
      applyRowLayout(true);
    };
    chat_panel_.onFontSizeChanged = [this](int value) {
      layout_preferences_.chat_font_size = value;
      if (persist_layout_preferences_)
        SaveLayoutPreferences(layout_preferences_path_, layout_preferences_);
    };

    left_column_.setName("left-column");
    left_column_.setFlexLayout(true);
    left_column_.layout().setFlexGrow(0.22f);
    session_scroll_.layout().setFlexGrow(1.0f);
    session_scroll_.scrollableLayout().setFlex(true);
    session_scroll_.scrollableLayout().setFlexRows(true);
    session_scroll_.scrollableLayout().setPaddingRight(10_px);
    session_scroll_.setScrollBarRounding(3.0f);
    session_panel_.layout().setHeight(visage::Dimension::max(610_px, 100_vh));
    session_panel_.layout().setFlexShrink(0.0f);
    session_panel_.setDrawChrome(false);
    session_scroll_.addScrolledChild(session_panel_);
    left_column_.addChild(session_scroll_);

    right_column_.setName("mixer-column");
    right_column_.setFlexLayout(true);
    right_column_.layout().setFlexGrow(0.56f);
    right_column_.layout().setFlexGap(8_px);
    if (!kNativeRack) {
      right_column_.addChild(input_panel_);
      right_column_.addChild(remote_panel_);
      right_column_.addChild(chat_panel_);
    }
    input_panel_.setCollapsed(layout_preferences_.input_collapsed);
    remote_panel_.setCollapsed(layout_preferences_.remote_collapsed);
    chat_panel_.setCollapsed(layout_preferences_.chat_collapsed);
    chat_panel_.setFontSizeIndex(layout_preferences_.chat_font_size);
    if (!kNativeRack) {
      right_column_.addChild(first_row_divider_);
      right_column_.addChild(second_row_divider_);
    }
    first_row_divider_.onDragged = [this](float delta) { adjustRowWeights(0, delta); };
    second_row_divider_.onDragged = [this](float delta) { adjustRowWeights(1, delta); };

    recording_column_.setName("recording-column");
    recording_column_.setFlexLayout(true);
    recording_column_.layout().setFlexGrow(0.22f);
    recording_scroll_.layout().setFlexGrow(1.0f);
    recording_scroll_.scrollableLayout().setFlex(true);
    recording_scroll_.scrollableLayout().setFlexRows(true);
    recording_scroll_.scrollableLayout().setPaddingRight(10_px);
    recording_scroll_.setScrollBarRounding(3.0f);
    notes_panel_.layout().setHeight(kNativeRack ? visage::Dimension(NotesPanel::kNativeHeight) :
                                        visage::Dimension::max(610_px, 100_vh));
    notes_panel_.layout().setFlexShrink(0.0f);
    notes_panel_.setDrawChrome(false);
    recording_scroll_.addScrolledChild(notes_panel_);
    if (kNativeRack) {
      inline_raw_exporter_.configureInline();
      recording_scroll_.addScrolledChild(inline_raw_exporter_);
    }
    recording_column_.addChild(recording_scroll_);

    input_panel_.layout().setFlexGrow(layout_preferences_.input_row_weight);
    remote_panel_.layout().setFlexGrow(layout_preferences_.remote_row_weight);
    chat_panel_.layout().setFlexGrow(layout_preferences_.chat_row_weight);

    for (std::size_t index = 0; index < scenario.local_inputs.size(); ++index)
      input_panel_.addRow(std::make_unique<ChannelStrip>(
          std::move(scenario.local_inputs[index]), static_cast<int>(index)));
    for (std::size_t index = 0; index < scenario.remote_channels.size(); ++index)
      remote_panel_.addRemoteRow(std::move(scenario.remote_channels[index]),
                                 static_cast<int>(index));
    updateHeaderHeight();
    updateSessionUiState(session_ui_state_);
    if (kNativeRack) {
      setWorkspaceZoom(zoom_percent_);
      if (tutorial_visible_ && tutorial_open_ && layout_preferences_.tutorial_pin)
        setTutorialPin(layout_preferences_.tutorial_pin);
      if (layout_preferences_.rack_compact) toggleRackCompact();
    }
  }

  std::string_view helpForPointer(const visage::MouseEvent& event) const {
    if (event.isTouch() || visibility_menu_.isVisible())
      return {};
    for (auto* target = event.event_frame; target && target != this; target = target->parent()) {
      if (target == &input_panel_.guideAddSend())
        return "Add a local send from a DAW input.";
      if (target == &panel_rack_track_)
        return "Drag to scroll the rack horizontally.";
      if (const auto* provider = dynamic_cast<const ControlHelp*>(target)) {
        const auto message = provider->helpAt(target->fromWindow(event.window_position));
        if (!message.empty())
          return message;
      }
    }
    return {};
  }

  void advanceRackScroll(double time) { panel_rack_.advanceScrollFrame(time); }

  void setWorkspaceZoom(int percent) {
    rack_drag_.cancel();
    zoom_percent_ = std::clamp(percent, 50, 150);
    header_.setZoomPercent(zoom_percent_);
    workspace_.setSubtreeScale(zoom_percent_ / 100.0f);
    tutorial_panel_.setSubtreeScale(100.0f / zoom_percent_);
    applyPanelLayout(false);
  }

  void resized() override {
    const bool compact = compactMode();
    if (compact != last_compact_mode_)
      compact_focus_ = CompactFocus::None;
    last_compact_mode_ = compact;
    if (kNativeRack) {
      visibility_menu_.setVisible(false);
      header_.setVisibilityMenuActive(false);
      visibility_menu_.setBounds(localBounds());
      tutorial_highlight_.setBounds(localBounds());
    }
    if (rack_compact_)
      layoutCompactChrome();
    applyPanelLayout(false);
  }

  bool mouseWheel(const visage::MouseEvent& event) override {
    if (!kNativeRack || recovery_export_overlay_.isVisible() ||
        server_license_overlay_.isVisible() || visibility_menu_.isVisible())
      return false;

    const float y = event.precise_wheel_delta_y;
    if (IsHorizontalWheel(event))
      return panel_rack_.mouseWheel(event);
    if (y == 0.0f || event.wheel_momentum ||
        std::abs(y - event.wheel_delta_y) > 0.001f)
      return false;

    for (auto* frame = frameAtPoint(event.position); frame && frame != this;
         frame = frame->parent()) {
      const auto* scroll = dynamic_cast<const visage::ScrollableFrame*>(frame);
      if (scroll && scroll->scrollableHeight() > scroll->height() + 1.0f)
        return false;
    }
    return panel_rack_.scrollCoarseWheel(y);
  }

  bool compactMode() const { return width() < 900.0f; }

  bool receivesDragDropFiles() override { return true; }

  std::string dragDropFileExtensionRegex() override {
    return R"(\.ninjam)";
  }

  void dropFiles(const std::vector<std::string>& paths) override {
    if (paths.size() == 1)
      openRawSession(paths.front());
  }

  void updateSessionUiState(const SessionUiState& state) {
    const bool warning_visibility_changed =
        session_ui_state_.audio_processing_paused !=
        state.audio_processing_paused;
    const bool just_connected = state.uses_live_backend && state.connection_state_text == "Connected" &&
                                session_ui_state_.connection_state_text != "Connected";
    if (kNativeRack && state.uses_live_backend) {
      const auto& previous = session_ui_state_;
      std::string status;
      if (state.failure_text != previous.failure_text && !state.failure_text.empty())
        status = state.failure_text;
      else if (state.notice_text != previous.notice_text && !state.notice_text.empty())
        status = state.notice_text;
      else if (state.connection_state_text != previous.connection_state_text)
        status = state.connection_state_text;
      else if (state.recording_status_text != previous.recording_status_text)
        status = state.recording_status_text;
      if (!status.empty()) {
        footer_.showStatus(status);
        if (rack_compact_) updateFooterLayout();
      }
    }
    session_ui_state_ = state;
    if (kNativeRack && just_connected) server_browser_.remember(state.host);
    if (warning_visibility_changed) {
      if (kNativeRack) {
        footer_.setAudioPaused(state.audio_processing_paused);
        updateFooterLayout();
      } else {
        updateHeaderHeight();
      }
    }
    header_.setState(state);
    session_panel_.setState(state);
    notes_panel_.setState(state);
    recovery_export_overlay_.setState(state);
    if (kNativeRack)
      inline_raw_exporter_.setState(state);
    server_license_overlay_.setAgreement(state.server_license_agreement);
    layoutServerLicence();
    chat_panel_.setState(state);
    if (kNativeRack) chat_vote_.setState(state);
    remote_panel_.setMasterReturn(state.remote_return_level, state.remote_return_activity);
    input_panel_.send_controls.settings = state.send_group;
    float send_peak_left = 0.0f;
    float send_peak_right = 0.0f;
    for (const auto& input : state.local_inputs) {
      send_peak_left = std::max(send_peak_left, input.activity_left);
      send_peak_right = std::max(send_peak_right, input.activity_right);
    }
    input_panel_.send_controls.pushPeaks(send_peak_left, send_peak_right);
    input_panel_.updateRackSendGroup(state, send_peak_left, send_peak_right);
    input_panel_.setInputMaster(state.local_monitor_master,
                                state.local_input_activity_left,
                                state.local_input_activity_right);
    const auto all_muted = [](const auto& routes) {
      return !routes.empty() && std::all_of(routes.begin(), routes.end(),
                                           [](const auto& route) { return route.monitor_muted; });
    };
    const bool local_muted = all_muted(state.local_inputs);
    const bool remote_muted = all_muted(state.remote_channels);
    input_panel_.setHeaderMuted(local_muted);
    remote_panel_.setHeaderMuted(remote_muted);
    if (kNativeRack) {
      updateMonitorMasters();
      monitor_masters_.setRoutes(state);
    }
    input_panel_.setActiveDawOutputs(state.active_daw_output_channel_count);
    remote_panel_.setActiveDawOutputs(state.active_daw_output_channel_count);
    input_panel_.setServerMaxLocalChannels(state.server_max_local_channels);
    if (kNativeRack)
      input_panel_.setAddSendAvailability(nextSendMapping() ? "" :
          serverHasSendRoom() ? "NO FREE INPUTS" : "SEND LIMIT");
    notes_panel_.onRecordingChanged = [this](bool value) {
      if (ui_callbacks_.on_recording_requested_changed)
        ui_callbacks_.on_recording_requested_changed(value);
    };
    notes_panel_.onSessionMixChanged = [this](bool value) {
      if (ui_callbacks_.on_session_capture_enabled_changed)
        ui_callbacks_.on_session_capture_enabled_changed(value);
    };
    notes_panel_.onStemsChanged = [this](bool value) {
      if (ui_callbacks_.on_wav_stem_export_enabled_changed)
        ui_callbacks_.on_wav_stem_export_enabled_changed(value);
    };
    notes_panel_.onRemixChanged = [this](bool value) {
      if (ui_callbacks_.on_multitrack_capture_enabled_changed)
        ui_callbacks_.on_multitrack_capture_enabled_changed(value);
    };
    notes_panel_.onBitsPerSampleChanged = [this](int value) {
      if (ui_callbacks_.on_session_capture_bits_per_sample_changed)
        ui_callbacks_.on_session_capture_bits_per_sample_changed(value);
    };
    notes_panel_.onPathChanged = [this](const std::string& value) {
      if (ui_callbacks_.on_recordings_path_changed)
        ui_callbacks_.on_recordings_path_changed(value);
    };
    notes_panel_.onBrowsePathRequested = [this](const std::string& current) {
      return ui_callbacks_.on_recordings_path_browse_requested
                 ? ui_callbacks_.on_recordings_path_browse_requested(current)
                 : std::string{};
    };
    notes_panel_.onRevealSaved = [this](const std::string& path) {
      std::error_code error;
      if (ui_callbacks_.on_reveal_file_requested && std::filesystem::exists(path, error))
        ui_callbacks_.on_reveal_file_requested(path);
    };
    notes_panel_.onReviewRecovery = [this]() {
      if (ui_callbacks_.on_recovery_refresh_requested)
        ui_callbacks_.on_recovery_refresh_requested();
      recovery_export_overlay_.showRecovery();
      recovery_export_overlay_.setBounds(
          0.0f, 0.0f, workspace_.width(), workspace_.height());
    };
    notes_panel_.onImportRawSession = [this]() {
      recovery_export_overlay_.showRawImport();
      recovery_export_overlay_.setBounds(
          0.0f, 0.0f, workspace_.width(), workspace_.height());
    };
    chat_panel_.onSend = [this](const std::string& text) {
      return ui_callbacks_.on_chat_send_requested &&
             ui_callbacks_.on_chat_send_requested(text);
    };
    if (state.uses_live_backend) {
      input_panel_.setLocalRows(
          state.local_inputs,
          [this](int route_index, bool value) {
            if (ui_callbacks_.on_local_input_enabled_changed)
              ui_callbacks_.on_local_input_enabled_changed(route_index, value);
          },
          [this](int route_index, int source_index) {
            if (ui_callbacks_.on_local_input_source_changed)
              ui_callbacks_.on_local_input_source_changed(route_index, source_index);
          },
          [this](int route_index, int source, int count) {
            if (ui_callbacks_.on_local_input_source_mapping_changed)
              ui_callbacks_.on_local_input_source_mapping_changed(route_index, source, count);
          },
          [this](int route_index, const std::string& name) {
            if (ui_callbacks_.on_local_input_name_changed)
              ui_callbacks_.on_local_input_name_changed(route_index, name);
          },
          [this](int route_index, double value) {
            if (ui_callbacks_.on_local_input_send_level_changed)
              ui_callbacks_.on_local_input_send_level_changed(route_index, value);
          },
          [this](int route_index, double value) {
            if (ui_callbacks_.on_local_input_send_pan_changed)
              ui_callbacks_.on_local_input_send_pan_changed(route_index, value);
          },
          [this](int route_index, bool value) {
            if (ui_callbacks_.on_local_input_send_muted_changed)
              ui_callbacks_.on_local_input_send_muted_changed(route_index, value);
          },
          [this](int route_index, bool value) {
            if (ui_callbacks_.on_local_input_send_solo_changed)
              ui_callbacks_.on_local_input_send_solo_changed(route_index, value);
          },
          [this](int route_index) {
            if (ui_callbacks_.on_local_input_send_clip_reset_requested)
              ui_callbacks_.on_local_input_send_clip_reset_requested(route_index);
          },
          [this](int route_index, double value) {
            if (ui_callbacks_.on_local_input_monitor_level_changed)
              ui_callbacks_.on_local_input_monitor_level_changed(route_index, value);
          },
          [this](int route_index, double value) {
            if (ui_callbacks_.on_local_input_monitor_pan_changed)
              ui_callbacks_.on_local_input_monitor_pan_changed(route_index, value);
          },
          [this](int route_index, bool value) {
            if (ui_callbacks_.on_local_input_monitor_muted_changed)
              ui_callbacks_.on_local_input_monitor_muted_changed(route_index, value);
          },
          [this](int route_index, bool value) {
            if (ui_callbacks_.on_local_input_monitor_solo_changed)
              ui_callbacks_.on_local_input_monitor_solo_changed(route_index, value);
          },
          [this](int route_index, bool value) {
            if (ui_callbacks_.on_local_input_audition_send_changed)
              ui_callbacks_.on_local_input_audition_send_changed(route_index, value);
          },
          [this](int route_index, int value) {
            if (ui_callbacks_.on_local_input_output_pair_changed)
              ui_callbacks_.on_local_input_output_pair_changed(route_index, value);
          },
          [this](int route_index, int value) {
            if (ui_callbacks_.on_local_input_channel_mode_changed)
              ui_callbacks_.on_local_input_channel_mode_changed(route_index, value);
          },
          [this](int route_index, int value) {
            if (ui_callbacks_.on_local_input_bitrate_changed)
              ui_callbacks_.on_local_input_bitrate_changed(route_index, value);
          },
          [this](int route_index) {
            if (ui_callbacks_.on_local_input_remove_requested)
              ui_callbacks_.on_local_input_remove_requested(route_index);
          });
      remote_panel_.setRemoteRows(
          state.remote_channels,
          [this](int index, bool value) {
            if (ui_callbacks_.on_remote_channel_subscribed_changed)
              ui_callbacks_.on_remote_channel_subscribed_changed(index, value);
          },
          [this](int user_index, bool value) {
            if (ui_callbacks_.on_remote_participant_muted_changed)
              ui_callbacks_.on_remote_participant_muted_changed(user_index, value);
          },
          [this](int user_index, bool value) {
            if (ui_callbacks_.on_remote_participant_solo_changed)
              ui_callbacks_.on_remote_participant_solo_changed(user_index, value);
          },
          [this](int user_index, double value) {
            if (ui_callbacks_.on_remote_participant_level_changed)
              ui_callbacks_.on_remote_participant_level_changed(user_index,
                                                                 value);
          },
          [this](int index, bool value) {
            if (ui_callbacks_.on_remote_channel_muted_changed)
              ui_callbacks_.on_remote_channel_muted_changed(index, value);
          },
          [this](int index, bool value) {
            if (ui_callbacks_.on_remote_channel_solo_changed)
              ui_callbacks_.on_remote_channel_solo_changed(index, value);
          },
          [this](int index, double value) {
            if (ui_callbacks_.on_remote_channel_level_changed)
              ui_callbacks_.on_remote_channel_level_changed(index, value);
          },
          [this](int index, double value) {
            if (ui_callbacks_.on_remote_channel_pan_changed)
              ui_callbacks_.on_remote_channel_pan_changed(index, value);
          },
          [this](int index, bool value) {
            if (ui_callbacks_.on_remote_channel_monitor_muted_changed)
              ui_callbacks_.on_remote_channel_monitor_muted_changed(index, value);
          },
          [this](int index, bool value) {
            if (ui_callbacks_.on_remote_channel_monitor_solo_changed)
              ui_callbacks_.on_remote_channel_monitor_solo_changed(index, value);
          },
          [this](int index, double value) {
            if (ui_callbacks_.on_remote_channel_monitor_level_changed)
              ui_callbacks_.on_remote_channel_monitor_level_changed(index, value);
          },
          [this](int index, double value) {
            if (ui_callbacks_.on_remote_channel_monitor_pan_changed)
              ui_callbacks_.on_remote_channel_monitor_pan_changed(index, value);
          },
          [this](int index, bool value) {
            if (ui_callbacks_.on_remote_channel_audition_record_changed)
              ui_callbacks_.on_remote_channel_audition_record_changed(index, value);
          },
          [this](int index, int value) {
            if (ui_callbacks_.on_remote_channel_output_pair_changed)
              ui_callbacks_.on_remote_channel_output_pair_changed(index, value);
          });
    }
    if (warning_visibility_changed && !kNativeRack) {
      computeLayout();
      applyPanelLayout(false);
      audio_processing_warning_.redraw();
      redrawAll();
    }
  }

  void setUiCallbacks(MixerUiCallbacks callbacks) {
    ui_callbacks_ = std::move(callbacks);
  }

  void openRawSession(const std::string& path) {
    if (path.empty())
      return;
    if (ui_callbacks_.on_raw_session_selected)
      ui_callbacks_.on_raw_session_selected(path);
    if (kNativeRack) {
      rack_visible_[5] = true;
      layout_preferences_.show_recording_panel = true;
      applyPanelLayout(false);
      panel_rack_.setOffset(record_section_.x());
      recording_scroll_.setYPosition(std::min(inline_raw_exporter_.y(),
          std::max(0.0f, recording_scroll_.scrollableHeight() - recording_scroll_.height())));
      return;
    }
    recovery_export_overlay_.showRawImport();
    recovery_export_overlay_.setBounds(
        0.0f, 0.0f, workspace_.width(), workspace_.height());
  }

  void setReaperKeyboardHint(bool visible) {
    chat_panel_.setReaperKeyboardHint(visible);
  }

  bool sessionUiStateMatches(const SessionUiState& state) const {
    return session_ui_state_ == state;
  }

  ConnectionUiDraft connectionUiDraft() const {
    return session_panel_.draft();
  }

  void simulateMetronomeLevelChange(double value) {
    value = std::clamp(value, 0.0, kMaximumFaderGain);
    session_ui_state_.metronome_level = value;
    session_panel_.setState(session_ui_state_);
    if (ui_callbacks_.on_metronome_level_changed)
      ui_callbacks_.on_metronome_level_changed(value);
  }

  std::size_t localInputRowCount() const { return input_panel_.rowCount(); }
  float localInputContentHeight() const { return input_panel_.contentHeight(); }
  std::size_t remoteChannelRowCount() const { return remote_panel_.rowCount(); }
  int remoteChannelMeterCount(const std::size_t index) const {
    return remote_panel_.rowMeterChannelCount(index);
  }
  float remoteChannelContentHeight() const { return remote_panel_.contentHeight(); }
  bool remoteChannelRowsHaveVisibleBounds() const {
    return remote_panel_.rowsHaveVisibleBounds();
  }

  std::string rawExportOutputDestination() const {
    return rawExporter().rawOutputDestination();
  }

  bool sessionPanelVisible() const {
    return kNativeRack ? rack_visible_[0] && layout_preferences_.show_session_panel
                       : left_column_.isVisible();
  }

  bool recordingPanelVisible() const {
    return kNativeRack ? rack_visible_[5] && layout_preferences_.show_recording_panel
                       : recording_column_.isVisible();
  }

  void setPanelVisibility(bool show_session, bool show_recording) {
    layout_preferences_.show_session_panel = show_session;
    layout_preferences_.show_recording_panel = show_recording;
    if (compactMode()) {
      compact_focus_ = show_session ? CompactFocus::Session
                                    : (show_recording ? CompactFocus::Recording
                                                      : CompactFocus::None);
    }
    applyPanelLayout(false);
  }

  void showTutorialForPreview() {
    if (!kNativeRack) return;
    tutorial_open_ = true;
    openTutorial();
  }

  void showConnectionAndChatForPreview() {
    if (!kNativeRack) return;
    layout_preferences_.show_session_panel = true;
    layout_preferences_.chat_collapsed = false;
    chat_vote_.setLayout(7, 0.48f);
    server_browser_.setPreviewRooms(ParseServerDirectory(
        "SERVER \"open-jam.example:2049\" \"120 BPM/8\" \"3/8\"\n"
        "SERVER \"practice.example:2049\" \"100 BPM/8\" \"0/4\""));
    server_browser_.remember("previous.example:2049");
    server_browser_.setOpen(true, false);
    applyPanelLayout(false);
  }

  void showMonitorMastersForPreview() {
    if (!kNativeRack) return;
    layout_preferences_.masters_collapsed = false;
    applyPanelLayout(false);
  }

  void showChannelSettingsForPreview() {
    if (!kNativeRack) return;
    for (auto* panel : {&input_panel_, &remote_panel_}) {
      if (!panel->rackSettingsVisible()) panel->toggleRackSettings();
      for (const auto& row : panel->rows()) row->advanceMeterAnimation(0.25f);
    }
    sends_section_.setSettingsActive(true);
    receive_section_.setSettingsActive(true);
  }

  void setRowsCollapsed(bool send, bool receive, bool chat) {
    layout_preferences_.input_collapsed = send;
    layout_preferences_.remote_collapsed = receive;
    layout_preferences_.chat_collapsed = chat;
    input_panel_.setCollapsed(send);
    remote_panel_.setCollapsed(receive);
    chat_panel_.setCollapsed(chat);
    applyRowLayout(false);
  }

  bool panelVisibilityMatches(bool show_session, bool show_recording) const {
    if (!kNativeRack && compactMode())
      return layout_preferences_.show_session_panel == show_session &&
             layout_preferences_.show_recording_panel == show_recording;
    return sessionPanelVisible() == show_session &&
           recordingPanelVisible() == show_recording;
  }

  void toggleSessionPanel() {
    if (!kNativeRack && compactMode()) {
      compact_focus_ = compact_focus_ == CompactFocus::Session
                           ? CompactFocus::None
                           : CompactFocus::Session;
      applyPanelLayout(false);
      return;
    }
    if (kNativeRack && !rack_visible_[0]) rack_visible_[0] = true;
    layout_preferences_.show_session_panel = !sessionPanelVisible();
    applyPanelLayout(true);
  }

  void toggleRecordingPanel() {
    if (!kNativeRack && compactMode()) {
      compact_focus_ = compact_focus_ == CompactFocus::Recording
                           ? CompactFocus::None
                           : CompactFocus::Recording;
      applyPanelLayout(false);
      return;
    }
    if (kNativeRack && !rack_visible_[5]) rack_visible_[5] = true;
    layout_preferences_.show_recording_panel = !recordingPanelVisible();
    applyPanelLayout(true);
  }

  void applyRowLayout(bool save_preferences) {
    if (kNativeRack) {
      applyPanelLayout(save_preferences);
      return;
    }
    const bool responsive_mixers_collapsed = responsiveMixerRowsCollapsed();
    const bool responsive_chat_collapsed = responsiveChatCollapsed();
    input_panel_.setCollapsed(layout_preferences_.input_collapsed ||
                              responsive_mixers_collapsed);
    remote_panel_.setCollapsed(layout_preferences_.remote_collapsed ||
                               responsive_mixers_collapsed);
    chat_panel_.setCollapsed(layout_preferences_.chat_collapsed ||
                             responsive_chat_collapsed);
    const auto configure_row = [](visage::Frame& row, bool collapsed, float weight,
                                  visage::Dimension collapsed_height) {
      row.layout().setHeight(collapsed ? collapsed_height : visage::Dimension{});
      row.layout().setFlexGrow(collapsed ? 0.0f : weight);
      row.layout().setFlexShrink(0.0f);
    };
    configure_row(input_panel_,
                  layout_preferences_.input_collapsed ||
                      responsive_mixers_collapsed,
                  layout_preferences_.input_row_weight, 52_px);
    configure_row(remote_panel_,
                  layout_preferences_.remote_collapsed ||
                      responsive_mixers_collapsed,
                  layout_preferences_.remote_row_weight, 52_px);
    configure_row(chat_panel_,
                  layout_preferences_.chat_collapsed ||
                      responsive_chat_collapsed,
                  layout_preferences_.chat_row_weight, 56_px);
    right_column_.computeLayout();
    positionRowDividers();
    if (save_preferences && persist_layout_preferences_)
      SaveLayoutPreferences(layout_preferences_path_, layout_preferences_);
  }

  void adjustRowWeights(int divider, float delta_pixels) {
    const float delta = delta_pixels / std::max(1.0f, right_column_.height());
    float* upper = divider == 0 ? &layout_preferences_.input_row_weight
                                : &layout_preferences_.remote_row_weight;
    float* lower = divider == 0 ? &layout_preferences_.remote_row_weight
                                : &layout_preferences_.chat_row_weight;
    const float applied = std::clamp(delta, 0.14f - *upper, *lower - 0.14f);
    *upper += applied;
    *lower -= applied;
    applyRowLayout(true);
  }

  void positionRowDividers() {
    if (right_column_.width() <= 0.0f)
      return;
    first_row_divider_.setBounds(0.0f, input_panel_.bottom(),
                                 right_column_.width(), 8.0f);
    second_row_divider_.setBounds(0.0f, remote_panel_.bottom(), right_column_.width(), 8.0f);
  }

  bool responsiveMixerRowsCollapsed() const {
    return workspace_.height() > 0.0f && workspace_.height() < 360.0f;
  }

  bool responsiveChatCollapsed() const {
    return workspace_.height() > 0.0f && workspace_.height() < 260.0f;
  }

  void publishMonitorBusSettings() {
    updateMonitorMasters();
    if (ui_callbacks_.on_monitor_bus_settings_changed)
      ui_callbacks_.on_monitor_bus_settings_changed(session_ui_state_.monitor_buses);
  }

  void setMonitorBusFlag(std::uint32_t& flags, mrninjam::core::MonitorBusSettings::Bus bus, bool value) {
    const auto bit = std::uint32_t{1} << bus;
    if (value) flags |= bit;
    else flags &= ~bit;
    publishMonitorBusSettings();
  }

  void updateMonitorMasters() {
    const auto& state = session_ui_state_;
    const auto& buses = state.monitor_buses;
    using Buses = mrninjam::core::MonitorBusSettings;
    const auto set = [&](MonitorMasterStrip& strip, Buses::Bus bus, double gain,
                         float left, float right) {
      const auto bit = std::uint32_t{1} << bus;
      const bool muted = bus == Buses::Click ? !state.metronome_enabled : (buses.mute_mask & bit) != 0;
      strip.setState(gain, left, right, buses.pan[bus], muted, (buses.solo_mask & bit) != 0,
                     buses.audible(bus) && !muted, buses.click_output_route,
                     state.active_daw_output_channel_count);
    };
    set(monitor_masters_.local, Buses::Local, state.local_monitor_master,
        state.local_monitor_peaks[0], state.local_monitor_peaks[1]);
    set(monitor_masters_.remote, Buses::Remote, state.remote_return_level,
        state.remote_monitor_peaks[0], state.remote_monitor_peaks[1]);
    set(monitor_masters_.click, Buses::Click, state.metronome_level,
        state.click_peaks[0], state.click_peaks[1]);
  }

  void updateFooterLayout() {
    footer_.setOverlay(rack_compact_);
    footer_.setVisible(!rack_compact_ || footer_.hasStatus());
    if (rack_compact_)
      layoutCompactNotification();
  }

  void layoutCompactNotification() {
    constexpr float inset = 10;
    constexpr float notification_height = 25;
    compact_notifications_.setBounds(localBounds());
    const auto track = relativeBounds(&panel_rack_track_);
    const auto font = Font(10);
    const float text_width = font.stringWidth(visage::String(std::string(footer_.message())).toUtf32());
    const float available = std::max(0.0f, width() - 2 * inset);
    footer_.setBounds(inset, std::max(inset, track.y() - notification_height - 4),
                      std::min(available, text_width + 20), notification_height);
  }

  void layoutCompactChrome() {
    constexpr float header_height = 60;
    compact_chrome_.setBounds(0, 0, width(), header_height);
    const float reveal_height = std::max(6.0f, relativeBounds(&workspace_).y() - 1);
    header_reveal_.setBounds(0, 0, width(), reveal_height);
    const float y = compact_header_slide_
        ? RackWidthAt(reveal_height - header_height, 0, RackTime::now() - *compact_header_slide_)
        : 0.0f;
    header_.setBounds(0, y, width(), header_height);
  }

  void peekHeader(bool peek) {
    if (!rack_compact_ || header_.isVisible() == peek) return;
    compact_header_slide_.reset();
    if (peek) {
      compact_header_slide_ = RackTime::now();
      if (panel_animations_.empty()) startTimer(16);
    }
    layoutCompactChrome();
    header_.setVisible(peek);
    header_reveal_.setVisible(!peek);
  }

  void toggleRackCompact() {
    if (rack_compact_) {
      compact_chrome_.removeChild(&header_);
      header_area_.addChild(header_);
      header_.setOnTop(true);
      header_.setVisible(true);
    } else {
      header_area_.removeChild(&header_);
      compact_chrome_.addChild(header_);
      header_.setOnTop(true);
    }
    compact_header_slide_.reset();
    rack_compact_ = !rack_compact_;
    if (rack_compact_) {
      removeChild(&footer_);
      compact_notifications_.addChild(footer_);
    } else {
      compact_notifications_.removeChild(&footer_);
      addChild(footer_);
    }
    compact_notifications_.setVisible(rack_compact_);
    compact_chrome_.setVisible(rack_compact_);
    if (rack_compact_) {
      layoutCompactChrome();
      peekHeader(false);
    }
    updateHeaderHeight();
    updateFooterLayout();
    computeLayout();
    applyPanelLayout(false);
    if (rack_compact_) layoutCompactChrome();
  }

  void layoutHeaderRows() {
    if (!rack_compact_)
      header_.setBounds(0, 0, header_area_.width(), 60);
  }

  void updateHeaderHeight() {
    const bool warning = !kNativeRack && session_ui_state_.audio_processing_paused;
    const int height = rack_compact_ ? 0 : 60;
    header_area_.setVisible(!rack_compact_ || warning);
    audio_processing_warning_.setVisible(warning);
    audio_processing_warning_.layout().setHeight(warning ? 44_px : 0_px);
    if (kNativeRack) layoutHeaderRows();
    if (!kNativeRack) header_.layout().setHeight(60_px);
    header_area_.layout().setHeight(visage::Dimension::logicalPixels(
        static_cast<float>(height + (warning ? 48 : 0))));
    header_area_.layout().setFlexGap(warning ? 4_px : 0_px);
  }

  std::array<RackSection*, 7> rackSections() {
    return {&connect_section_, &chat_section_, &masters_section_, &sends_section_,
            &receive_section_, &record_section_, &tutorial_section_};
  }

  std::array<bool, 7> rackOpenStates() const {
    return {layout_preferences_.show_session_panel, !layout_preferences_.chat_collapsed,
            !layout_preferences_.masters_collapsed, !layout_preferences_.input_collapsed,
            !layout_preferences_.remote_collapsed, layout_preferences_.show_recording_panel, tutorial_open_};
  }

  void openTutorial() {
    const bool opening = !tutorial_open_;
    if (opening) animateRackSection(tutorial_section_, true, !tutorial_pin_);
    tutorial_visible_ = true;
    tutorial_open_ = true;
    layoutPanelRack();
    header_.setRackState(!anyRackSectionOpen(), rack_compact_, true);
    if (!opening && !rackAnimation(tutorial_section_)) revealRackSection(tutorial_section_);
  }

  void revealRackSection(const RackSection& section, float trailing_visible_width = 0) {
    if (!section.isVisible() || !section.bodyOpen() || section.parent() == &tutorial_overlay_)
      return;
    const float left_clearance = tutorialLeadingClearance();
    const float right_clearance = tutorial_pin_ > 0 ? tutorial_section_.width() + 8 : 0;
    const float offset = panel_rack_.offset();
    const float available = panel_rack_.width() - left_clearance - right_clearance;
    const float visible_left = offset + left_clearance;
    const float visible_right = visible_left + available;
    const float trailing_edge = section.right() + trailing_visible_width;
    if (available <= 0 || (section.x() >= visible_left && trailing_edge <= visible_right))
      return;
    const float right_destination = trailing_edge - panel_rack_.width() + right_clearance;
    const float destination = trailing_visible_width > 0
        ? right_destination
        : section.x() < visible_left || section.width() >= available
            ? section.x() - left_clearance
            : right_destination;
    panel_rack_.setOffset(destination);
  }

  void closeTutorial() {
    tutorial_highlight_.clear();
    pending_send_jump_ = false;
    if (tutorial_open_) animateRackSection(tutorial_section_, false);
    tutorial_open_ = false;
    layoutPanelRack();
    header_.setRackState(!anyRackSectionOpen(), rack_compact_, false);
  }

  float tutorialLeadingClearance() const {
    return tutorial_pin_ < 0 ? tutorial_section_.width() + 8 : 0;
  }

  void setTutorialPin(int side) {
    // Preserve the rack position at the unobstructed edge when a guide is
    // taken out of the rack or placed back into it.
    const float leading = panel_rack_.offset() + tutorialLeadingClearance();
    const RackSection* anchor = nullptr;
    for (auto* section : rackSections()) {
      if (section == &tutorial_section_ || !section->isVisible() || section->right() <= leading)
        continue;
      if (!anchor || section->x() < anchor->x()) anchor = section;
    }
    const float anchor_offset = anchor ? leading - anchor->x() : 0;

    if (side != 0) {
      if (section_to_reveal_ == &tutorial_section_) section_to_reveal_ = nullptr;
      tutorial_side_ = side;
      // Moving to an overlay is a separate action. Establish its full clearance
      // before any tutorial link positions a target in the uncovered rack.
      if (tutorial_pin_ != side)
        std::erase_if(panel_animations_, [this](const auto& animation) {
          return animation.section == &tutorial_section_ && animation.opening;
        });
    }
    if ((tutorial_pin_ != 0) != (side != 0)) {
      rack_drag_.cancelIf(&tutorial_section_);
      tutorial_section_.draggable = side == 0;
      if (side) {
        panel_rack_.removeStrip(&tutorial_section_);
        panel_rack_.removeStrip(&tutorial_grip_);
        tutorial_overlay_.addChild(tutorial_section_);
        tutorial_overlay_.addChild(tutorial_grip_);
      } else {
        tutorial_overlay_.removeChild(&tutorial_section_);
        tutorial_overlay_.removeChild(&tutorial_grip_);
        panel_rack_.addStrip(&tutorial_section_);
        panel_rack_.addStrip(&tutorial_grip_);
        const auto sections = rackSections();
        const auto before = tutorial_side_ < 0
            ? static_cast<const visage::Frame*>(sections[static_cast<std::size_t>(layout_preferences_.rack_order.front())])
            : nullptr;
        MoveRackItemBefore(layout_preferences_.rack_order, [&](int id) {
          return sections[static_cast<std::size_t>(id)];
        }, &tutorial_section_, before);
      }
    }
    tutorial_pin_ = side;
    tutorial_section_.pin_side = side;
    tutorial_grip_.direction = side > 0 ? -1 : 1;
    layoutPanelRack();
    if (anchor)
      panel_rack_.setOffset(anchor->x() + anchor_offset - tutorialLeadingClearance());
  }

  const ChannelStrip* firstGuideChannel(const MixerPanel& panel) const {
    for (const auto& row : panel.rows())
      if (row->isVisible() && row->width() > 0) return row.get();
    return nullptr;
  }

  struct GuideAnchor {
    const visage::Frame* frame;
    visage::Bounds area;
  };

  GuideAnchor tutorialAnchor(tutorial::Target target) const {
    using tutorial::Target;
    const auto frame = [](const visage::Frame& control) {
      return GuideAnchor{&control, control.localBounds()};
    };
    switch (target) {
      case Target::Io: return {&header_, header_.guideIoBounds()};
      case Target::Connect: return frame(session_panel_.guideHost());
      case Target::Browser: return frame(server_browser_.guideFilter());
      case Target::Beat: return frame(chat_vote_.guideBeat());
      case Target::Vote: return frame(chat_vote_.vote);
      case Target::Chat: return frame(chat_panel_.guideMessageField());
      case Target::Masters: return frame(monitor_masters_.local);
      case Target::SendSettings:
        if (const auto* row = firstGuideChannel(input_panel_)) {
          return {row, row->guideSettingsDrawer()};
        }
        return frame(input_panel_.guideAddSend());
      case Target::Receive:
        if (const auto* row = firstGuideChannel(remote_panel_)) return frame(*row);
        return frame(remote_panel_);
      case Target::Record: return {&notes_panel_, notes_panel_.guideCaptureBounds()};
      case Target::RawExport: return {&inline_raw_exporter_, inline_raw_exporter_.guideBrowseBounds()};
      case Target::None: return {};
    }
    return {};
  }

  visage::Bounds tutorialAnchorBounds(const GuideAnchor& anchor) const {
    if (!anchor.frame || !anchor.frame->isDrawing()) return {};
    auto bounds = anchor.area * (anchor.frame->windowScale() / windowScale()) +
                  relativeBounds(anchor.frame).topLeft();
    for (auto* parent = anchor.frame->parent(); parent && parent != this; parent = parent->parent())
      bounds = bounds.intersection(relativeBounds(parent));
    if (tutorial_pin_ && anchor.frame != &header_) {
      auto viewport = relativeBounds(&panel_rack_);
      const float clearance = tutorialClearance() * panel_rack_.windowScale() / windowScale();
      const float left = tutorial_pin_ < 0 ? clearance : 0;
      bounds = bounds.intersection(visage::Bounds(
          viewport.x() + left, viewport.y(),
          std::max(0.0f, viewport.width() - clearance), viewport.height()));
    }
    return bounds;
  }

  void jumpFromTutorial(tutorial::Target target) {
    pending_send_jump_ = false;
    using tutorial::Target;
    if (target == Target::Io) {
      if (rack_compact_) peekHeader(true);
      tutorial_highlight_.show([this] { return tutorialAnchorBounds(tutorialAnchor(Target::Io)); });
      showPluginIoMenu();
      return;
    }
    RackSection* section = nullptr;
    if (target == Target::Connect || target == Target::Browser) {
      rack_visible_[0] = true;
      layout_preferences_.show_session_panel = true;
      section = &connect_section_;
      if (target == Target::Browser) server_browser_.setOpen(true);
    } else if (target == Target::Beat || target == Target::Vote || target == Target::Chat) {
      rack_visible_[1] = true;
      layout_preferences_.chat_collapsed = false;
      const auto view = target == Target::Beat ? ChatVotePanel::Beat :
                        target == Target::Vote ? ChatVotePanel::Vote : ChatVotePanel::Chat;
      layout_preferences_.chat_views |= 1 << view;
      chat_vote_.setLayout(layout_preferences_.chat_views, layout_preferences_.beat_chat_split);
      section = &chat_section_;
    } else if (target == Target::Masters) {
      if (!monitor_masters_.active(0)) {
        monitor_masters_.toggle(0);
        masters_section_.redraw();
      }
      rack_visible_[2] = true;
      layout_preferences_.masters_collapsed = false;
      section = &masters_section_;
    } else if (target == Target::SendSettings) {
      rack_visible_[3] = true;
      layout_preferences_.input_collapsed = false;
      if (input_panel_.rackChildrenCollapsed()) input_panel_.toggleRackChildren();
      if (!input_panel_.rackSettingsVisible()) input_panel_.toggleRackSettings();
      sends_section_.setSettingsActive(true);
      section = &sends_section_;
    } else if (target == Target::Receive) {
      rack_visible_[4] = true;
      layout_preferences_.remote_collapsed = false;
      if (remote_panel_.rackChildrenCollapsed()) remote_panel_.toggleRackChildren();
      section = &receive_section_;
    } else if (target == Target::Record || target == Target::RawExport) {
      rack_visible_[5] = true;
      layout_preferences_.show_recording_panel = true;
      section = &record_section_;
    }
    if (!section) return;
    if (!tutorial_pin_) setTutorialPin(tutorial_side_);
    applyPanelLayout(false);
    if (target == Target::SendSettings) {
      if (input_panel_.rackChildrenAnimating()) {
        pending_send_jump_ = true;
        return;
      }
      const auto* row = firstGuideChannel(input_panel_);
      input_panel_.revealGuideChannel(row ? *row : input_panel_.guideAddSend());
    }
    if (target == Target::Record || target == Target::RawExport) {
      const float y = target == Target::RawExport ? inline_raw_exporter_.y() : 0;
      const float max_offset = std::max(0.0f, recording_scroll_.scrollableHeight() -
                                              recording_scroll_.height());
      recording_scroll_.setYPosition(std::min(y, max_offset));
    }
    const float left = tutorialLeadingClearance();
    const float available = workspace_.width() - tutorialClearance();
    const float start = section->x() - left;
    panel_rack_.setOffset(start);
    const auto anchor = tutorialAnchor(target);
    if (anchor.frame && available > 0) {
      const float control_x = workspace_.relativeBounds(anchor.frame).x() + anchor.area.x();
      const float end = control_x + std::min(anchor.area.width(), available);
      if (end > left + available)
        panel_rack_.setOffset(panel_rack_.offset() + end - left - available);
    }
    tutorial_highlight_.show([this, target] { return tutorialAnchorBounds(tutorialAnchor(target)); });
  }

  float tutorialBodyWidth() const {
    const float desired = tutorial_width_ / workspace_.windowScale();
    if (tutorial_pin_) {
      const float rack_space = std::min(225.0f, workspace_.width() * 0.43f);
      const float maximum = workspace_.width() - rack_space - RackSection::kRailWidth - 8;
      return std::min(desired, std::max(140.0f, maximum));
    }
    return std::min(desired, std::max(240.0f, workspace_.width() - 225));
  }

  float tutorialClearance() const {
    return tutorialBodyWidth() + RackSection::kRailWidth + 8;
  }

  bool anyRackSectionOpen() const {
    const auto open = rackOpenStates();
    for (std::size_t i = 0; i < open.size(); ++i)
      if (open[i] && rackSectionVisible(i) && (i != 6 || !tutorial_pin_)) return true;
    return false;
  }

  bool rackSectionVisible(std::size_t index) const {
    return index < rack_visible_.size() ? rack_visible_[index] : tutorial_visible_;
  }

  void toggleAllRackSections() {
    const bool open = !anyRackSectionOpen();
    const auto previous = rackOpenStates();
    const auto sections = rackSections();
    for (std::size_t i = 0; i < sections.size(); ++i)
      if (rackSectionVisible(i) && (i != 6 || !tutorial_pin_) && previous[i] != open)
        animateRackSection(*sections[i], open);
    if (rack_visible_[0]) layout_preferences_.show_session_panel = open;
    if (rack_visible_[1]) layout_preferences_.chat_collapsed = !open;
    if (rack_visible_[2]) layout_preferences_.masters_collapsed = !open;
    if (rack_visible_[3]) layout_preferences_.input_collapsed = !open;
    if (rack_visible_[4]) layout_preferences_.remote_collapsed = !open;
    if (rack_visible_[5]) layout_preferences_.show_recording_panel = open;
    if (tutorial_visible_ && !tutorial_pin_) {
      tutorial_open_ = open;
      if (!open) {
        tutorial_highlight_.clear();
        pending_send_jump_ = false;
      }
    }
    applyPanelLayout(true);
  }

  void showRackVisibility() {
    std::vector<RackVisibilityMenu::Item> items;
    const auto add_tutorial = [&] { items.push_back({6, "Tutorials", tutorial_visible_}); };
    constexpr std::array labels = {"Connect Session", "Chat / Vote", "Monitor Masters",
                                   "Local Sends", "Remote Receive", "Record"};
    if (tutorial_pin_ < 0) add_tutorial();
    for (int id : layout_preferences_.rack_order) {
      const auto index = static_cast<std::size_t>(id);
      if (id == 6) {
        if (!tutorial_pin_) add_tutorial();
      } else {
        items.push_back({id, labels[index], rack_visible_[index]});
      }
    }
    if (tutorial_pin_ > 0) add_tutorial();
    visibility_menu_.setBounds(localBounds());
    visibility_menu_.show(header_.visibilityMenuAnchor() - positionInWindow(), std::move(items));
    footer_.setHelp({});
    header_.setVisibilityMenuActive(true);
  }

  void toggleRackMixer(bool& collapsed) {
    collapsed = !collapsed;
    applyPanelLayout(true);
  }

  float panelRackThumb() const {
    const float track = panel_rack_track_.width();
    return std::clamp(track * panel_rack_.width() /
                           std::max(1.0f, panel_rack_.contentWidth()),
                      std::min(30.0f, track), track);
  }

  void movePanelRackThumb(float x) {
    const float thumb = panelRackThumb();
    const float travel = panel_rack_track_.width() - thumb;
    if (travel > 0)
      panel_rack_.setOffset((x - thumb * 0.5f) / travel * panel_rack_.maximumOffset());
  }

  void attachAnimatedRackSection(RackSection& section, visage::Frame& body, bool& collapsed) {
    section.attach(body, [this, &section, &collapsed] {
      animateRackSection(section, collapsed, true);
      toggleRackMixer(collapsed);
    });
  }

  void animateRackSection(RackSection& section, bool opening, bool reveal = false) {
    if (opening && reveal) {
      section_to_reveal_ = &section;
      const float visible_left = panel_rack_.offset() + tutorialLeadingClearance();
      const float right_clearance = tutorial_pin_ > 0 ? tutorial_section_.width() + 8 : 0;
      const float visible_right = panel_rack_.offset() + panel_rack_.width() - right_clearance;
      reveal_start_right_ = visible_right;
      trailing_visible_width_ = section.right() > visible_left
          ? std::max(0.0f, std::min(visible_right, panel_rack_.contentWidth()) - section.right())
          : 0.0f;
    } else if (section_to_reveal_ == &section) {
      section_to_reveal_ = nullptr;
    }
    const auto active = std::find_if(panel_animations_.begin(), panel_animations_.end(),
                                     [&section](const auto& animation) {
                                       return animation.section == &section;
                                     });
    const PanelAnimation next{&section, std::chrono::steady_clock::now(),
                              std::max(0.0f, section.width() - RackSection::kRailWidth),
                              opening};
    if (active != panel_animations_.end())
      *active = next;
    else
      panel_animations_.push_back(next);
    if (panel_animations_.size() == 1) startTimer(16);
  }

  void timerCallback() override {
    const auto now = RackTime::now();
    std::erase_if(panel_animations_, [now](const auto& animation) {
      return now - animation.start >= kPanelAnimationDuration;
    });
    if (compact_header_slide_) {
      if (now - *compact_header_slide_ >= kPanelAnimationDuration) compact_header_slide_.reset();
      layoutCompactChrome();
    }
    if (panel_animations_.empty() && !compact_header_slide_) stopTimer();
    if (tutorial_pin_ && !tutorial_open_ && !rackAnimation(tutorial_section_))
      setTutorialPin(0);
    else
      layoutPanelRack();
    if (section_to_reveal_) {
      const auto& section = *section_to_reveal_;
      const bool crosses_start_edge = section.x() + section.expandedWidth() > reveal_start_right_;
      revealRackSection(section, crosses_start_edge ? trailing_visible_width_ : 0.0f);
      if (!rackAnimation(*section_to_reveal_)) section_to_reveal_ = nullptr;
    }
  }

  struct PanelAnimation {
    RackSection* section = nullptr;
    std::chrono::steady_clock::time_point start;
    float from_width = 0;
    bool opening = false;
  };

  const PanelAnimation* rackAnimation(const RackSection& section) const {
    const auto animation = std::find_if(panel_animations_.begin(), panel_animations_.end(),
        [&section](const auto& active) { return active.section == &section; });
    return animation == panel_animations_.end() ? nullptr : &*animation;
  }

  void layoutPanelRack() {
    const float rack_height = std::max(0.0f, workspace_.height() - 13.0f);
    panel_rack_.setBounds(0, 0, workspace_.width(), rack_height);
    panel_rack_track_.setBounds(0, rack_height + 1, workspace_.width(), 12);
    if (rack_compact_) layoutCompactNotification();
    const auto now = RackTime::now();
    const auto* tutorial_motion = rackAnimation(tutorial_section_);
    const bool pinned = tutorial_visible_ && tutorial_pin_ && (tutorial_open_ || tutorial_motion);
    const float pinned_body = tutorial_motion
        ? RackWidthAt(tutorial_motion->from_width, tutorial_open_ ? tutorialBodyWidth() : 0,
                      now - tutorial_motion->start)
        : tutorialBodyWidth();
    const float clearance = RackSection::kRailWidth + pinned_body + 8;
    float x = pinned && tutorial_pin_ < 0 ? clearance : 0;
    if (tutorial_overlay_.isVisible() != pinned) tutorial_overlay_.setVisible(pinned);
    tutorial_grip_.setShadowSide(pinned ? tutorial_pin_ : 0);
    if (pinned) {
      tutorial_overlay_.setBounds(0, 0, workspace_.width(), rack_height);
      const float section_width = clearance - 8;
      const float left = tutorial_pin_ < 0 ? 0 : workspace_.width() - section_width;
      tutorial_section_.place(left, 0, tutorialBodyWidth(), rack_height, tutorial_open_, pinned_body);
      if (!tutorial_section_.isVisible()) tutorial_section_.setVisible(true);
      tutorial_grip_.setBounds(tutorial_pin_ < 0 ? section_width : left - 8, 0, 8, rack_height);
      tutorial_grip_.setVisible(!tutorial_motion);
    }
    const auto sections = rackSections();
    const auto states = rackOpenStates();
    const std::array widths{
        340 + server_browser_.preferredWidth(), 340.0f, MonitorMastersPanel::kWidth,
        sends_width_ > 0 ? sends_width_ : input_panel_.preferredRackWidth(),
        receive_width_ > 0 ? receive_width_ : remote_panel_.preferredRackWidth(),
        340.0f, tutorialBodyWidth()};
    for (int id : layout_preferences_.rack_order) {
      const auto index = static_cast<std::size_t>(id);
      if (id == 6 && tutorial_pin_) continue;
      auto& section = *sections[index];
      const bool open = states[index];
      const bool visible = rackSectionVisible(index);
      if (section.isVisible() != visible) section.setVisible(visible);
      float animated_width = -1;
      const auto animation = std::find_if(panel_animations_.begin(), panel_animations_.end(),
                                          [&](const auto& active) {
                                            return active.section == &section;
                                          });
      if (animation != panel_animations_.end() && (!visible || animation->opening != open)) {
        panel_animations_.erase(animation);
      } else if (animation != panel_animations_.end()) {
        animated_width = RackWidthAt(animation->from_width, open ? widths[index] : 0,
                                     now - animation->start);
      }
      section.place(x, 0, widths[index], rack_height, open && visible, animated_width);
      if (visible) x += section.width() + 8;
    }
    const auto place_grip = [&](PanelWidthGrip& grip, const RackSection& section, bool open) {
      const bool transitioning = std::any_of(panel_animations_.begin(), panel_animations_.end(),
                                             [&](const auto& animation) {
                                               return animation.section == &section;
                                             });
      const bool visible = section.isVisible() && open && !transitioning;
      if (grip.isVisible() != visible) grip.setVisible(visible);
      grip.setBounds(section.right(), 0, 8, rack_height);
    };
    place_grip(sends_grip_, sends_section_, states[3]);
    place_grip(receive_grip_, receive_section_, states[4]);
    if (!tutorial_pin_) place_grip(tutorial_grip_, tutorial_section_, tutorial_open_);
    if (pinned && tutorial_pin_ > 0) x += clearance;

    panel_rack_.setContentWidth(std::max(0.0f, x - 8.0f));
  }

public:
  void restoreRackLayout(const std::string& layout) {
    if (!kNativeRack || !on_layout_changed_) return;
    layout_preferences_ = readHostLayout(layout);
    panel_animations_.clear();
    section_to_reveal_ = nullptr;
    for (std::size_t i = 0; i < rack_visible_.size(); ++i)
      rack_visible_[i] = !(layout_preferences_.hidden_rack_sections & (1 << i));
    tutorial_visible_ = !(layout_preferences_.hidden_rack_sections & (1 << 6));
    tutorial_open_ = layout_preferences_.tutorial_open;
    const int pin = tutorial_visible_ && tutorial_open_ ? layout_preferences_.tutorial_pin : 0;
    if (tutorial_pin_ != pin) {
      const auto saved_order = layout_preferences_.rack_order;
      setTutorialPin(pin);
      layout_preferences_.rack_order = saved_order;
    }
    tutorial_side_ = layout_preferences_.tutorial_side;
    sends_width_ = static_cast<float>(layout_preferences_.sends_width);
    receive_width_ = static_cast<float>(layout_preferences_.receive_width);
    tutorial_width_ = static_cast<float>(layout_preferences_.tutorial_width);
    input_panel_.setLocalRackOrder(layout_preferences_.local_send_order);
    remote_panel_.setRemoteRackOrder(layout_preferences_.remote_participant_order,
                                    layout_preferences_.remote_track_order);
    chat_vote_.setLayout(layout_preferences_.chat_views, layout_preferences_.beat_chat_split);
    monitor_masters_.setLayout(layout_preferences_.monitor_views, layout_preferences_.monitor_split);
    server_browser_.setSplit(layout_preferences_.server_split);
    input_panel_.setRackSettingsOpen(layout_preferences_.send_settings_open);
    remote_panel_.setRackSettingsOpen(layout_preferences_.receive_settings_open);
    sends_section_.setSettingsActive(input_panel_.rackSettingsVisible());
    receive_section_.setSettingsActive(remote_panel_.rackSettingsVisible());
    if (rack_compact_ != layout_preferences_.rack_compact) toggleRackCompact();
    setWorkspaceZoom(layout_preferences_.rack_zoom_percent);
  }

  static LayoutPreferences readHostLayout(const std::string& layout) {
    if (layout.empty()) return LoadNativeRackLayoutPreferences({});
    std::istringstream input(layout);
    return ReadLayoutPreferences(input);
  }

  void saveNativeLayout() {
    if (!persist_layout_preferences_ && !on_layout_changed_) return;
    auto& prefs = layout_preferences_;
    prefs.hidden_rack_sections = 0;
    for (std::size_t i = 0; i < prefs.rack_order.size(); ++i)
      if (!rackSectionVisible(i)) prefs.hidden_rack_sections |= 1 << i;
    prefs.rack_zoom_percent = zoom_percent_;
    prefs.sends_width = static_cast<int>(std::lround(sends_width_));
    prefs.receive_width = static_cast<int>(std::lround(receive_width_));
    prefs.tutorial_width = static_cast<int>(std::lround(tutorial_width_));
    prefs.tutorial_side = tutorial_side_;
    prefs.tutorial_pin = tutorial_pin_;
    prefs.tutorial_open = tutorial_open_;
    prefs.rack_compact = rack_compact_;
    prefs.send_settings_open = input_panel_.rackSettingsVisible();
    prefs.receive_settings_open = remote_panel_.rackSettingsVisible();
    prefs.local_send_order = input_panel_.localRackOrder();
    prefs.remote_participant_order = remote_panel_.participantRackOrder();
    prefs.remote_track_order = remote_panel_.remoteTrackRackOrder();
    if (on_layout_changed_) {
      std::ostringstream output;
      if (WriteLayoutPreferences(output, prefs)) on_layout_changed_(output.str());
    } else {
      SaveLayoutPreferences(layout_preferences_path_, prefs);
    }
  }

  void layoutServerLicence() {
    if (!server_license_overlay_.isVisible()) return;
    server_license_overlay_.setOnTop(true);
    server_license_overlay_.setBounds(localBounds());
  }

  void applyPanelLayout(bool save_preferences) {
    if (kNativeRack) {
      input_panel_.setCollapsed(layout_preferences_.input_collapsed);
      remote_panel_.setCollapsed(layout_preferences_.remote_collapsed);
      chat_panel_.setCollapsed(layout_preferences_.chat_collapsed);
      layoutPanelRack();
      header_.setPanelState(sessionPanelVisible(), recordingPanelVisible());
      header_.setRackState(!anyRackSectionOpen(), rack_compact_,
                           tutorial_open_ && tutorial_visible_);
      if (recovery_export_overlay_.isVisible()) {
        recovery_export_overlay_.setOnTop(true);
        recovery_export_overlay_.setBounds(0, 0, workspace_.width(), workspace_.height());
      }
      layoutServerLicence();
      workspace_.redrawAll();
      if (save_preferences) saveNativeLayout();
      return;
    }
    const auto configure_column = [](visage::Frame& column, bool visible, float grow) {
      column.setOnTop(false);
      column.layout().setWidth(visible ? visage::Dimension{} : 0_px);
      column.layout().setFlexGrow(visible ? grow : 0.0f);
      column.setVisible(visible);
    };
    const bool compact = compactMode();
    const bool show_session = compact ? compact_focus_ == CompactFocus::Session
                                      : layout_preferences_.show_session_panel;
    const bool show_recording = compact ? compact_focus_ == CompactFocus::Recording
                                        : layout_preferences_.show_recording_panel;
    const bool show_mixer = true;
    constexpr float open_panel_gap = 20.0f;
    if (show_session)
      workspace_.layout().setPaddingLeft(20_px);
    else
      workspace_.layout().setPaddingLeft(12_px);
    if (show_recording)
      workspace_.layout().setPaddingRight(20_px);
    else
      workspace_.layout().setPaddingRight(12_px);
    const int visible_side_panel_count =
        static_cast<int>(!compact && show_session) +
        static_cast<int>(!compact && show_recording);
    configure_column(left_column_, compact ? false : show_session, 0.22f);
    configure_column(recording_column_, compact ? false : show_recording, 0.22f);
    configure_column(right_column_, show_mixer,
                     1.0f - 0.22f * static_cast<float>(visible_side_panel_count));
    workspace_.computeLayout();
    if (compact && show_session) {
      left_column_.setVisible(true);
      left_column_.setOnTop(true);
      left_column_.setBounds(open_panel_gap, 0.0f,
                             std::min(430.0f, workspace_.width() -
                                                 2.0f * open_panel_gap),
                             workspace_.height());
    }
    else if (compact && show_recording) {
      const float panel_width =
          std::min(430.0f, workspace_.width() - 2.0f * open_panel_gap);
      recording_column_.setVisible(true);
      recording_column_.setOnTop(true);
      recording_column_.setBounds(
          workspace_.width() - panel_width - open_panel_gap - 22.0f, 0.0f,
          panel_width, workspace_.height());
    }
    if (!left_column_.isVisible())
      left_column_.setBounds(0.0f, 0.0f, 0.0f, 0.0f);
    if (!right_column_.isVisible())
      right_column_.setBounds(0.0f, 0.0f, 0.0f, 0.0f);
    if (!recording_column_.isVisible())
      recording_column_.setBounds(workspace_.width(), 0.0f, 0.0f, 0.0f);
    if (left_column_.isVisible()) {
      session_scroll_.computeLayout();
      session_scroll_.setScrollableHeight(
          std::max(610.0f, session_scroll_.height()), session_scroll_.height());
    }
    if (recording_column_.isVisible()) {
      recording_scroll_.computeLayout();
      recording_scroll_.setScrollableHeight(
          std::max(610.0f, recording_scroll_.height()), recording_scroll_.height());
    }
    constexpr float tab_width = 22.0f;
    session_tab_.setBounds(0.0f, workspace_.y(), tab_width, workspace_.height());
    recording_tab_.setBounds(width() - tab_width, workspace_.y(),
                              tab_width, workspace_.height());
    session_tab_.setActive(left_column_.isVisible());
    recording_tab_.setActive(recording_column_.isVisible());
    header_.setPanelState(left_column_.isVisible(), recording_column_.isVisible());
    if (right_column_.isVisible())
      applyRowLayout(false);
    if (recovery_export_overlay_.isVisible()) {
      recovery_export_overlay_.setOnTop(true);
      recovery_export_overlay_.setBounds(
          0.0f, 0.0f, workspace_.width(), workspace_.height());
    }
    layoutServerLicence();
    workspace_.redrawAll();
    redraw();
    if (save_preferences && persist_layout_preferences_)
      SaveLayoutPreferences(layout_preferences_path_, layout_preferences_);
  }

  void draw(visage::Canvas& canvas) override {
    canvas.setColor(visage::Brush::vertical(kPageGlow, kPage));
    canvas.fill(0.0f, 0.0f, width(), height());
  }

  std::vector<std::string> validateLayout() const {
    std::vector<std::string> errors;
    const auto checkContained = [&errors](const visage::Frame& parent,
                                          const visage::Frame& child) {
      if (!Contains(parent, child))
        errors.push_back(child.name() + " escapes " + parent.name());
    };

    checkContained(*this, header_area_);
    if (rack_compact_) {
      if (header_.isVisible())
        checkContained(compact_chrome_, header_);
    } else {
      checkContained(header_area_, header_);
    }
    if (!kNativeRack && session_ui_state_.audio_processing_paused)
      checkContained(header_area_, audio_processing_warning_);
    checkContained(*this, workspace_);
    if (kNativeRack) {
      if (!layout_preferences_.masters_collapsed && rack_visible_[2] &&
          (!monitor_masters_.isDrawing() || monitor_masters_.local.height() < 100.0f))
        errors.emplace_back("open Monitor Masters has no visible fader area");
      if (!header_.metronomeButtonVisible())
        errors.emplace_back("top bar controls overlap at this window width");
      if (!chat_vote_.validLayout())
        errors.emplace_back("Chat / Vote controls exceed the panel bounds");
      checkContained(workspace_, panel_rack_);
      checkContained(workspace_, panel_rack_track_);
      if (footer_.isVisible())
        checkContained(*this, footer_);
      if (recording_column_.isVisible()) {
        checkContained(recording_column_, recording_scroll_);
        if (inline_raw_exporter_.y() < notes_panel_.bottom() - 1 ||
            inline_raw_exporter_.width() < 200 ||
            inline_raw_exporter_.height() < RecoveryExportOverlay::kInlineHeight - 1 ||
            inline_raw_exporter_.bottom() > recording_scroll_.scrollableHeight() + 1)
          errors.emplace_back("inline RAW exporter exceeds the Record scroll content");
      }
      float previous_end = 0.0f;
      const std::array sections{&connect_section_, &chat_section_, &masters_section_, &sends_section_,
                                &receive_section_, &record_section_, &tutorial_section_};
      for (int id : layout_preferences_.rack_order) {
        if (id == 6 && tutorial_pin_) continue;
        const auto* section = sections[static_cast<std::size_t>(id)];
        if (!section->isVisible()) continue;
        if (section->x() < previous_end || section->width() < RackSection::kRailWidth)
          errors.emplace_back(section->name() + " is out of order or narrower than its rail");
        previous_end = section->right();
      }
      if (panel_rack_.offset() > panel_rack_.maximumOffset())
        errors.emplace_back("panel rack scroll is out of bounds");
      return errors;
    }
    if (left_column_.isVisible())
      checkContained(workspace_, left_column_);
    if (right_column_.isVisible())
      checkContained(workspace_, right_column_);
    if (recording_column_.isVisible())
      checkContained(workspace_, recording_column_);
    if (left_column_.isVisible())
      checkContained(left_column_, session_scroll_);
    if (recording_column_.isVisible())
      checkContained(recording_column_, recording_scroll_);
    if (right_column_.isVisible()) {
      checkContained(right_column_, input_panel_);
      checkContained(right_column_, remote_panel_);
      checkContained(right_column_, chat_panel_);
    }

    if (!header_.metronomeButtonVisible())
      errors.emplace_back("metronome toggle is hidden at this window width");
    if (session_ui_state_.audio_processing_paused &&
        audio_processing_warning_.height() < 43.0f)
      errors.emplace_back("audio processing warning is not visible");

    if (left_column_.isVisible() && left_column_.width() < 120.0f)
      errors.emplace_back("visible session column is too narrow");
    if (left_column_.isVisible() && session_panel_.width() < 120.0f)
      errors.emplace_back("visible session panel is too narrow");
    if (left_column_.isVisible() && !session_panel_.isDrawing())
      errors.emplace_back("visible session panel is not drawing");
    if (recording_column_.isVisible() && recording_column_.width() < 120.0f)
      errors.emplace_back("visible recording column is too narrow");
    if (recording_column_.isVisible() && notes_panel_.width() < 120.0f)
      errors.emplace_back("visible recording panel is too narrow");
    if (recording_column_.isVisible() && !notes_panel_.isDrawing())
      errors.emplace_back("visible recording panel is not drawing");

    if (!compactMode() && left_column_.isVisible() && Overlaps(left_column_, right_column_))
      errors.emplace_back("session and mixer workspace columns overlap");
    if (!compactMode() && recording_column_.isVisible() &&
        Overlaps(right_column_, recording_column_))
      errors.emplace_back("mixer and recording workspace columns overlap");
    if (Overlaps(input_panel_, remote_panel_))
      errors.emplace_back("input and remote mixer panels overlap");
    if (Overlaps(remote_panel_, chat_panel_))
      errors.emplace_back("remote mixer and chat panels overlap");

    const auto checkRows = [&errors](const MixerPanel& panel) {
      for (const auto& row : panel.rows()) {
        if (!row->isVisible())
          continue;
        const float minimum_width = kNativeRack ? kRackStripWidth : 320.0f;
        if (row->width() < minimum_width)
          errors.push_back(row->name() + " is narrower than its minimum width");
        if (row->height() < 100.0f)
          errors.push_back(row->name() + " is shorter than 100 pixels");
      }
    };
    if (!input_panel_.collapsed())
      checkRows(input_panel_);
    if (!remote_panel_.collapsed())
      checkRows(remote_panel_);

    return errors;
  }

  std::vector<std::string> validateSettingsZoomLayout() {
    std::vector<std::string> errors;
    if (!kNativeRack || input_panel_.rows().empty() || remote_panel_.rows().empty()) return errors;
    const int original_zoom = zoom_percent_;
    for (const int zoom : {50, 150}) {
      setWorkspaceZoom(zoom);
      for (auto* panel : {&input_panel_, &remote_panel_})
        for (const auto& row : panel->rows()) row->advanceMeterAnimation(0.25f);
      auto& send = *input_panel_.rows().front();
      auto& receive = *remote_panel_.rows().front();
      const auto send_y = send.rackControlYInWindow();
      const auto receive_y = receive.rackControlYInWindow();
      const auto at_zoom = " at " + std::to_string(zoom) + "% zoom";
      if (!send.settingsFooterHasClearance() || !receive.settingsFooterHasClearance())
        errors.emplace_back("Settings tab is too close to the channel buttons" + at_zoom);
      for (std::size_t i = 0; i < send_y.size(); ++i) {
        if (std::abs(send_y[i] - receive_y[i]) > 1.0f) {
          errors.emplace_back("Send and Receive controls are vertically misaligned" + at_zoom);
          break;
        }
      }
      for (auto* row : {&send, &receive}) {
        auto overlay_errors = row->validateSettingsOverlay();
        for (auto& error : overlay_errors) errors.push_back(std::move(error) + at_zoom);
      }
    }
    setWorkspaceZoom(original_zoom);
    return errors;
  }

  std::vector<std::string> validateInteractions() {
    std::vector<std::string> errors;
    const LayoutPreferences original_layout_preferences = layout_preferences_;
    auto interval_errors = header_.validateIntervalTiming();
    errors.insert(errors.end(), interval_errors.begin(), interval_errors.end());
    const auto checkRows = [&errors](MixerPanel& panel) {
      if (panel.rows().empty()) {
        errors.push_back(panel.name() + " has no row available for interaction checks");
        return;
      }
      auto row_errors = panel.rows().front()->validateInteractions();
      errors.insert(errors.end(), row_errors.begin(), row_errors.end());
      auto settings_errors = panel.rows().front()->validateSettingsOverlay();
      errors.insert(errors.end(), settings_errors.begin(), settings_errors.end());
      if (!kNativeRack || panel.rows().size() < 2) return;
      std::vector<bool> original_settings;
      for (const auto& row : panel.rows()) original_settings.push_back(row->rackSettingsOpen());
      panel.rows().front()->setRackSettingsVisible(false);
      panel.rows()[1]->setRackSettingsVisible(true);
      panel.toggleRackSettings();
      if (!panel.rackSettingsVisible())
        errors.emplace_back(panel.name() + " gear did not open all settings from a mixed state");
      panel.toggleRackSettings();
      if (std::any_of(panel.rows().begin(), panel.rows().end(),
                      [](const auto& row) { return row->rackSettingsOpen(); }))
        errors.emplace_back(panel.name() + " gear did not close all settings");
      for (std::size_t i = 0; i < panel.rows().size(); ++i)
        panel.rows()[i]->setRackSettingsVisible(original_settings[i]);
    };
    checkRows(input_panel_);
    checkRows(remote_panel_);

    if (!kNativeRack && session_panel_.height() > 300.0f) {
      auto session_errors = session_panel_.validateMetronomeHitTesting();
      errors.insert(errors.end(), session_errors.begin(), session_errors.end());
      auto vote_errors = session_panel_.validateTimingVoteCapability();
      errors.insert(errors.end(), vote_errors.begin(), vote_errors.end());
    }

    if (kNativeRack) {
      const auto slider = RackMonitorPresentation::forHeight(534, RackMonitorMode::Slider);
      const auto rotary = RackMonitorPresentation::forHeight(535, RackMonitorMode::Slider);
      const auto idle = RackMonitorPresentation::forHeight(780, RackMonitorMode::Rotary);
      const auto retained = RackMonitorPresentation::forHeight(780, RackMonitorMode::Fader);
      const auto exited = RackMonitorPresentation::forHeight(769, RackMonitorMode::Fader);
      if (slider.mode != RackMonitorMode::Slider || rotary.mode != RackMonitorMode::Rotary ||
          idle.mode != RackMonitorMode::Rotary || retained.mode != RackMonitorMode::Fader ||
          exited.mode != RackMonitorMode::Rotary || rotary.diameter < 48)
        errors.emplace_back("shared monitor presentation lost its sizing or hysteresis");
      toggleRackCompact();
      if (header_.isVisible() || !header_reveal_.isVisible() ||
          header_reveal_.height() <= 6 ||
          (!footer_.hasStatus() && footer_.isVisible()))
        errors.emplace_back("compact mode did not hide header and idle footer");
      peekHeader(true);
      if (!header_.isVisible() || header_.parent() != &compact_chrome_)
        errors.emplace_back("compact mode did not reveal the header overlay");
      peekHeader(false);
      toggleRackCompact();
      if (!header_.isVisible() || header_.parent() != &header_area_)
        errors.emplace_back("leaving compact mode did not restore the header");
      const bool initial_warning = footer_.audioPaused();
      toggleRackCompact();
      const auto compact_rack_bounds = panel_rack_.nativeLocalBounds();
      footer_.setAudioPaused(true);
      updateFooterLayout();
      if (panel_rack_.nativeLocalBounds() != compact_rack_bounds ||
          relativeBounds(&footer_).bottom() > relativeBounds(&panel_rack_track_).y())
        errors.emplace_back("compact warning resized the rack or covered its scrollbar");
      visage::MouseEvent dismiss;
      dismiss.button_id = visage::kMouseButtonLeft;
      footer_.mouseDown(dismiss);
      if (!footer_.hasStatus())
        errors.emplace_back("click dismissed an active audio warning");
      if (!footer_.isVisible() || footer_.bottom() > height() ||
          header_.isVisible() || audio_processing_warning_.parent() != nullptr)
        errors.emplace_back("the paused audio warning did not appear in the compact footer");
      footer_.setAudioPaused(false);
      updateFooterLayout();
      if (!footer_.hasStatus() && footer_.isVisible())
        errors.emplace_back("the compact footer stayed open after audio resumed");
      footer_.showStatus("Compact notification test");
      updateFooterLayout();
      if (!footer_.isVisible() || panel_rack_.nativeLocalBounds() != compact_rack_bounds)
        errors.emplace_back("compact status did not appear without resizing the rack");
      footer_.mouseDown(dismiss);
      if (footer_.isVisible() || panel_rack_.nativeLocalBounds() != compact_rack_bounds)
        errors.emplace_back("dismissing a compact status did not leave the rack unchanged");
      footer_.setAudioPaused(initial_warning);
      toggleRackCompact();

      const auto io = header_.guideIoBounds();
      visage::MouseEvent hover;
      hover.event_frame = &header_;
      hover.window_position = header_.positionInWindow() + visage::Point(io.xCenter(), io.yCenter());
      header_.processMouseMove(hover);
      if (!footer_.hasStatus() && !footer_.message().starts_with("Choose the number of inputs"))
        errors.emplace_back("hovering DAW I/O did not reach the footer through its parent");
      footer_.setAudioPaused(true);
      if (!footer_.message().starts_with("Audio processing paused"))
        errors.emplace_back("footer help hid the audio warning");
      footer_.setAudioPaused(initial_warning);
      header_.processMouseExit(hover);
      if (!footer_.hasStatus() && !footer_.message().empty())
        errors.emplace_back("footer help remained after the pointer exited");

      layout_preferences_.input_collapsed = true;
      layout_preferences_.remote_collapsed = true;
      applyPanelLayout(false);
      visage::MouseEvent rail_click;
      rail_click.button_id = visage::kMouseButtonLeft;
      rail_click.button_state = visage::kMouseButtonLeft;
      const auto click_rail = [&](RackSection& section) {
        rail_click.position = {25, section.height() - 26};
        section.mouseDown(rail_click);
      };
      click_rail(sends_section_);
      click_rail(receive_section_);
      if (panel_animations_.size() != 2)
        errors.emplace_back("mixer rails did not start independent expand animations");
      for (auto& motion : panel_animations_)
        motion.start = std::chrono::steady_clock::now() - std::chrono::milliseconds(75);
      timerCallback();
      if (sends_section_.width() <= RackSection::kRailWidth ||
          sends_section_.width() >= RackSection::kRailWidth + input_panel_.preferredRackWidth() ||
          receive_section_.width() <= RackSection::kRailWidth ||
          receive_section_.width() >= RackSection::kRailWidth + remote_panel_.preferredRackWidth())
        errors.emplace_back("mixer rails did not reveal intermediate panel widths");
      click_rail(sends_section_);
      click_rail(receive_section_);
      for (auto& motion : panel_animations_)
        motion.start = std::chrono::steady_clock::now() - kPanelAnimationDuration;
      timerCallback();
      if (!panel_animations_.empty() || sends_section_.width() != RackSection::kRailWidth ||
          receive_section_.width() != RackSection::kRailWidth)
        errors.emplace_back("mixer rails did not finish collapsing after a reversal");
      layout_preferences_.show_session_panel = false;
      layout_preferences_.show_recording_panel = false;
      layout_preferences_.chat_collapsed = true;
      layout_preferences_.masters_collapsed = true;
      const bool was_tutorial_open = tutorial_open_;
      tutorial_open_ = false;
      applyPanelLayout(false);
      toggleAllRackSections();
      if (panel_animations_.size() != layout_preferences_.rack_order.size())
        errors.emplace_back("Expand All did not start the shared panel animations");
      for (auto& motion : panel_animations_)
        motion.start = std::chrono::steady_clock::now() - std::chrono::milliseconds(50);
      timerCallback();
      toggleAllRackSections();
      for (auto& motion : panel_animations_)
        motion.start = std::chrono::steady_clock::now() - kPanelAnimationDuration;
      timerCallback();
      if (anyRackSectionOpen() || !panel_animations_.empty())
        errors.emplace_back("Collapse All did not finish when reversing Expand All");

      const int starting_zoom = zoom_percent_;
      const auto header_bounds = header_.nativeLocalBounds();
      const auto footer_bounds = footer_.nativeLocalBounds();
      const auto workspace_bounds = workspace_.nativeLocalBounds();
      for (int zoom : {50, 95, 150}) {
        setWorkspaceZoom(zoom);
        const auto viewport = BoundsInWindow(panel_rack_track_);
        const visage::Point probe(viewport.x() + 4, viewport.y() + 4);
        if (std::abs(panel_rack_.windowScale() - zoom / 100.0f) > 0.001f ||
            header_.nativeLocalBounds() != header_bounds ||
            footer_.nativeLocalBounds() != footer_bounds ||
            workspace_.nativeLocalBounds() != workspace_bounds ||
            server_license_overlay_.parent() != this ||
            std::abs(server_license_overlay_.windowScale() - 1.0f) > 0.001f ||
            std::abs(tutorial_panel_.windowScale() - 1.0f) > 0.001f ||
            frameAtPoint(fromWindow(probe)) != &panel_rack_track_ ||
            std::abs(panel_rack_track_.fromWindow(probe).x * panel_rack_.windowScale() - 4) > 0.01f)
          errors.emplace_back("workspace zoom changed the chrome or lost the scrollbar hit target");
      }
      setWorkspaceZoom(95);
      layout_preferences_.input_collapsed = false;
      applyPanelLayout(false);
      if (!input_panel_.validateAllSendsButtons())
        errors.emplace_back("ALL SENDS buttons did not reach their shared strip callbacks");
      layout_preferences_.input_collapsed = true;
      applyPanelLayout(false);
      panel_rack_.setOffset(0);
      visage::MouseEvent drag = rail_click;
      drag.position = {25, 25};
      drag.window_position = sends_section_.positionInWindow() +
                             drag.position * sends_section_.windowScale();
      sends_section_.processMouseDown(drag);
      drag.window_position.x = chat_section_.positionInWindow().x + 1;
      sends_section_.processMouseDrag(drag);
      if (sends_section_.region()->isVisible() ||
          sends_section_.x() <= chat_section_.x())
        errors.emplace_back("rack drag did not preview the move separately from the layout");
      sends_section_.processMouseUp(drag);
      if (!sends_section_.region()->isVisible() || sends_section_.x() >= chat_section_.x())
        errors.emplace_back("rack drag did not place Local Sends before Chat / Vote");
      setWorkspaceZoom(starting_zoom);

      tutorial_open_ = was_tutorial_open;
      layout_preferences_ = original_layout_preferences;
      applyPanelLayout(false);

      showRackVisibility();
      if (!visibility_menu_.isVisible())
        errors.emplace_back("Show / Hide Sections did not open");
      if (!visibility_menu_.validateOrder(layout_preferences_.rack_order))
        errors.emplace_back("Show / Hide Sections did not follow rack order");
      visibility_menu_.clickItemForVerification(6);
      if (tutorial_section_.isVisible())
        errors.emplace_back("Show / Hide Sections did not hide Tutorials");
      visibility_menu_.clickItemForVerification(6);
      visibility_menu_.onDismiss();

      const float initial_offset = panel_rack_.offset();
      const bool initial_record_visibility = rack_visible_[5];
      RackVerticalScroll nested_scroll("scroll-axis-verification");
      nested_scroll.setBounds(0, 0, 120, 100);
      nested_scroll.setScrollableHeight(300);
      visage::MouseEvent wheel;
      wheel.wheel_momentum = true;
      wheel.precise_wheel_delta_x = -2;
      wheel.precise_wheel_delta_y = -0.25f;
      if (nested_scroll.mouseWheel(wheel) || nested_scroll.yPosition() != 0)
        errors.emplace_back("horizontal trackpad gesture was consumed by a vertical panel");
      wheel.precise_wheel_delta_x = 0;
      wheel.precise_wheel_delta_y = -2;
      if (!nested_scroll.mouseWheel(wheel) || nested_scroll.yPosition() <= 0)
        errors.emplace_back("vertical trackpad gesture did not scroll the vertical panel");
      if (!panel_rack_.validateScrollTranslation())
        errors.emplace_back("rack scrolling moved content through a resize or missed an edge");
      setWorkspaceZoom(95);
      openTutorial();
      if (!tutorial_panel_.validateNavigation())
        errors.emplace_back("tutorial links overlapped the article, or navigation failed");
      jumpFromTutorial(tutorial::Target::Record);
      if (!tutorial_overlay_.isVisible() || tutorial_section_.parent() != &tutorial_overlay_ ||
          tutorial_highlight_.outline().width() <= 0)
        errors.emplace_back("tutorial jump did not highlight the Record capture options");
      jumpFromTutorial(tutorial::Target::RawExport);
      if (recording_scroll_.yPosition() <= 0 || tutorial_highlight_.outline().height() <= 0)
        errors.emplace_back("RAW exporter guide link did not reveal its browse control");
      const auto check_rack_limits = [&](int side) {
        setTutorialPin(side);
        float first = panel_rack_.contentWidth();
        float last = 0;
        for (const auto* section : rackSections()) {
          if (section == &tutorial_section_ || !section->isVisible()) continue;
          first = std::min(first, section->x());
          last = std::max(last, section->right());
        }
        const float left = side < 0 ? tutorialClearance() : 0;
        const float right = side > 0 ? tutorialClearance() : 0;
        panel_rack_.setOffset(0);
        if (first + 1 < left || panel_rack_.offset() != 0)
          errors.emplace_back("pinned tutorial hid the start of the rack");
        panel_rack_.setOffset(panel_rack_.maximumOffset());
        if (last - panel_rack_.offset() > panel_rack_.width() - right + 1)
          errors.emplace_back("pinned tutorial hid the end of the rack");
      };
      check_rack_limits(-1);
      check_rack_limits(1);
      const auto before_fold = layout_preferences_;
      toggleAllRackSections();
      if (!tutorial_open_ || tutorial_pin_ != 1 || rackAnimation(tutorial_section_))
        errors.emplace_back("Collapse All affected the pinned tutorial");
      layout_preferences_ = before_fold;
      panel_animations_.clear();
      applyPanelLayout(false);
      closeTutorial();
      for (auto& motion : panel_animations_)
        motion.start = RackTime::now() - kPanelAnimationDuration / 2;
      timerCallback();
      if (!tutorial_overlay_.isVisible() || tutorial_section_.width() <= RackSection::kRailWidth ||
          tutorial_section_.width() >= RackSection::kRailWidth + tutorialBodyWidth())
        errors.emplace_back("pinned tutorial did not animate through an intermediate width");
      for (auto& motion : panel_animations_)
        motion.start = RackTime::now() - kPanelAnimationDuration;
      timerCallback();
      if (tutorial_overlay_.isVisible() || tutorial_section_.parent() == &tutorial_overlay_ ||
          tutorial_panel_.isVisible())
        errors.emplace_back("closing a pinned tutorial did not return its rail to the rack");
      panel_rack_.setOffset(panel_rack_.maximumOffset());
      openTutorial();
      for (auto& motion : panel_animations_)
        motion.start = RackTime::now() - kPanelAnimationDuration;
      timerCallback();
      const float visible_right = panel_rack_.offset() + panel_rack_.width();
      if (tutorial_section_.x() < panel_rack_.offset() - 1 ||
          std::min(tutorial_section_.right(), tutorial_section_.x() + panel_rack_.width()) >
              visible_right + 1)
        errors.emplace_back("opening Tutorials at the right edge left its content outside the viewport");
      const auto test_order = layout_preferences_.rack_order;
      auto& order = layout_preferences_.rack_order;
      const auto record_position = std::find(order.begin(), order.end(), 5);
      std::rotate(record_position, record_position + 1, order.end());
      layout_preferences_.show_recording_panel = false;
      applyPanelLayout(false);
      panel_rack_.setOffset(panel_rack_.maximumOffset());
      click_rail(record_section_);
      for (auto& motion : panel_animations_)
        motion.start = RackTime::now() - kPanelAnimationDuration;
      timerCallback();
      if (!record_section_.bodyOpen() ||
          std::min(record_section_.right(), record_section_.x() + panel_rack_.width()) >
              panel_rack_.offset() + panel_rack_.width() + 1)
        errors.emplace_back("opening Record at the right edge left its content offscreen");

      closeTutorial();
      const auto tutorial_position = std::find(order.begin(), order.end(), 6);
      std::rotate(tutorial_position, tutorial_position + 1, order.end());
      layout_preferences_.show_recording_panel = false;
      applyPanelLayout(false);
      for (auto& motion : panel_animations_)
        motion.start = RackTime::now() - kPanelAnimationDuration;
      timerCallback();
      panel_rack_.setOffset(panel_rack_.maximumOffset());
      const float closed_edge_offset = panel_rack_.offset();
      click_rail(record_section_);
      for (auto& motion : panel_animations_)
        motion.start = RackTime::now() - kPanelAnimationDuration / 2;
      timerCallback();
      if (panel_rack_.offset() <= closed_edge_offset ||
          std::abs(panel_rack_.offset() - panel_rack_.maximumOffset()) > 1 ||
          record_section_.width() >= RackSection::kRailWidth + 340)
        errors.emplace_back("rack edge did not scroll during the panel width animation");
      for (auto& motion : panel_animations_)
        motion.start = RackTime::now() - kPanelAnimationDuration;
      timerCallback();
      if (!record_section_.bodyOpen() ||
          std::abs(panel_rack_.offset() - panel_rack_.maximumOffset()) > 1)
        errors.emplace_back("opening the second-to-last panel hid the final rail");
      order = test_order;
      tutorial_side_ = -1;
      setWorkspaceZoom(starting_zoom);
      rack_visible_[5] = initial_record_visibility;
      layout_preferences_ = original_layout_preferences;
      applyPanelLayout(false);
      panel_rack_.setOffset(initial_offset);

      monitor_masters_.setLayout(3, 0.25f);
      if (!monitor_masters_.splitKeepsControlsVisible())
        errors.emplace_back("the minimum Monitor Masters split clipped the fader controls");
      monitor_masters_.setLayout(3, 1.0f);
      if (!monitor_masters_.splitKeepsControlsVisible())
        errors.emplace_back("the maximum Monitor Masters split left space below its strips");
      monitor_masters_.setLayout(1, 0.5f);
      if (monitor_masters_.toggle(0) || !monitor_masters_.toggle(1) ||
          monitor_masters_.viewMask() != 3 || !monitor_masters_.toggle(0) ||
          monitor_masters_.toggle(1) || monitor_masters_.viewMask() != 2)
        errors.emplace_back("Monitor Masters did not keep one view visible");
      monitor_masters_.setLayout(layout_preferences_.monitor_views, layout_preferences_.monitor_split);

      const auto saved_state = session_ui_state_;
      session_ui_state_.local_inputs.clear();
      session_ui_state_.active_daw_input_channel_count = 4;
      session_ui_state_.server_max_local_channels = 4;
      if (nextSendMapping() != std::pair{0, 2})
        errors.emplace_back("Add Send did not prefer an available stereo pair");
      session_ui_state_.active_daw_input_channel_count = 1;
      if (nextSendMapping() != std::pair{0, 1})
        errors.emplace_back("Add Send did not fall back to the available mono input");
      session_ui_state_.server_max_local_channels = 0;
      if (nextSendMapping())
        errors.emplace_back("Add Send offered a route at the server limit");
      session_ui_state_ = saved_state;

      if (!chat_vote_.vote.validateVote())
        errors.emplace_back("Vote did not respect connection capability or submit the edited values");
      chat_vote_.setLayout(1, 0.55f);
      if (chat_vote_.toggle(ChatVotePanel::Beat) || chat_vote_.viewMask() != 1)
        errors.emplace_back("Chat / Vote allowed all three views to turn off");
      chat_vote_.setLayout(7, 0.55f);
      if (!chat_vote_.validLayout())
        errors.emplace_back("All three Chat / Vote views do not fit together");
      chat_vote_.setLayout(layout_preferences_.chat_views, layout_preferences_.beat_chat_split);
    }
    auto participant_errors = remote_panel_.validateParticipantInteractions();
    errors.insert(errors.end(), participant_errors.begin(), participant_errors.end());
    if (notes_panel_.width() > 100.0f) {
      auto utility_errors = notes_panel_.validateInteractions();
      errors.insert(errors.end(), utility_errors.begin(), utility_errors.end());
    }

    visage::MouseEvent event;
    event.button_id = visage::kMouseButtonLeft;
    event.button_state = visage::kMouseButtonLeft;
    const auto original_callbacks = ui_callbacks_;
    int connect_requests = 0;
    int disconnect_requests = 0;
    int save_requests = 0;
    int reload_requests = 0;
    ConnectionUiDraft received_draft;
    ui_callbacks_ = {
        .on_connect_requested = [&](const ConnectionUiDraft& draft) {
          ++connect_requests;
          received_draft = draft;
        },
        .on_disconnect_requested = [&] { ++disconnect_requests; },
        .on_save_requested = [&](const ConnectionUiDraft& draft) {
          ++save_requests;
          received_draft = draft;
        },
        .on_reload_requested = [&] { ++reload_requests; },
    };
    SessionUiState interaction_state = session_ui_state_;
    interaction_state.uses_live_backend = true;
    interaction_state.host = "interaction.test:2049";
    interaction_state.user = "interaction-user";
    interaction_state.password = "interaction-pass";
    interaction_state.connect_enabled = true;
    interaction_state.disconnect_enabled = false;
    interaction_state.replace_form_fields = true;
    session_panel_.setState(interaction_state);
    if (session_panel_.draft().host != interaction_state.host ||
        session_panel_.draft().user != interaction_state.user ||
        session_panel_.draft().password != interaction_state.password)
      errors.emplace_back("Session panel did not retain the connection draft");
    if (session_panel_.onConnectRequested) session_panel_.onConnectRequested();
    if (session_panel_.onSaveRequested)
      session_panel_.onSaveRequested(session_panel_.draft());
    if (session_panel_.onReloadRequested) session_panel_.onReloadRequested();
    if (connect_requests != 1 || save_requests != 1 || reload_requests != 1)
      errors.emplace_back("Session panel did not route Connect, Save, and Reload actions");
    if (received_draft.host != interaction_state.host ||
        received_draft.user != interaction_state.user ||
        received_draft.password != interaction_state.password)
      errors.emplace_back("Session panel actions did not retain the edited draft");

    interaction_state.connect_enabled = false;
    interaction_state.disconnect_enabled = true;
    interaction_state.replace_form_fields = false;
    session_panel_.setState(interaction_state);
    if (session_panel_.onDisconnectRequested) session_panel_.onDisconnectRequested();
    if (session_panel_.onSaveRequested)
      session_panel_.onSaveRequested(session_panel_.draft());
    if (disconnect_requests != 1 || save_requests != 2)
      errors.emplace_back("Session panel did not keep Save available while connected");
    ui_callbacks_ = original_callbacks;
    SessionUiState restored_session_state = session_ui_state_;
    restored_session_state.replace_form_fields = true;
    session_panel_.setState(restored_session_state);

    if (kNativeRack) {
      const float original_offset = panel_rack_.offset();
      if (panel_rack_.maximumOffset() > 0.0f) {
        panel_rack_.setOffset(0.0f);
        event.precise_wheel_delta_x = -1.0f;
        if (!panel_rack_.mouseWheel(event) || panel_rack_.offset() <= 0.0f)
          errors.emplace_back("horizontal wheel input did not move the panel rack");
        event.precise_wheel_delta_x = 0.0f;
        event.precise_wheel_delta_y = -1.0f;
        if (panel_rack_.mouseWheel(event))
          errors.emplace_back("the panel rack consumed vertical wheel input");
      }
      layout_preferences_.masters_collapsed = false;
      applyPanelLayout(false);
      const auto previous_callbacks = ui_callbacks_;
      const double previous_click_gain = session_ui_state_.metronome_level;
      int master_gain_changes = 0;
      ui_callbacks_.on_local_monitor_master_changed = [&](double) { ++master_gain_changes; };
      ui_callbacks_.on_remote_return_changed = [&](double) { ++master_gain_changes; };
      ui_callbacks_.on_metronome_level_changed = [&](double) { ++master_gain_changes; };
      for (auto* strip : {&monitor_masters_.local, &monitor_masters_.remote, &monitor_masters_.click}) {
        event.position = {36.0f, 108.0f};
        strip->mouseDown(event);
        strip->mouseUp(event);
      }
      if (master_gain_changes != 3)
        errors.emplace_back("Monitor Masters did not route all three gain controls");
      ui_callbacks_ = previous_callbacks;
      session_ui_state_.metronome_level = previous_click_gain;
      const bool was_open = sessionPanelVisible();
      event.position = {25, connect_section_.height() / 2};
      event.window_position = connect_section_.positionInWindow() + event.position;
      connect_section_.processMouseDown(event);
      connect_section_.processMouseUp(event);
      if (sessionPanelVisible() == was_open)
        errors.emplace_back("clicking the connect rail did not toggle its body");
      connect_section_.processMouseDown(event);
      connect_section_.processMouseUp(event);
      panel_animations_.clear();
      stopTimer();
      layout_preferences_ = original_layout_preferences;
      applyPanelLayout(false);
      panel_rack_.setOffset(original_offset);
      return errors;
    }

    const bool original_session_visibility = sessionPanelVisible();
    const float mixer_width_with_both_panels = right_column_.width();
    event.position = { 12.0f, session_tab_.height() * 0.5f };
    session_tab_.mouseDown(event);
    if (sessionPanelVisible() == original_session_visibility)
      errors.emplace_back("Session panel toggle did not change the session column");
    if (!compactMode() && original_session_visibility &&
        right_column_.width() <= mixer_width_with_both_panels)
      errors.emplace_back("mixer column did not grow after hiding the session column");
    session_tab_.mouseDown(event);
    if (sessionPanelVisible() != original_session_visibility)
      errors.emplace_back("Session panel toggle did not restore its original state");

    const bool original_recording_visibility = recordingPanelVisible();
    event.position = { 12.0f, recording_tab_.height() * 0.5f };
    recording_tab_.mouseDown(event);
    if (recordingPanelVisible() == original_recording_visibility)
      errors.emplace_back("Recording panel toggle did not change the recording column");
    recording_tab_.mouseDown(event);
    if (recordingPanelVisible() != original_recording_visibility)
      errors.emplace_back("Recording panel toggle did not restore its original state");

    input_panel_.setCollapsed(false);
    remote_panel_.setCollapsed(false);
    chat_panel_.setCollapsed(false);
    const float expanded_chat_height = chat_panel_.height();
    input_panel_.setCollapsed(true);
    remote_panel_.setCollapsed(true);
    if (input_panel_.height() > 66.0f)
      errors.emplace_back("collapsed input mixer did not shrink to its header row");
    if (remote_panel_.height() > 66.0f)
      errors.emplace_back("collapsed remote mixer did not shrink to its header row");
    if (chat_panel_.height() <= expanded_chat_height)
      errors.emplace_back("expanded chat did not receive the height released by collapsed mixers");
    input_panel_.setCollapsed(original_layout_preferences.input_collapsed);
    remote_panel_.setCollapsed(original_layout_preferences.remote_collapsed);
    chat_panel_.setCollapsed(original_layout_preferences.chat_collapsed);
    layout_preferences_ = original_layout_preferences;
    applyRowLayout(false);

    const float original_input_height = input_panel_.height();
    event.relative_position = { 0.0f, 18.0f };
    first_row_divider_.mouseDrag(event);
    if (input_panel_.height() <= original_input_height)
      errors.emplace_back("mixer divider did not grow the input mixer");
    event.relative_position = { 0.0f, -18.0f };
    first_row_divider_.mouseDrag(event);
    layout_preferences_ = original_layout_preferences;
    applyPanelLayout(false);
    return errors;
  }

private:
  void showPluginIoMenu() {
    visage::PopupMenu menu;
    visage::PopupMenu inputs("Plugin inputs");
    visage::PopupMenu outputs("Plugin outputs");
    for (int count : {2, 4, 6, 8, 16})
      inputs.addOption(100 + count, std::to_string(count) + " input channels")
          .select(count == session_ui_state_.active_daw_input_channel_count);
    for (int count : {2, 4, 6, 8, 16})
      outputs.addOption(200 + count, std::to_string(count) + " output channels")
          .select(count == session_ui_state_.active_daw_output_channel_count);
    menu.addSubMenu(std::move(inputs));
    menu.addSubMenu(std::move(outputs));
    menu.onSelection() += [this](int id) {
      if (id >= 200 && ui_callbacks_.on_active_daw_output_channel_count_changed)
        ui_callbacks_.on_active_daw_output_channel_count_changed(id - 200);
      else if (id >= 100 && ui_callbacks_.on_active_daw_input_channel_count_changed)
        ui_callbacks_.on_active_daw_input_channel_count_changed(id - 100);
    };
    header_.showIoPopup(std::move(menu));
  }

  static constexpr int kMaxAddSendInputs = 16;

  bool serverHasSendRoom() const {
    return static_cast<int>(session_ui_state_.local_inputs.size()) <
           session_ui_state_.server_max_local_channels;
  }

  int activeAddSendInputs() const {
    return std::clamp(session_ui_state_.active_daw_input_channel_count, 0, kMaxAddSendInputs);
  }

  std::array<bool, kMaxAddSendInputs> usedSendInputs() const {
    std::array<bool, kMaxAddSendInputs> used{};
    for (const auto& send : session_ui_state_.local_inputs) {
      for (const auto& choice : send.source_menu_choices) {
        if (!choice.selected) continue;
        for (int offset = 0; offset < choice.source_channel_count; ++offset) {
          const int input = choice.source_channel_index + offset;
          if (input >= 0 && input < kMaxAddSendInputs)
            used[static_cast<std::size_t>(input)] = true;
        }
      }
    }
    return used;
  }

  std::optional<std::pair<int, int>> nextSendMapping() const {
    if (!serverHasSendRoom()) return std::nullopt;
    const auto used = usedSendInputs();
    const int active = activeAddSendInputs();
    for (int start = 0; start + 1 < active; start += 2)
      if (!used[start] && !used[start + 1]) return std::pair{start, 2};
    for (int start = 0; start < active; ++start)
      if (!used[start]) return std::pair{start, 1};
    return std::nullopt;
  }

  void showAddSessionSendMenu() {
    visage::PopupMenu menu;
    visage::PopupMenu mono("Mono");
    visage::PopupMenu stereo("Stereo");
    const auto used = usedSendInputs();
    const int active = activeAddSendInputs();
    const bool server_has_room = serverHasSendRoom();
    for (int start = 0; start < active; ++start)
      mono.addOption(100 + start, "Input " + std::to_string(start + 1))
          .enable(server_has_room && !used[static_cast<std::size_t>(start)]);
    for (int start = 0; start + 1 < active; start += 2)
      stereo.addOption(200 + start, "Input " + std::to_string(start + 1) + "/" +
                                      std::to_string(start + 2))
          .enable(server_has_room && !used[static_cast<std::size_t>(start)] &&
                  !used[static_cast<std::size_t>(start + 1)]);
    menu.addSubMenu(std::move(mono));
    menu.addSubMenu(std::move(stereo));
    menu.onSelection() += [this](int id) {
      if (!ui_callbacks_.on_local_input_add_mapping_requested) return;
      if (id >= 200) ui_callbacks_.on_local_input_add_mapping_requested(id - 200, 2);
      else if (id >= 100) ui_callbacks_.on_local_input_add_mapping_requested(id - 100, 1);
    };
    input_panel_.showAddPopup(std::move(menu));
  }

  visage::Frame header_area_{"header-area"};
  TopBar header_;
  visage::Frame compact_chrome_{"compact-chrome"};
  visage::Frame header_reveal_{"compact-header-reveal"};
  visage::Frame compact_notifications_{"compact-notifications"};
  WorkspaceFooter footer_;
  RackVisibilityMenu visibility_menu_;
  TutorialHighlight tutorial_highlight_;
  AudioProcessingWarning audio_processing_warning_;
  visage::Frame workspace_;
  RackViewport panel_rack_;
  HorizontalRackDrag rack_drag_;
  visage::Frame panel_rack_track_{"panel-rack-scrollbar"};
  RackSection connect_section_{"CONNECT SESSION", RackSection::Icon::Connect, 0xff77d7a0};
  RackSection chat_section_{"CHAT / VOTE", RackSection::Icon::Chat, 0xffe09cd8};
  RackSection masters_section_{"MONITOR MASTERS", RackSection::Icon::Monitor, kCyan};
  RackSection sends_section_{"LOCAL SENDS", RackSection::Icon::Send, 0xffa8abf5};
  RackSection receive_section_{"REMOTE RECEIVE", RackSection::Icon::Receive, 0xff63b9ae};
  PanelWidthGrip sends_grip_{"local-sends-width"};
  PanelWidthGrip receive_grip_{"remote-receive-width"};
  float sends_width_ = 0;
  float receive_width_ = 0;
  TutorialPanel tutorial_panel_;
  RackSection tutorial_section_{"TUTORIALS", RackSection::Icon::Tutorial, kGuideAccent};
  PanelWidthGrip tutorial_grip_{"tutorial-width"};
  visage::Frame tutorial_overlay_{"tutorial-overlay"};
  bool tutorial_open_ = false;
  bool pending_send_jump_ = false;
  RackSection* section_to_reveal_ = nullptr;
  float trailing_visible_width_ = 0;
  float reveal_start_right_ = 0;
  bool tutorial_visible_ = true;
  int tutorial_pin_ = 0;
  int tutorial_side_ = -1;
  float tutorial_width_ = 390;
  RackSection record_section_{"RECORD", RackSection::Icon::Record, 0xfff66e79};
  visage::Frame connection_body_{"connection-body"};
  ServerBrowser server_browser_;
  SidePanelColumn left_column_{"left-column", kCyan};
  visage::Frame right_column_;
  SidePanelColumn recording_column_{"recording-column", kAmber};
  RackVerticalScroll session_scroll_{"session-panel-scroll"};
  RackVerticalScroll recording_scroll_{"recording-panel-scroll"};
  SessionPanel session_panel_;
  NotesPanel notes_panel_;
  RecoveryExportOverlay& rawExporter() {
    return kNativeRack ? inline_raw_exporter_ : recovery_export_overlay_;
  }
  const RecoveryExportOverlay& rawExporter() const {
    return kNativeRack ? inline_raw_exporter_ : recovery_export_overlay_;
  }

  RecoveryExportOverlay recovery_export_overlay_;
  RecoveryExportOverlay inline_raw_exporter_;
  ServerLicenseOverlay server_license_overlay_;
  InlineEditorCoordinator inline_editor_coordinator_;
  MonitorMastersPanel monitor_masters_;
  MixerPanel input_panel_;
  MixerPanel remote_panel_;
  ChatPanel chat_panel_;
  ChatVotePanel chat_vote_;
  PanelTab session_tab_;
  PanelTab recording_tab_;
  RowDivider first_row_divider_;
  RowDivider second_row_divider_;
  LayoutPreferences layout_preferences_;
  std::filesystem::path layout_preferences_path_;
  std::function<void(std::string)> on_layout_changed_;
  bool persist_layout_preferences_ = false;
  CompactFocus compact_focus_ = CompactFocus::None;
  bool last_compact_mode_ = true;
  bool rack_compact_ = false;
  std::optional<RackTime::time_point> compact_header_slide_;
  std::vector<PanelAnimation> panel_animations_;
  int zoom_percent_ = 100;
  std::array<bool, 6> rack_visible_{true, true, true, true, true, true};
  SessionUiState session_ui_state_;
  MixerUiCallbacks ui_callbacks_;
};

MixerScenario MakeMixerScenario(std::string name, int local_input_count,
                           int participant_count, int channels_per_participant) {
  MixerScenario scenario;
  scenario.name = std::move(name);
  for (int index = 0; index < local_input_count; ++index) {
    const int first = index * 2 + 1;
    LocalInputState local;
    local.source_channel_index = index * 2;
    local.source_pair =
        "Input " + std::to_string(first) + "/" + std::to_string(first + 1);
    local.send_enabled = true;
    local.send_level = 0.62f + static_cast<float>(index % 3) * 0.12f;
    local.monitor_level = 0.90f - static_cast<float>(index % 4) * 0.08f;
    local.output_pair_index = index % 2;
    scenario.local_inputs.push_back(std::move(local));
  }

  for (int participant = 0; participant < participant_count; ++participant) {
    for (int channel = 0; channel < channels_per_participant; ++channel) {
      scenario.remote_channels.push_back({
          .participant = "Musician " + std::to_string(participant + 1),
          .channel = channel == 0 ? "Main stereo" : "Channel " + std::to_string(channel + 1),
          .receive_enabled = true,
          .muted = false,
          .mix_level = 0.55f + static_cast<float>((participant + channel) % 4) * 0.10f,
          .activity_left = 0.0f,
          .activity_right = 0.0f,
          .channel_count = 2,
          .choice_index = participant * channels_per_participant + channel,
          .controls_enabled = true,
      });
    }
  }
  return scenario;
}

MixerEditor::MixerEditor(MixerScenario scenario, bool persist_layout_preferences,
                         std::string rack_layout, std::function<void(std::string)> on_layout_changed)
    : content_(std::make_unique<Content>(std::move(scenario), persist_layout_preferences,
                                         std::move(rack_layout), std::move(on_layout_changed))) {
  setTitle("MrNinjam");
  setFlexLayout(true);
  addChild(content_.get());
  content_->layout().setFlexGrow(1.0f);
  if (kNativeRack)
    onRenderFrame() += [this](double time) { content_->advanceRackScroll(time); };
}

MixerEditor::~MixerEditor() = default;

void MixerEditor::restoreRackLayout(const std::string& layout) {
  content_->restoreRackLayout(layout);
}

std::vector<std::string> MixerEditor::validateLayout() const {
  return content_->validateLayout();
}

std::vector<std::string> MixerEditor::validateSettingsZoomLayout() {
  return content_->validateSettingsZoomLayout();
}

std::vector<std::string> MixerEditor::validateInteractions() {
  return content_->validateInteractions();
}

void MixerEditor::setPanelVisibility(bool show_session, bool show_recording) {
  content_->setPanelVisibility(show_session, show_recording);
}

void MixerEditor::showTutorialForPreview() {
  content_->showTutorialForPreview();
}

void MixerEditor::showConnectionAndChatForPreview() {
  content_->showConnectionAndChatForPreview();
}

void MixerEditor::showMonitorMastersForPreview() {
  content_->showMonitorMastersForPreview();
}

void MixerEditor::showChannelSettingsForPreview() {
  content_->showChannelSettingsForPreview();
}

void MixerEditor::setRowsCollapsed(bool send, bool receive, bool chat) {
  content_->setRowsCollapsed(send, receive, chat);
}

bool MixerEditor::panelVisibilityMatches(bool show_session,
                                                  bool show_recording) const {
  return content_->panelVisibilityMatches(show_session, show_recording);
}

void MixerEditor::updateSessionUiState(const SessionUiState& state) {
  content_->updateSessionUiState(state);
}

void MixerEditor::setUiCallbacks(MixerUiCallbacks callbacks) {
  content_->setUiCallbacks(std::move(callbacks));
}

void MixerEditor::setReaperKeyboardHint(bool visible) {
  content_->setReaperKeyboardHint(visible);
}

bool MixerEditor::sessionUiStateMatches(const SessionUiState& state) const {
  return content_->sessionUiStateMatches(state);
}

ConnectionUiDraft MixerEditor::connectionUiDraft() const {
  return content_->connectionUiDraft();
}

void MixerEditor::simulateMetronomeLevelChange(double value) {
  content_->simulateMetronomeLevelChange(value);
}

std::size_t MixerEditor::localInputRowCount() const {
  return content_->localInputRowCount();
}

float MixerEditor::localInputContentHeight() const {
  return content_->localInputContentHeight();
}

std::size_t MixerEditor::remoteChannelRowCount() const {
  return content_->remoteChannelRowCount();
}

int MixerEditor::remoteChannelMeterCount(const std::size_t index) const {
  return content_->remoteChannelMeterCount(index);
}

float MixerEditor::remoteChannelContentHeight() const {
  return content_->remoteChannelContentHeight();
}

bool MixerEditor::remoteChannelRowsHaveVisibleBounds() const {
  return content_->remoteChannelRowsHaveVisibleBounds();
}

std::string MixerEditor::rawExportOutputDestination() const {
  return content_->rawExportOutputDestination();
}

}  // namespace mrninjam::ui::mixer
