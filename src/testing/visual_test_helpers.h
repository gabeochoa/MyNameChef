#pragma once

#include "../render_backend.h"
#include "test_app.h"
#include "visual_capture.h"
#include <source_location>
#include <string>

namespace visual_test {

inline void capture(TestApp &app, const std::string &key,
                    const std::source_location &loc =
                        std::source_location::current()) {
  app.run_once("visual_cap_" + key,
               [key]() { visual_capture::request_capture(key); });
  app.wait_for_frames(2, loc);
}

inline bool is_rendering() { return render_backend::should_render(); }

// Fail loudly instead of passing vacuously: in plain --headless mode no
// pixels are ever drawn, so every pixel assertion in a visual test would
// be skipped. The runner only schedules visual tests in the render pass.
inline void require_rendering(TestApp &app) {
  app.expect_true(
      is_rendering(),
      "visual test requires rendering (--headless-render or visible "
      "mode); pixel assertions are vacuous in plain --headless");
}

} // namespace visual_test
