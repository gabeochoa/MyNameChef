#pragma once

#include "../../components/is_drop_slot.h"
#include "../../components/is_inventory_item.h"
#include "../../components/is_shop_item.h"
#include "../../components/transform.h"
#include "../../rl.h"
#include "../../shop.h"
#include "../test_app.h"
#include "../test_input.h"
#include "../test_macros.h"
#include "../visual_capture.h"
#include "../visual_test_helpers.h"

TEST(validate_visual_shop_buy_and_sell) {

  visual_test::require_rendering(app);
  app.launch_game();
  app.navigate_to_shop();
  app.wait_for_ui_exists("Next Round");
  app.wait_for_frames(8);

  app.run_once("vbuysell_setup", [&app]() {
    app.set_wallet_gold(100);
    test_input::set_mouse_position({10.0f, 10.0f});
  });
  app.wait_for_frames(3);

  visual_test::capture(app, "buysell_empty");

  // Buy shop slot 0 into inventory slot 0 via real drag-and-drop
  app.run_once("vbuysell_grab_shop", [&app]() {
    auto shop_opt = EQ({.force_merge = true})
                        .whereHasComponent<IsShopItem>()
                        .whereHasComponent<Transform>()
                        .whereLambda([](const afterhours::Entity &e) {
                          return e.get<IsShopItem>().slot == 0;
                        })
                        .gen_first();
    app.expect_true(shop_opt.has_value(), "shop item in slot 0 exists");
    test_input::set_mouse_position(shop_opt.asE().get<Transform>().center());
    test_input::simulate_mouse_button_press(raylib::MOUSE_BUTTON_LEFT);
  });
  app.wait_for_frames(4);

  app.run_once("vbuysell_drop_inv0", [&app]() {
    auto inv_slot_opt = app.find_drop_slot(0);
    app.expect_true(inv_slot_opt.has_value(), "inventory drop slot 0 exists");
    test_input::set_mouse_position(
        inv_slot_opt.asE().get<Transform>().center());
    test_input::simulate_mouse_button_release(raylib::MOUSE_BUTTON_LEFT);
  });
  app.wait_for_frames(4);

  app.run_once("vbuysell_park_cursor_1",
               []() { test_input::set_mouse_position({10.0f, 10.0f}); });
  app.wait_for_frames(3);

  visual_test::capture(app, "buysell_bought");

  // Now drag the bought dish from inventory slot 0 to SELL_SLOT_ID
  app.run_once("vbuysell_grab_inv0", [&app]() {
    auto inv_opt = app.find_inventory_item_by_slot(0);
    app.expect_true(inv_opt.has_value(),
                    "purchased dish exists in inventory slot 0");
    app.expect_eq(app.read_wallet_gold(), 97,
                  "buying a 3-gold dish reduced wallet from 100 to 97");
    test_input::set_mouse_position(inv_opt.asE().get<Transform>().center());
    test_input::simulate_mouse_button_press(raylib::MOUSE_BUTTON_LEFT);
  });
  app.wait_for_frames(4);

  app.run_once("vbuysell_drop_sell", [&app]() {
    auto sell_slot_opt = app.find_drop_slot(SELL_SLOT_ID);
    app.expect_true(sell_slot_opt.has_value(), "sell drop slot exists");
    test_input::set_mouse_position(
        sell_slot_opt.asE().get<Transform>().center());
    test_input::simulate_mouse_button_release(raylib::MOUSE_BUTTON_LEFT);
  });
  app.wait_for_frames(4);

  app.run_once("vbuysell_park_cursor_2", []() {
    test_input::set_mouse_position({10.0f, 10.0f});
    test_input::clear_simulated_input();
  });
  app.wait_for_frames(3);

  visual_test::capture(app, "buysell_sold");

  app.run_once("vbuysell_verify", [&app]() {
    app.expect_false(app.find_inventory_item_by_slot(0).has_value(),
                     "dish removed from inventory slot 0 after selling");
    app.expect_count_gt(app.read_wallet_gold(), 97,
                        "selling dish refunded gold to wallet");

    if (!visual_test::is_rendering()) {
      return;
    }

    const visual_capture::CapturedFrame &empty_f =
        visual_capture::get_frame("buysell_empty");
    const visual_capture::CapturedFrame &bought_f =
        visual_capture::get_frame("buysell_bought");
    const visual_capture::CapturedFrame &sold_f =
        visual_capture::get_frame("buysell_sold");

    app.expect_true(empty_f.valid() && bought_f.valid() && sold_f.valid(),
                    "empty, bought, and sold frames captured");

    auto inv_slot_opt = app.find_drop_slot(0);
    app.expect_true(inv_slot_opt.has_value(), "inventory slot 0 exists");
    if (inv_slot_opt.has_value()) {
      const Transform &tr = inv_slot_opt.asE().get<Transform>();
      raylib::Rectangle slot0_rect{tr.position.x - 10.0f, tr.position.y - 10.0f,
                                   tr.size.x + 20.0f, tr.size.y + 30.0f};

      size_t buy_diff = empty_f.diff_pixels_in_rect(bought_f, slot0_rect);
      app.expect_count_gt(
          static_cast<int>(buy_diff), 500,
          "buying dish visibly renders sprite in inventory slot 0");

      size_t sell_diff = bought_f.diff_pixels_in_rect(sold_f, slot0_rect);
      app.expect_count_gt(
          static_cast<int>(sell_diff), 500,
          "selling dish visibly clears sprite from inventory slot 0");

      size_t roundtrip = empty_f.diff_pixels_in_rect(sold_f, slot0_rect);
      app.expect_eq(static_cast<int>(roundtrip), 0,
                    "inventory slot 0 visually returns to empty after sell");
    }
  });
}
