#pragma once

#include "../log.h"
#include "../render_backend.h"
#include "../rl.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace visual_capture {

struct CapturedFrame {
  int width = 0;
  int height = 0;
  int logical_width = 0;
  int logical_height = 0;
  std::vector<raylib::Color> pixels;

  bool valid() const {
    return width > 0 && height > 0 &&
           pixels.size() == static_cast<size_t>(width) * static_cast<size_t>(height);
  }

  float scale_x() const {
    if (logical_width <= 0) {
      return 1.0f;
    }
    return static_cast<float>(width) / static_cast<float>(logical_width);
  }

  float scale_y() const {
    if (logical_height <= 0) {
      return 1.0f;
    }
    return static_cast<float>(height) / static_cast<float>(logical_height);
  }

  raylib::Color pixel_at(int x, int y) const {
    if (!valid()) {
      return raylib::Color{0, 0, 0, 0};
    }
    int cx = std::clamp(x, 0, width - 1);
    int cy = std::clamp(y, 0, height - 1);
    return pixels[static_cast<size_t>(cy) * static_cast<size_t>(width) +
                  static_cast<size_t>(cx)];
  }

  raylib::Color pixel_at_logical(float lx, float ly) const {
    int px = static_cast<int>(std::round(lx * scale_x()));
    int py = static_cast<int>(std::round(ly * scale_y()));
    return pixel_at(px, py);
  }

  static bool colors_differ(raylib::Color a, raylib::Color b, int threshold) {
    return std::abs(static_cast<int>(a.r) - static_cast<int>(b.r)) > threshold ||
           std::abs(static_cast<int>(a.g) - static_cast<int>(b.g)) > threshold ||
           std::abs(static_cast<int>(a.b) - static_cast<int>(b.b)) > threshold;
  }

  static bool color_matches(raylib::Color a, raylib::Color target,
                            int tolerance) {
    return std::abs(static_cast<int>(a.r) - static_cast<int>(target.r)) <=
               tolerance &&
           std::abs(static_cast<int>(a.g) - static_cast<int>(target.g)) <=
               tolerance &&
           std::abs(static_cast<int>(a.b) - static_cast<int>(target.b)) <=
               tolerance;
  }

  size_t diff_pixels_in_rect(const CapturedFrame &other,
                             raylib::Rectangle logical_rect,
                             int channel_threshold = 35) const {
    if (!valid() || !other.valid() || width != other.width ||
        height != other.height) {
      return 0;
    }
    int x0 = std::clamp(
        static_cast<int>(std::floor(logical_rect.x * scale_x())), 0, width);
    int y0 = std::clamp(
        static_cast<int>(std::floor(logical_rect.y * scale_y())), 0, height);
    int x1 = std::clamp(
        static_cast<int>(
            std::ceil((logical_rect.x + logical_rect.width) * scale_x())),
        0, width);
    int y1 = std::clamp(
        static_cast<int>(
            std::ceil((logical_rect.y + logical_rect.height) * scale_y())),
        0, height);

    size_t changed = 0;
    for (int y = y0; y < y1; ++y) {
      size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
      for (int x = x0; x < x1; ++x) {
        if (colors_differ(pixels[row + static_cast<size_t>(x)],
                          other.pixels[row + static_cast<size_t>(x)],
                          channel_threshold)) {
          ++changed;
        }
      }
    }
    return changed;
  }

  size_t diff_pixels_excluding_fps(const CapturedFrame &other,
                                   int channel_threshold = 35) const {
    if (!valid() || !other.valid() || width != other.width ||
        height != other.height) {
      return 0;
    }
    int fps_x0 = static_cast<int>(std::floor((logical_width - 100.0f) * scale_x()));
    int fps_y1 = static_cast<int>(std::ceil(32.0f * scale_y()));

    size_t changed = 0;
    for (int y = 0; y < height; ++y) {
      size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
      for (int x = 0; x < width; ++x) {
        if (y < fps_y1 && x >= fps_x0) {
          continue;
        }
        if (colors_differ(pixels[row + static_cast<size_t>(x)],
                          other.pixels[row + static_cast<size_t>(x)],
                          channel_threshold)) {
          ++changed;
        }
      }
    }
    return changed;
  }

