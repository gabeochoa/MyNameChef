#pragma once

#include "../../components/combat_stats.h"
#include "../../components/dish_battle_state.h"
#include "../../components/status_effects.h"
#include "../../components/transform.h"
#include "../../dish_types.h"
#include "../../game_state_manager.h"
#include "../test_app.h"
#include "../test_macros.h"
#include "../visual_capture.h"
#include "../visual_test_helpers.h"

TEST(validate_visual_battle_status_badge_and_results) {

  visual_test::require_rendering(app);
  app.launch_game();
  app.wait_for_frames(3);
  visual_test::capture(app, "vbattle_main");

  GameStateManager::get().to_battle();
  app.wait_for_frames(3);

  app.run_once("vbattle_spawn", [&app]() {
    auto garlic_id = app.create_dish(DishType::GarlicBread)
                         .on_team(DishBattleState::TeamSide::Player)
                         .at_slot(0)
                         .in_phase(DishBattleState::Phase::Entering)
                         .commit();
    auto opponent_id = app.create_dish(DishType::FrenchFries)
                           .on_team(DishBattleState::TeamSide::Opponent)
                           .at_slot(0)
                           .in_phase(DishBattleState::Phase::InQueue)
                           .commit();
    app.set_test_int("vbattle_garlic_id", static_cast<int>(garlic_id));
    app.set_test_int("vbattle_opponent_id", static_cast<int>(opponent_id));
  });
  app.wait_for_frames(3);

  visual_test::capture(app, "vbattle_before_status");

  // Trigger GarlicBread OnServe -> applies Fatigue status effect to Opponent
  app.run_once("vbattle_fire_onserve", [&app]() {
    auto garlic_id = static_cast<afterhours::EntityID>(
        app.get_test_int("vbattle_garlic_id").value());
    app.fire_trigger(TriggerHook::OnServe, garlic_id, 0,
                     DishBattleState::TeamSide::Player);
  });
  app.wait_for_frames(3);

  visual_test::capture(app, "vbattle_with_status");

  app.run_once("vbattle_verify_badge", [&app]() {
    auto opponent_id = static_cast<afterhours::EntityID>(
        app.get_test_int("vbattle_opponent_id").value());
    auto *opponent = app.find_entity_by_id(opponent_id);
    app.expect_true(opponent != nullptr, "opponent dish exists");
    if (opponent == nullptr) {
      return;
    }
    app.expect_true(opponent->has<StatusEffects>(),
                    "opponent has Fatigue status effect");

    if (!visual_test::is_rendering()) {
      return;
    }

    const visual_capture::CapturedFrame &main_f =
        visual_capture::get_frame("vbattle_main");
    const visual_capture::CapturedFrame &before =
        visual_capture::get_frame("vbattle_before_status");
    const visual_capture::CapturedFrame &with_status =
        visual_capture::get_frame("vbattle_with_status");

    app.expect_true(main_f.valid() && before.valid() && with_status.valid(),
                    "battle visual frames captured");

    size_t screen_diff = main_f.diff_pixels_excluding_fps(before);
    app.expect_count_gt(static_cast<int>(screen_diff), 3000,
                        "Battle screen renders distinctly from Main menu");

    if (opponent->has<Transform>()) {
      const Transform &tr = opponent->get<Transform>();
      // RenderStatusEffectBadgesSystem draws an 8x8 gray {150,150,150} square
      // at top-right of the dish transform.
      raylib::Rectangle badge_rect{tr.position.x + tr.size.x - 14.0f,
                                   tr.position.y, 16.0f, 16.0f};
      size_t gray_px = with_status.count_color_in_rect(
          badge_rect, raylib::Color{150, 150, 150, 255}, 25);
      app.expect_count_gt(
          static_cast<int>(gray_px), 15,
          "Fatigue status badge renders at top-right of opponent dish");
    }
  });
}

TEST(validate_visual_full_battle_to_results) {

  visual_test::require_rendering(app);
  app.delete_save_file();
  app.launch_game();
  app.wait_for_ui_exists("Play");
  app.click("Play");
  app.wait_for_screen(GameStateManager::Screen::Shop, 10.0f);
  app.wait_for_ui_exists("Next Round");

  app.run_once("vfull_setup_team", [&app]() {
    app.create_inventory_item(DishType::Potato, 0);
    app.create_inventory_item(DishType::Burger, 1);
    app.create_inventory_item(DishType::Pizza, 2);
  });
  app.wait_for_frames(4);
  visual_test::capture(app, "vfull_shop");

  app.click("Next Round");
  app.wait_for_screen(GameStateManager::Screen::Battle, 15.0f);
  app.wait_for_battle_initialized(10.0f);
  app.wait_for_frames(5);
  visual_test::capture(app, "vfull_battle");

  app.wait_for_battle_complete(60.0f);
  app.wait_for_results_screen(10.0f);
  app.wait_for_frames(5);
  visual_test::capture(app, "vfull_results");

  app.run_once("vfull_verify_visuals", [&app]() {
    app.expect_screen_is(GameStateManager::Screen::Results);
    app.expect_battle_has_outcomes();

    if (!visual_test::is_rendering()) {
      return;
    }

    const visual_capture::CapturedFrame &shop_f =
        visual_capture::get_frame("vfull_shop");
    const visual_capture::CapturedFrame &battle_f =
        visual_capture::get_frame("vfull_battle");
    const visual_capture::CapturedFrame &results_f =
        visual_capture::get_frame("vfull_results");

    app.expect_true(shop_f.valid() && battle_f.valid() && results_f.valid(),
                    "shop, battle, and results frames captured");

    size_t shop_to_battle = shop_f.diff_pixels_excluding_fps(battle_f);
    app.expect_count_gt(
        static_cast<int>(shop_to_battle), 5000,
        "Shop -> Battle transition visibly changes the screen");

    size_t battle_to_results = battle_f.diff_pixels_excluding_fps(results_f);
    app.expect_count_gt(
        static_cast<int>(battle_to_results), 5000,
        "Battle -> Results transition visibly renders the results screen");
  });
}
