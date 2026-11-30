#pragma once

#include "../../components/is_dish.h"
#include "../../components/is_shop_item.h"
#include "../../game_state_manager.h"
#include "../../query.h"
#include "../../shop.h"
#include "../../ui/cloche_theme.h"
#include "../test_app.h"
#include "../test_macros.h"
#include "../visual_capture.h"
#include "../visual_test_helpers.h"
#include <string>

TEST(validate_visual_screen_transitions) {

  visual_test::require_rendering(app);
  app.launch_game();
  app.wait_for_frames(5);

  visual_test::capture(app, "screens_main_1");
  app.wait_for_frames(3);
  visual_test::capture(app, "screens_main_2");

  app.run_once("screens_check_main", [&app]() {
    app.expect_true(
        GameStateManager::get().active_screen == GameStateManager::Screen::Main,
        "starts on Main screen");
    if (!visual_test::is_rendering()) {
      return;
    }
    const visual_capture::CapturedFrame &m1 =
        visual_capture::get_frame("screens_main_1");
    const visual_capture::CapturedFrame &m2 =
        visual_capture::get_frame("screens_main_2");
    app.expect_true(m1.valid(), "main menu frame 1 captured");
    app.expect_true(m2.valid(), "main menu frame 2 captured");

    // Negative control: idle main menu frames should be visually identical
    size_t idle_diff = m1.diff_pixels_excluding_fps(m2);
    app.expect_eq(static_cast<int>(idle_diff), 0,
                  "idle main menu produces zero pixel diff");

    // Silver Cloche two-tone page check: left background is lighter than right
    raylib::Color left_px = m1.pixel_at_logical(40.0f, 40.0f);
    raylib::Color right_px =
        m1.pixel_at_logical(static_cast<float>(m1.logical_width) - 140.0f,
                            static_cast<float>(m1.logical_height) - 40.0f);
    app.expect_true(
        visual_capture::CapturedFrame::colors_differ(left_px, right_px, 5),
        "two-tone background renders distinct left and right page colors");
  });

  // Navigate to Shop via real flow
  app.navigate_to_shop();
  app.wait_for_ui_exists("Next Round");
  app.wait_for_frames(5);
  visual_test::capture(app, "screens_shop");

  app.run_once("screens_check_shop", [&app]() {
    app.expect_true(
        GameStateManager::get().active_screen == GameStateManager::Screen::Shop,
        "navigated to Shop screen");
    if (!visual_test::is_rendering()) {
      return;
    }
    const visual_capture::CapturedFrame &main_frame =
        visual_capture::get_frame("screens_main_1");
    const visual_capture::CapturedFrame &shop_frame =
        visual_capture::get_frame("screens_shop");
    app.expect_true(shop_frame.valid(), "shop frame captured");

    size_t diff = main_frame.diff_pixels_excluding_fps(shop_frame);
    app.expect_count_gt(static_cast<int>(diff), 5000,
                        "Main -> Shop transition changes thousands of pixels");
  });
}

TEST(validate_visual_shop_reroll_pixels) {

  visual_test::require_rendering(app);
  app.launch_game();
  app.navigate_to_shop();
  app.wait_for_ui_exists("Reroll (1 gold)");
  app.wait_for_frames(5);

  app.run_once("reroll_give_gold", [&app]() { app.set_wallet_gold(100); });
  app.wait_for_frames(2);

  visual_test::capture(app, "reroll_before");

  app.click("Reroll (1 gold)");
  app.wait_for_frames(6);

  visual_test::capture(app, "reroll_after");

  app.run_once("reroll_verify_pixels", [&app]() {
    if (!visual_test::is_rendering()) {
      return;
    }
    const visual_capture::CapturedFrame &before =
        visual_capture::get_frame("reroll_before");
    const visual_capture::CapturedFrame &after =
        visual_capture::get_frame("reroll_after");
    app.expect_true(before.valid() && after.valid(),
                    "before and after reroll frames captured");

    // Shop slots live in the upper-half area; rerolling changes both dish
    // sprites and the reroll cost label / wallet HUD.
    size_t total_diff = before.diff_pixels_excluding_fps(after);
    app.expect_count_gt(static_cast<int>(total_diff), 500,
                        "rerolling shop visibly updates rendered pixels");
  });
}