  size_t count_color_in_rect(raylib::Rectangle logical_rect,
                             raylib::Color target, int tolerance = 25) const {
    if (!valid()) {
      return 0;
    }
    int x0 = std::clamp(
        static_cast<int>(std::floor(logical_rect.x * scale_x())), 0, width);
    int y0 = std::clamp(
        static_cast<int>(std::floor(logical_rect.y * scale_y())), 0, height);
    int x1 = std::clamp(
        static_cast<int>(
            std::ceil((logical_rect.x + logical_rect.width) * scale_x())),
        0, width);
    int y1 = std::clamp(
        static_cast<int>(
            std::ceil((logical_rect.y + logical_rect.height) * scale_y())),
        0, height);

    size_t matches = 0;
    for (int y = y0; y < y1; ++y) {
      size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
      for (int x = x0; x < x1; ++x) {
        if (color_matches(pixels[row + static_cast<size_t>(x)], target,
                          tolerance)) {
          ++matches;
        }
      }
    }
    return matches;
  }

  bool save_png(const std::string &filepath) const {
    if (!valid()) {
      return false;
    }
    std::filesystem::path p(filepath);
    if (p.has_parent_path()) {
      std::error_code ec;
      std::filesystem::create_directories(p.parent_path(), ec);
    }
    raylib::Image img{};
    img.data = const_cast<raylib::Color *>(pixels.data());
    img.width = width;
    img.height = height;
    img.mipmaps = 1;
    img.format = raylib::PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    return raylib::ExportImage(img, filepath.c_str());
  }
};

struct State {
  bool capture_pending = false;
  std::string pending_key;
  std::unordered_map<std::string, CapturedFrame> frames;
};

inline State &state() {
  static State s;
  return s;
}

inline void clear() {
  State &s = state();
  s.capture_pending = false;
  s.pending_key.clear();
  s.frames.clear();
}

inline void request_capture(const std::string &key) {
  if (!render_backend::should_render()) {
    return;
  }
  State &s = state();
  s.capture_pending = true;
  s.pending_key = key;
}

inline bool has_frame(const std::string &key) {
  const State &s = state();
  auto it = s.frames.find(key);
  return it != s.frames.end() && it->second.valid();
}

inline const CapturedFrame &get_frame(const std::string &key) {
  static const CapturedFrame empty;
  const State &s = state();
  auto it = s.frames.find(key);
  if (it == s.frames.end()) {
    return empty;
  }
  return it->second;
}

inline bool should_save_screenshots() {
  const char *env = std::getenv("MYNAMECHEF_SAVE_SCREENSHOTS");
  return env != nullptr && std::string(env) == "1";
}

inline void on_before_end_drawing() {
  State &s = state();
  if (!s.capture_pending || !render_backend::should_render()) {
    return;
  }
  s.capture_pending = false;

  // Flush any pending Pass 3 overlay draw calls (tooltips, merge hints, drop
  // highlights, freeze icons, toasts, battle results) before reading back.
  raylib::rlDrawRenderBatchActive();
  raylib::Image img = raylib::LoadImageFromScreen();
  if (img.data == nullptr || img.width <= 0 || img.height <= 0) {
    log_warn("VISUAL_CAPTURE: LoadImageFromScreen returned empty image for '{}'",
             s.pending_key);
    s.pending_key.clear();
    return;
  }

  CapturedFrame frame;
  frame.width = img.width;
  frame.height = img.height;
  frame.logical_width = raylib::GetScreenWidth();
  frame.logical_height = raylib::GetScreenHeight();

  raylib::Color *colors = raylib::LoadImageColors(img);
  if (colors != nullptr) {
    size_t count =
        static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    frame.pixels.assign(colors, colors + count);
    raylib::UnloadImageColors(colors);
  }
  raylib::UnloadImage(img);

  if (should_save_screenshots() && frame.valid()) {
    std::string path =
        "output/test_screenshots/" + s.pending_key + ".png";
    frame.save_png(path);
  }

  log_info("VISUAL_CAPTURE: Captured '{}' ({}x{}, logical {}x{})",
           s.pending_key, frame.width, frame.height, frame.logical_width,
           frame.logical_height);
  s.frames[s.pending_key] = std::move(frame);
  s.pending_key.clear();
}

} // namespace visual_capture
