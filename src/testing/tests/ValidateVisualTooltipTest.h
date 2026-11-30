#pragma once

#include "../../components/transform.h"
#include "../../dish_types.h"
#include "../../rl.h"
#include "../test_app.h"
#include "../test_input.h"
#include "../test_macros.h"
#include "../visual_capture.h"
#include "../visual_test_helpers.h"

TEST(validate_visual_tooltip_hover_and_dismiss) {

  visual_test::require_rendering(app);
  app.launch_game();
  app.navigate_to_shop();
  app.wait_for_ui_exists("Next Round");
  app.wait_for_frames(8);

  app.run_once("vtip_setup", [&app]() {
    app.set_wallet_gold(1000);
    app.create_inventory_item(DishType::GarlicBread, 4);
    test_input::set_mouse_position({10.0f, 10.0f});
  });
  app.wait_for_frames(5);

  visual_test::capture(app, "tooltip_idle");

  // Hover over the GarlicBread in inventory slot 4
  app.run_once("vtip_hover", [&app]() {
    auto item_opt = app.find_inventory_item_by_slot(4);
    app.expect_true(item_opt.has_value(), "GarlicBread exists in slot 4");
    test_input::set_mouse_position(item_opt.asE().get<Transform>().center());
  });
  app.wait_for_frames(5);

  visual_test::capture(app, "tooltip_shown");

  // Move mouse away to dismiss tooltip
  app.run_once("vtip_unhover",
               []() { test_input::set_mouse_position({10.0f, 10.0f}); });
  app.wait_for_frames(5);

  visual_test::capture(app, "tooltip_dismissed");

  app.run_once("vtip_verify", [&app]() {
    test_input::clear_simulated_input();
    if (!visual_test::is_rendering()) {
      return;
    }
    const visual_capture::CapturedFrame &idle =
        visual_capture::get_frame("tooltip_idle");
    const visual_capture::CapturedFrame &shown =
        visual_capture::get_frame("tooltip_shown");
    const visual_capture::CapturedFrame &dismissed =
        visual_capture::get_frame("tooltip_dismissed");

    app.expect_true(idle.valid() && shown.valid() && dismissed.valid(),
                    "all three tooltip frames captured");

    size_t hover_diff = idle.diff_pixels_excluding_fps(shown);
    app.expect_count_gt(
        static_cast<int>(hover_diff), 2000,
        "hovering a dish renders a visible tooltip box on screen");

    size_t dismiss_diff = shown.diff_pixels_excluding_fps(dismissed);
    app.expect_count_gt(
        static_cast<int>(dismiss_diff), 2000,
        "moving cursor away removes the tooltip box");

    size_t roundtrip_diff = idle.diff_pixels_excluding_fps(dismissed);
    app.expect_eq(static_cast<int>(roundtrip_diff), 0,
                  "dismissed state visually matches initial idle state");
  });
}
