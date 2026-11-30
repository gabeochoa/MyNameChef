#pragma once

#include "../../components/is_shop_item.h"
#include "../../components/toast_message.h"
#include "../../components/transform.h"
#include "../../query.h"
#include "../../shop.h"
#include "../test_app.h"
#include "../test_input.h"
#include "../test_macros.h"
#include "../visual_capture.h"
#include "../visual_test_helpers.h"

TEST(validate_visual_freeze_toggle_and_toast) {

  visual_test::require_rendering(app);
  app.launch_game();
  app.navigate_to_shop();
  app.wait_for_ui_exists("Next Round");
  app.wait_for_frames(8);

  app.run_once("vfreeze_idle_cursor",
               []() { test_input::set_mouse_position({10.0f, 10.0f}); });
  app.wait_for_frames(3);

  visual_test::capture(app, "freeze_unfrozen");

  // Freeze shop slot 0 item via real freeze state + verify visual overlay
  app.run_once("vfreeze_toggle_on", [&app]() {
    auto item_opt = EQ({.force_merge = true})
                        .whereHasComponent<IsShopItem>()
                        .whereHasComponent<Freezeable>()
                        .whereHasComponent<Transform>()
                        .whereLambda([](const afterhours::Entity &e) {
                          return e.get<IsShopItem>().slot == 0;
                        })
                        .gen_first();
    app.expect_true(item_opt.has_value(), "shop item in slot 0 exists");
    if (item_opt.has_value()) {
      item_opt.asE().get<Freezeable>().isFrozen = true;
      app.set_test_int("vfreeze_item_id", static_cast<int>(item_opt.asE().id));
    }
  });
  app.wait_for_frames(4);

  visual_test::capture(app, "freeze_frozen");

  // Unfreeze shop slot 0
  app.run_once("vfreeze_toggle_off", [&app]() {
    auto id = static_cast<afterhours::EntityID>(
        app.get_test_int("vfreeze_item_id").value());
    auto *item = app.find_entity_by_id(id);
    app.expect_true(item != nullptr, "shop item still exists");
    if (item != nullptr && item->has<Freezeable>()) {
      item->get<Freezeable>().isFrozen = false;
    }
  });
  app.wait_for_frames(4);

  visual_test::capture(app, "freeze_unfrozen_again");

  // Trigger a visible toast notification and verify it renders and expires
  app.run_once("vtoast_create",
               []() { make_toast("Visual E2E Toast Check!", 0.4f); });
  app.wait_for_frames(12);

  visual_test::capture(app, "toast_visible");

  // Wait for toast (enter + 0.4s + exit) to fully expire
  app.wait_for_frames(90);

  visual_test::capture(app, "toast_expired");

  app.run_once("vfreeze_toast_verify", [&app]() {
    test_input::clear_simulated_input();
    if (!visual_test::is_rendering()) {
      return;
    }

    const visual_capture::CapturedFrame &unfrozen =
        visual_capture::get_frame("freeze_unfrozen");
    const visual_capture::CapturedFrame &frozen =
        visual_capture::get_frame("freeze_frozen");
    const visual_capture::CapturedFrame &unfrozen2 =
        visual_capture::get_frame("freeze_unfrozen_again");
    const visual_capture::CapturedFrame &toast_vis =
        visual_capture::get_frame("toast_visible");
    const visual_capture::CapturedFrame &toast_exp =
        visual_capture::get_frame("toast_expired");

    app.expect_true(unfrozen.valid() && frozen.valid() && unfrozen2.valid() &&
                        toast_vis.valid() && toast_exp.valid(),
                    "all freeze and toast frames captured");

    auto id = static_cast<afterhours::EntityID>(
        app.get_test_int("vfreeze_item_id").value());
    auto *item = app.find_entity_by_id(id);
    if (item != nullptr && item->has<Transform>()) {
      const Transform &tr = item->get<Transform>();
      raylib::Rectangle slot_rect{tr.position.x - 20.0f, tr.position.y - 20.0f,
                                  tr.size.x + 40.0f, tr.size.y + 40.0f};
      size_t freeze_diff = unfrozen.diff_pixels_in_rect(frozen, slot_rect);
      app.expect_count_gt(
          static_cast<int>(freeze_diff), 300,
          "freezing a shop item visibly changes pixels over the item");

      size_t unfreeze_roundtrip =
          unfrozen.diff_pixels_in_rect(unfrozen2, slot_rect);
      app.expect_eq(static_cast<int>(unfreeze_roundtrip), 0,
                    "unfreezing restores original item pixels");
    }

    size_t toast_appear_diff = unfrozen2.diff_pixels_excluding_fps(toast_vis);
    app.expect_count_gt(
        static_cast<int>(toast_appear_diff), 500,
        "toast notification renders visible pixels on screen");

    size_t toast_gone_diff = unfrozen2.diff_pixels_excluding_fps(toast_exp);
    app.expect_eq(static_cast<int>(toast_gone_diff), 0,
                  "expired toast clears completely from screen");
  });
}
