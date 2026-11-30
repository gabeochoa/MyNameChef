#pragma once

#include "../../components/dish_level.h"
#include "../../components/is_drop_slot.h"
#include "../../components/is_inventory_item.h"
#include "../../components/merge_flash.h"
#include "../../components/transform.h"
#include "../../dish_types.h"
#include "../../merge.h"
#include "../../rl.h"
#include "../test_app.h"
#include "../test_input.h"
#include "../test_macros.h"
#include "../visual_capture.h"
#include "../visual_test_helpers.h"

TEST(validate_visual_merge_hint_drag_and_level_badge) {

  visual_test::require_rendering(app);
  app.launch_game();
  app.navigate_to_shop();
  app.wait_for_ui_exists("Next Round");
  app.wait_for_frames(8);

  app.run_once("vmerge_setup", [&app]() {
    app.set_wallet_gold(1000);
    app.create_inventory_item(DishType::Potato, 3);
    app.create_inventory_item(DishType::Potato, 4);
    app.create_inventory_item(DishType::Potato, 5);
    test_input::set_mouse_position({10.0f, 10.0f});
  });
  app.wait_for_frames(5);

  // Capture idle state with 3 adjacent Potatoes (merge hints active)
  visual_test::capture(app, "merge_idle_hint");

  // Press mouse on slot 3 Potato to begin dragging onto slot 4 (slot 5 is
  // adjacent to slot 4, triggering a 3-of-a-kind merge -> Level 2)
  app.run_once("vmerge_press", [&app]() {
    auto donor_opt = app.find_inventory_item_by_slot(3);
    app.expect_true(donor_opt.has_value(), "donor in slot 3 exists");
    test_input::set_mouse_position(donor_opt.asE().get<Transform>().center());
    test_input::simulate_mouse_button_press(raylib::MOUSE_BUTTON_LEFT);
  });
  app.wait_for_frames(5);

  // Capture while dragging (drop highlights + cyan triple-merge highlight)
  visual_test::capture(app, "merge_dragging");

  // Release onto slot 4 to trigger triple merge -> Level 2 + MergeFlash
  app.run_once("vmerge_release", [&app]() {
    auto target_opt = app.find_inventory_item_by_slot(4);
    app.expect_true(target_opt.has_value(), "target in slot 4 exists");
    test_input::set_mouse_position(target_opt.asE().get<Transform>().center());
    test_input::simulate_mouse_button_release(raylib::MOUSE_BUTTON_LEFT);
  });
  app.wait_for_frames(2);

  // Park the cursor away from the merged dish before capturing: the
  // tooltip follows the simulated mouse and would otherwise occlude
  // the level badge in the flash frame.
  app.run_once("vmerge_park_cursor",
               []() { test_input::set_mouse_position({10.0f, 10.0f}); });
  app.wait_for_frames(2);

  // Capture immediately after merge (MergeFlash ring + LEVEL UP! + Level 2 badge)
  visual_test::capture(app, "merge_flash_active");

  app.run_once("vmerge_verify_immediate", [&app]() {
    auto target_opt = app.find_inventory_item_by_slot(4);
    app.expect_true(target_opt.has_value(), "merged target exists in slot 4");
    if (!target_opt.has_value()) {
      return;
    }
    const DishLevel &lvl = target_opt.asE().get<DishLevel>();
    app.expect_eq(lvl.level, 2, "triple merge leveled Potato up to level 2");
    app.expect_true(target_opt.asE().has<MergeFlash>(),
                    "MergeFlash active after triple merge");
    if (target_opt.asE().has<MergeFlash>()) {
      app.expect_true(target_opt.asE().get<MergeFlash>().leveledUp,
                      "MergeFlash records leveledUp=true");
    }

    if (!visual_test::is_rendering()) {
      return;
    }

    const Transform &slot4_tr = target_opt.asE().get<Transform>();
    const visual_capture::CapturedFrame &idle =
        visual_capture::get_frame("merge_idle_hint");
    const visual_capture::CapturedFrame &dragging =
        visual_capture::get_frame("merge_dragging");
    const visual_capture::CapturedFrame &flash =
        visual_capture::get_frame("merge_flash_active");

    app.expect_true(idle.valid() && dragging.valid() && flash.valid(),
                    "merge visual frames captured");

    // 1. Gold merge-hint outline visible around slot 4 when idle
    raylib::Rectangle hint_rect{slot4_tr.position.x - 6.0f,
                                slot4_tr.position.y - 6.0f,
                                slot4_tr.size.x + 12.0f,
                                slot4_tr.size.y + 12.0f};
    size_t gold_hint_px = idle.count_color_in_rect(
        hint_rect, raylib::Color{255, 215, 0, 255}, 30);
    app.expect_count_gt(
        static_cast<int>(gold_hint_px), 50,
        "gold merge-hint outline renders around mergeable dish");

    // 2. While dragging, empty slot 6 lights up with drop-target highlight
    auto slot6_opt = app.find_drop_slot(6);
    app.expect_true(slot6_opt.has_value(), "empty drop slot 6 exists");
    if (slot6_opt.has_value()) {
      const Transform &slot6_tr = slot6_opt.asE().get<Transform>();
      raylib::Rectangle slot6_rect{slot6_tr.position.x, slot6_tr.position.y,
                                   slot6_tr.size.x, slot6_tr.size.y};
      size_t slot6_diff = idle.diff_pixels_in_rect(dragging, slot6_rect);
      app.expect_count_gt(
          static_cast<int>(slot6_diff), 200,
          "dragging highlights empty drop target slot 6");
    }

    // 3. While dragging, triple-merge target slot 4 changes visibly
    raylib::Rectangle slot4_rect{slot4_tr.position.x, slot4_tr.position.y,
                                 slot4_tr.size.x, slot4_tr.size.y};
    size_t slot4_drag_diff = idle.diff_pixels_in_rect(dragging, slot4_rect);
    app.expect_count_gt(
        static_cast<int>(slot4_drag_diff), 200,
        "dragging highlights triple-merge target slot 4");

    // 4. After merge, top-right Level 2 badge has gold pixels
    raylib::Rectangle badge_rect{slot4_tr.position.x + slot4_tr.size.x - 26.0f,
                                 slot4_tr.position.y, 26.0f, 26.0f};
    size_t badge_gold_px = flash.count_color_in_rect(
        badge_rect, raylib::Color{255, 215, 0, 255}, 35);
    app.expect_count_gt(static_cast<int>(badge_gold_px), 40,
                        "level 2 gold badge renders at top-right of dish");
  });

  // Wait for MergeFlash (1.0s = 60 frames at fixed 1/60s dt) to expire
  app.wait_for_frames(75);
  app.run_once("vmerge_move_away", []() {
    test_input::set_mouse_position({10.0f, 10.0f});
    test_input::clear_simulated_input();
  });
  app.wait_for_frames(3);
  visual_test::capture(app, "merge_after_flash");

  app.run_once("vmerge_verify_settled", [&app]() {
    auto target_opt = app.find_inventory_item_by_slot(4);
    app.expect_true(target_opt.has_value(), "level 2 Potato still in slot 4");
    if (!target_opt.has_value()) {
      return;
    }
    app.expect_false(target_opt.asE().has<MergeFlash>(),
                     "MergeFlash expired after 1s");

    if (!visual_test::is_rendering()) {
      return;
    }
    const Transform &slot4_tr = target_opt.asE().get<Transform>();
    const visual_capture::CapturedFrame &settled =
        visual_capture::get_frame("merge_after_flash");
    const visual_capture::CapturedFrame &flash =
        visual_capture::get_frame("merge_flash_active");

    raylib::Rectangle badge_rect{slot4_tr.position.x + slot4_tr.size.x - 26.0f,
                                 slot4_tr.position.y, 26.0f, 26.0f};
    size_t badge_gold_px = settled.count_color_in_rect(
        badge_rect, raylib::Color{255, 215, 0, 255}, 35);
    app.expect_count_gt(
        static_cast<int>(badge_gold_px), 40,
        "level 2 gold badge persists after MergeFlash expires");

    size_t flash_settled_diff = flash.diff_pixels_excluding_fps(settled);
    app.expect_count_gt(
        static_cast<int>(flash_settled_diff), 100,
        "screen changes visually after MergeFlash expires");
  });
}
