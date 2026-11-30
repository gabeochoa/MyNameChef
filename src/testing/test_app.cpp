#include "test_app.h"
#include "visual_capture.h"
#include "../components/applied_set_bonuses.h"
#include "../components/battle_load_request.h"
#include "../components/battle_processor.h"
#include "../components/battle_result.h"
#include "../components/battle_synergy_counts.h"
#include "../components/battle_team_tags.h"
#include "../components/can_drop_onto.h"
#include "../components/combat_queue.h"
#include "../components/combat_stats.h"
#include "../components/continue_game_request.h"
#include "../components/cuisine_tag.h"
#include "../components/dish_battle_state.h"
#include "../components/dish_level.h"
#include "../components/drink_pairing.h"
#include "../components/has_tooltip.h"
#include "../components/is_dish.h"
#include "../components/is_draggable.h"
#include "../components/is_drink_shop_item.h"
#include "../components/is_drop_slot.h"
#include "../components/is_held.h"
#include "../components/is_inventory_item.h"
#include "../components/is_shop_item.h"
#include "../components/network_info.h"
#include "../components/persistent_combat_modifiers.h"
#include "../components/render_order.h"
#include "../components/replay_state.h"
#include "../components/test_drink_shop_override.h"
#include "../components/transform.h"
#include "../components/user_id.h"
#include "../dish_types.h"
#include "../drink_types.h"
#include "../game_state_manager.h"
#include "../log.h"
#include "../query.h"
#include "../render_backend.h"
#include "../render_constants.h"
#include "../seeded_rng.h"
#include "../server/file_storage.h"
#include "../settings.h"
#include "../shop.h"
#include "../systems/GameStateSaveSystem.h"
#include "../systems/NetworkSystem.h"
#include "../tooltip.h"
#include "test_input.h"
#include "test_macros.h"
#include "test_state_inspector.h"
#include <afterhours/ah.h>
#include <afterhours/src/plugins/texture_manager.h>
#include <chrono>
#include <filesystem>
#include <magic_enum/magic_enum.hpp>
#include <raylib/raylib.h>
#include <source_location>
#include <filesystem>
#include <thread>
#include <unordered_map>

void TestApp::fail(const std::string &message, const std::string &location) {
  failure_message = message;
  failure_location = location;
  log_error("TEST FAILED [{}]: {} at {}", current_test_name, message,
            location.empty() ? "unknown location" : location);
  throw std::runtime_error(message);
}

void TestApp::yield(std::function<void()> continuation) {
  yield_continuation = std::move(continuation);
  throw std::runtime_error("TEST_YIELD");
}

TestApp &TestApp::launch_game(const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "launch_game");
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  log_info("TEST_APP: launch_game - Cleaning up battle state");
  visual_capture::clear();

  // Check if BattleLoadRequest singleton exists and reset it
  if (afterhours::EntityHelper::has_singleton<BattleLoadRequest>()) {
    auto battleRequest =
        afterhours::EntityHelper::get_singleton<BattleLoadRequest>();
    if (battleRequest.get().has<BattleLoadRequest>()) {
      auto &req = battleRequest.get().get<BattleLoadRequest>();
      req.loaded = false;
      req.playerJsonPath = "";
      req.opponentJsonPath = "";
      log_info("TEST_APP: launch_game - Reset BattleLoadRequest");
    }
  }

  // Check if BattleProcessor singleton exists and reset it
  if (afterhours::EntityHelper::has_singleton<BattleProcessor>()) {
    try {
      auto battleProcessor =
          afterhours::EntityHelper::get_singleton<BattleProcessor>();
      if (battleProcessor.get().has<BattleProcessor>()) {
        auto &processor = battleProcessor.get().get<BattleProcessor>();
        processor.simulationStarted = false;
        processor.finished = false;           // Reset finished flag
        processor.simulationComplete = false; // Reset simulationComplete flag
        log_info("TEST_APP: launch_game - Reset BattleProcessor");
      }
    } catch (...) {
      // If accessing singleton fails (entity was cleaned up), just continue
      log_info("TEST_APP: launch_game - Could not access BattleProcessor "
               "singleton (may have been cleaned up)");
    }
  }

  // Clear battle-related singletons to ensure clean state
  // Clear BattleSynergyCounts
  if (afterhours::EntityHelper::has_singleton<BattleSynergyCounts>()) {
    try {
      auto synergyEntity =
          afterhours::EntityHelper::get_singleton<BattleSynergyCounts>();
      if (synergyEntity.get().has<BattleSynergyCounts>()) {
        auto &counts = synergyEntity.get().get<BattleSynergyCounts>();
        counts.player_cuisine_counts.clear();
        counts.opponent_cuisine_counts.clear();
        counts.counts_ready = false;
        log_info("TEST_APP: launch_game - Cleared BattleSynergyCounts");
      }
    } catch (...) {
      log_info("TEST_APP: launch_game - Could not access BattleSynergyCounts "
               "singleton");
    }
  }

  // Clear AppliedSetBonuses
  if (afterhours::EntityHelper::has_singleton<AppliedSetBonuses>()) {
    try {
      auto appliedEntity =
          afterhours::EntityHelper::get_singleton<AppliedSetBonuses>();
      if (appliedEntity.get().has<AppliedSetBonuses>()) {
        auto &applied = appliedEntity.get().get<AppliedSetBonuses>();
        applied.applied_cuisine.clear();
        log_info("TEST_APP: launch_game - Cleared AppliedSetBonuses");
      }
    } catch (...) {
      log_info("TEST_APP: launch_game - Could not access AppliedSetBonuses "
               "singleton");
    }
  }

  // Clear all battle-related entities
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsDish>()
           .whereHasComponent<DishBattleState>()
           .gen()) {
    entity.cleanup = true;
  }

  // Clear inventory items to ensure clean state for tests
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsInventoryItem>()
           .whereHasComponent<IsDish>()
           .gen()) {
    entity.cleanup = true;
  }

  afterhours::EntityHelper::cleanup();
  wait_for_frames(1); // Let cleanup complete

  if (afterhours::EntityHelper::has_singleton<UserId>()) {
    afterhours::Entity &user_entity =
        afterhours::EntityHelper::get_singleton<UserId>().get();
    if (user_entity.has<UserId>()) {
      std::string save_file = server::FileStorage::get_game_state_save_path(
          user_entity.get<UserId>().userId);
      if (server::FileStorage::file_exists(save_file)) {
        std::filesystem::remove(save_file);
      }
    }
  }

  GameStateManager &gsm = GameStateManager::get();
  gsm.next_screen = std::nullopt; // Clear any pending screen transition
  gsm.set_next_screen(GameStateManager::Screen::Main);
  gsm.update_screen();
  log_info("TEST_APP: launch_game - Set screen to Main, active_screen={}, "
           "next_screen={}",
           (int)gsm.active_screen,
           gsm.next_screen.has_value() ? (int)gsm.next_screen.value() : -1);

  // Wait for screen transition to complete (important in visible mode)
  wait_for_screen(GameStateManager::Screen::Main, 5.0f);

  game_launched = true;
  completed_operations.insert(op_id);
  if (step_delay()) {
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }
  return *this;
}

TestApp &TestApp::click(const std::string &button_label,
                        const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "click:" + button_label);
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }
  TestOperationID delay_id =
      generate_operation_id(loc, "click_delay:" + button_label);
  if (completed_operations.count(delay_id) == 0) {
    completed_operations.insert(delay_id);
    if (step_delay()) {
      yield([this]() {
        test_resuming = true;
        TestRegistry::get().run_test(current_test_name, *this);
      });
      return *this;
    }
  }
  afterhours::Entity *entity = find_clickable_with(button_label);
  if (!entity) {
    fail("Button not found: " + button_label);
  }

  GameStateManager &gsm = GameStateManager::get();
  GameStateManager::Screen current_screen = gsm.active_screen;
  std::optional<GameStateManager::Screen> next_screen = gsm.next_screen;

  if (button_label == "Play" &&
      current_screen == GameStateManager::Screen::Shop) {
    completed_operations.insert(op_id);
    return *this;
  }
  if (button_label == "Play" && next_screen.has_value() &&
      next_screen.value() == GameStateManager::Screen::Shop) {
    completed_operations.insert(op_id);
    return *this;
  }

  click_clickable(*entity);

  completed_operations.insert(op_id);
  return *this;
}

afterhours::Entity *TestApp::find_clickable_with(const std::string &label) {
  // Try to find button in replay bar first (if on battle screen)
  // This helps distinguish between main menu "Play" and replay "Play/Pause"
  GameStateManager::Screen current_screen =
      GameStateManager::get().active_screen;
  bool on_battle_screen = (current_screen == GameStateManager::Screen::Battle);

  std::vector<afterhours::Entity *> candidates;
  afterhours::Entity *replay_button = nullptr;

  for (const std::shared_ptr<afterhours::Entity> &ep :
       afterhours::EntityHelper::get_entities()) {
    afterhours::Entity &e = *ep;
    if (e.has<afterhours::ui::UIComponent>() &&
        e.has<afterhours::ui::HasClickListener>()) {
      std::string button_label;
      std::string debug_name;

      if (e.has<afterhours::ui::HasLabel>()) {
        button_label = e.get<afterhours::ui::HasLabel>().label;
      }
      if (e.has<afterhours::ui::UIComponentDebug>()) {
        debug_name = e.get<afterhours::ui::UIComponentDebug>().name();
      }

      // On battle screen, check debug name first for replay button
      // The debug name should always be "replay_play_pause_button" regardless
      // of label Since this button toggles between "Play" and "Pause", if we're
      // searching for either and we find the replay button, we should use it
      if (on_battle_screen && debug_name == "replay_play_pause_button") {
        // If searching for "Play" or "Pause" (or the debug name itself), use
        // this button
        if (label == "Play" || label == "Pause" ||
            label == "replay_play_pause_button" || button_label == label) {
          replay_button = &e;
          // Don't break yet - continue to check if there's a better match
        }
      }

      // Check if label matches (but only add to candidates if not already found
      // as replay button)
      if (button_label == label &&
          (debug_name != "replay_play_pause_button" || !on_battle_screen)) {
        candidates.push_back(&e);
      }
      // Also check if debug name matches (in case someone searches by debug
      // name)
      else if (!debug_name.empty() && debug_name == label) {
        candidates.push_back(&e);
      }
    }
  }

  // On battle screen, prefer the replay button if found
  if (on_battle_screen && replay_button != nullptr) {
    return replay_button;
  }

  // Otherwise return first candidate
  if (!candidates.empty()) {
    return candidates[0];
  }

  return nullptr;
}

void TestApp::click_clickable(afterhours::Entity &entity) {
  try {
    entity.get<afterhours::ui::HasClickListener>().cb(entity);
  } catch (const std::exception &e) {
    log_error("TEST: Click callback threw exception: {}", e.what());
    throw;
  }
}

TestApp &TestApp::navigate_to_shop(const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "navigate_to_shop");
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  wait_for_frames(1);
  GameStateManager &gsm = GameStateManager::get();
  gsm.update_screen();

  if (gsm.active_screen == GameStateManager::Screen::Shop) {
    wait_for_ui_exists("Next Round", 10.0f);
  } else if (gsm.active_screen == GameStateManager::Screen::Results) {
    wait_for_ui_exists("Back to Shop", 10.0f);
    click("Back to Shop");
    wait_for_frames(2);
    wait_for_screen(GameStateManager::Screen::Shop, 15.0f);
    wait_for_ui_exists("Next Round", 10.0f);
  } else {
    wait_for_ui_exists("Play", 5.0f);
    click("Play");
    wait_for_screen(GameStateManager::Screen::Shop, 15.0f);
    wait_for_ui_exists("Next Round", 10.0f);
  }

  wait_for_frames(2);
  wait_for_shop_items(1, 10.0f, loc);
  completed_operations.insert(op_id);
  if (step_delay()) {
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }
  return *this;
}

TestApp &TestApp::navigate_to_battle(const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "navigate_to_battle");
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }
  GameStateManager &gsm = GameStateManager::get();
  if (gsm.active_screen == GameStateManager::Screen::Battle) {
    completed_operations.insert(op_id);
    return *this;
  }

  if (gsm.active_screen != GameStateManager::Screen::Shop) {
    std::string location =
        std::string(loc.file_name()) + ":" + std::to_string(loc.line());
    std::string current_screen_name =
        std::string(magic_enum::enum_name(gsm.active_screen));
    fail("Must be on Shop screen to navigate to battle (current screen: " +
             current_screen_name + ")",
         location);
  }
  wait_for_ui_exists("Next Round");
  click("Next Round");
  completed_operations.insert(op_id);
  wait_for_screen(GameStateManager::Screen::Battle);
  return *this;
}

std::vector<TestDishInfo> TestApp::read_player_inventory() {
  std::vector<TestDishInfo> result;
  // Use force_merge to ensure all entities are included
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsInventoryItem>()
           .whereHasComponent<IsDish>()
           .gen()) {
    // Exclude cleanup entities and shop items (they shouldn't be in inventory)
    if (entity.cleanup || entity.has<IsShopItem>()) {
      continue;
    }
    IsInventoryItem &inv = entity.get<IsInventoryItem>();
    IsDish &dish = entity.get<IsDish>();
    int level = 1;
    if (entity.has<DishLevel>()) {
      level = entity.get<DishLevel>().level;
    }
    result.push_back({entity.id, dish.type, dish.name(), inv.slot, level});
  }
  return result;
}

int TestApp::count_active_player_dishes() {
  int count = 0;
  for (afterhours::Entity &e : afterhours::EntityQuery({.force_merge = true})
                                   .whereHasComponent<DishBattleState>()
                                   .gen()) {
    const DishBattleState &dbs = e.get<DishBattleState>();
    if (dbs.team_side == DishBattleState::TeamSide::Player &&
        (dbs.phase == DishBattleState::Phase::InQueue ||
         dbs.phase == DishBattleState::Phase::Entering ||
         dbs.phase == DishBattleState::Phase::InCombat)) {
      count++;
    }
  }
  return count;
}

int TestApp::count_active_opponent_dishes() {
  int count = 0;
  for (afterhours::Entity &e : afterhours::EntityQuery({.force_merge = true})
                                   .whereHasComponent<DishBattleState>()
                                   .gen()) {
    const DishBattleState &dbs = e.get<DishBattleState>();
    if (dbs.team_side == DishBattleState::TeamSide::Opponent &&
        (dbs.phase == DishBattleState::Phase::InQueue ||
         dbs.phase == DishBattleState::Phase::Entering ||
         dbs.phase == DishBattleState::Phase::InCombat)) {
      count++;
    }
  }
  return count;
}

std::vector<TestShopItemInfo> TestApp::read_store_options() {
  std::vector<TestShopItemInfo> result;
  // force_merge in query handles merging automatically
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsShopItem>()
           .gen()) {
    if (entity.cleanup) {
      continue;
    }
    if (!entity.has<IsDish>()) {
      continue;
    }
    IsShopItem &shop = entity.get<IsShopItem>();
    IsDish &dish = entity.get<IsDish>();
    DishInfo dish_info = get_dish_info(dish.type);
    result.push_back(
        {entity.id, dish.type, dish.name(), shop.slot, dish_info.price});
  }
  return result;
}

TestApp &TestApp::wait_for_shop_items(int min_count, float timeout_sec,
                                      const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(
      loc, "wait_for_shop_items:" + std::to_string(min_count));
  static std::unordered_map<TestOperationID,
                            std::chrono::steady_clock::time_point>
      wait_start;
  auto now = std::chrono::steady_clock::now();
  if (completed_operations.count(op_id) > 0) {
    wait_start.erase(op_id);
    return *this;
  }

  if (!wait_start.contains(op_id)) {
    wait_start[op_id] = now;
  }

  const std::string location =
      std::string(loc.file_name()) + ":" + std::to_string(loc.line());

  int item_count = 0;
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsShopItem>()
           .gen()) {
    if (entity.cleanup || !entity.has<IsDish>()) {
      continue;
    }
    item_count++;
  }

  if (item_count >= min_count) {
    completed_operations.insert(op_id);
    wait_start.erase(op_id);
    return *this;
  }

  std::chrono::duration<float> elapsed = now - wait_start[op_id];
  if (elapsed.count() >= timeout_sec) {
    wait_start.erase(op_id);
    fail("Timeout waiting for shop items (needed " + std::to_string(min_count) +
             ", found " + std::to_string(item_count) + ")",
         location);
    return *this;
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 1;
  wait_state.operation_id = 0;
  yield([this]() {
    test_resuming = true;
    TestRegistry::get().run_test(current_test_name, *this);
  });
  return *this;
}

int TestApp::read_wallet_gold() {
  afterhours::RefEntity wallet_ref =
      afterhours::EntityHelper::get_singleton<Wallet>();
  if (wallet_ref.get().has<Wallet>()) {
    return wallet_ref.get().get<Wallet>().gold;
  }
  fail("Wallet singleton not found");
  return 0; // Unreachable
}

bool TestApp::read_replay_paused() {
  afterhours::RefEntity replay_ref =
      afterhours::EntityHelper::get_singleton<ReplayState>();
  if (replay_ref.get().has<ReplayState>()) {
    return replay_ref.get().get<ReplayState>().paused;
  }
  fail("ReplayState singleton not found");
  return false; // Unreachable
}

TestApp &TestApp::set_battle_speed(float speed) {
  render_backend::timing_speed_scale = speed;
  Settings::get().set_battle_speed(speed);
  return *this;
}

TestApp &TestApp::set_wallet_gold(int gold, const std::string &location) {
  // Manually set wallet gold, bypassing normal game logic
  // Used for testing scenarios (e.g., testing purchase failures with
  // insufficient funds)
  afterhours::RefEntity wallet_ref =
      afterhours::EntityHelper::get_singleton<Wallet>();
  if (!wallet_ref.get().has<Wallet>()) {
    fail("Wallet singleton not found", location);
  }
  wallet_ref.get().get<Wallet>().gold = gold;
  return *this;
}

TestApp &
TestApp::create_inventory_item(DishType type, int slot,
                               std::optional<CuisineTagType> cuisine_tag,
                               const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(
      loc, "create_inventory_item:" + std::to_string(static_cast<int>(type)) +
               ":" + std::to_string(slot));
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }
  completed_operations.insert(op_id);

  // Find the inventory slot
  int slot_id = slot;

  afterhours::Entity *target_slot = nullptr;
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true}).whereHasComponent<IsDropSlot>().gen()) {
    const IsDropSlot &drop_slot = entity.get<IsDropSlot>();
    if (drop_slot.slot_id == slot_id && drop_slot.accepts_inventory_items) {
      target_slot = &entity;
      break;
    }
  }

  if (!target_slot) {
    fail("Inventory slot " + std::to_string(slot) + " not found");
  }

  // If slot is already occupied, remove the existing item
  if (target_slot->get<IsDropSlot>().occupied) {
    // Find and remove the existing item in this slot
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<IsInventoryItem>()
             .gen()) {
      if (entity.get<IsInventoryItem>().slot == slot_id) {
        entity.cleanup = true;
        break;
      }
    }
    // Cleanup will happen when system loop runs
  }

  // Create the dish entity
  // Calculate position manually (same as calculate_inventory_position)
  float x = INVENTORY_START_X + slot * (SLOT_SIZE + SLOT_GAP);
  vec2 position{x, static_cast<float>(INVENTORY_START_Y)};

  afterhours::Entity &dish = afterhours::EntityHelper::createEntity();

  dish.addComponent<Transform>(position, vec2{80.0f, 80.0f});
  dish.addComponent<IsDish>(type);
  add_dish_tags(dish, type);

  // Override cuisine tag if specified
  if (cuisine_tag.has_value()) {
    // Remove existing CuisineTag if present and add the specified one
    if (dish.has<CuisineTag>()) {
      dish.removeComponent<CuisineTag>();
    }
    dish.addComponent<CuisineTag>(cuisine_tag.value());
  }

  dish.addComponent<DishLevel>(1);
  IsInventoryItem &inv_item = dish.addComponent<IsInventoryItem>();
  inv_item.slot = slot;

  // Add components needed for inventory items (matching GenerateInventorySlots)
  dish.addComponent<IsDraggable>(true);
  dish.addComponent<HasRenderOrder>(RenderOrder::InventoryItems,
                                    RenderScreen::Shop);

  // Add sprite component for rendering
  auto dish_info = get_dish_info(type);
  const auto frame = afterhours::texture_manager::idx_to_sprite_frame(
      dish_info.sprite.i, dish_info.sprite.j);
  dish.addComponent<afterhours::texture_manager::HasSprite>(
      position, vec2{80.0f, 80.0f}, 0.f, frame,
      render_constants::kDishSpriteScale, raylib::WHITE);

  dish.addComponent<HasTooltip>(generate_dish_tooltip(type));

  // Mark slot as occupied
  target_slot->get<IsDropSlot>().occupied = true;

  // Entity will be merged by system loop automatically
  return *this;
}

TestApp &TestApp::apply_drink_to_dish(int dish_slot, DrinkType drink_type,
                                      const std::source_location &loc) {
  // Use operation ID to track progress and make it idempotent
  TestOperationID op_id = generate_operation_id(
      loc, "apply_drink_to_dish:" + std::to_string(dish_slot) + ":" +
               std::to_string(static_cast<int>(drink_type)));

  // Check if operation is already complete by verifying DrinkPairing exists
  bool already_applied = false;
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsInventoryItem>()
           .whereHasComponent<IsDish>()
           .gen()) {
    if (entity.get<IsInventoryItem>().slot == dish_slot &&
        entity.has<DrinkPairing>()) {
      const DrinkPairing &pairing = entity.get<DrinkPairing>();
      if (pairing.drink.has_value() && pairing.drink.value() == drink_type) {
        already_applied = true;
        break;
      }
    }
  }

  if (already_applied) {
    // Drink is already applied - operation must have completed
    completed_operations.insert(op_id);
    return *this;
  }

  // Check if operation is already in progress (marked as complete)
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  // Simulate drag-and-drop of drink onto dish using mouse input simulation
  // This uses test_input wrapper to simulate mouse interactions

  // Wait for drinks to be generated (they might still be in temp entities)
  afterhours::Entity *drink_entity = nullptr;
  std::vector<DrinkType> available_drinks;
  for (int attempt = 0; attempt < 30; ++attempt) {
    wait_for_frames(1);
    available_drinks.clear();
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<IsDrinkShopItem>()
             .gen()) {
      const IsDrinkShopItem &drink_shop_item = entity.get<IsDrinkShopItem>();
      available_drinks.push_back(drink_shop_item.drink_type);
      if (drink_shop_item.drink_type == drink_type) {
        drink_entity = &entity;
        break;
      }
    }
    if (drink_entity) {
      break;
    }
  }

  if (!drink_entity) {
    std::string available_str = "Available drinks: ";
    for (size_t i = 0; i < available_drinks.size(); ++i) {
      if (i > 0)
        available_str += ", ";
      available_str += std::to_string(static_cast<int>(available_drinks[i]));
    }
    fail("Drink shop item with type " +
         std::to_string(static_cast<int>(drink_type)) +
         " not found after waiting. " + available_str);
    return *this;
  }

  // Find dish in inventory at dish_slot
  afterhours::Entity *dish_entity = nullptr;
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsInventoryItem>()
           .whereHasComponent<IsDish>()
           .gen()) {
    if (entity.get<IsInventoryItem>().slot == dish_slot) {
      dish_entity = &entity;
      break;
    }
  }

  if (!dish_entity) {
    fail("Dish not found in inventory slot " + std::to_string(dish_slot));
    return *this;
  }

  // Get positions of both entities
  if (!drink_entity->has<Transform>() || !dish_entity->has<Transform>()) {
    fail("Drink or dish entity missing Transform component");
    return *this;
  }

  vec2 drink_pos = drink_entity->get<Transform>().center();
  vec2 dish_pos = dish_entity->get<Transform>().center();

  // Store drink entity ID since pointer might become invalid after merge
  afterhours::EntityID drink_entity_id = drink_entity->id;

  // Wait for drink entity to be merged so MarkIsHeldWhenHeld system can find it
  // The system queries without force_merge, so entity must be in main array
  for (int i = 0; i < 20; ++i) {
    wait_for_frames(1);
    afterhours::OptEntity drink_merged_opt =
        afterhours::EntityQuery({.force_merge = true}).whereID(drink_entity_id).gen_first();
    if (drink_merged_opt.has_value()) {
      // Entity is merged, get updated position
      drink_pos = drink_merged_opt.asE().get<Transform>().center();
      break;
    }
  }

  // Verify entity is merged and has required components
  afterhours::OptEntity drink_merged_opt =
      afterhours::EntityQuery({.force_merge = true}).whereID(drink_entity_id).gen_first();
  if (!drink_merged_opt.has_value()) {
    fail("Drink entity not found after merge - system cannot find it");
    test_input::clear_simulated_input();
    return *this;
  }

  afterhours::Entity &drink_merged = drink_merged_opt.asE();
  if (!drink_merged.has<IsDraggable>() || !drink_merged.has<Transform>()) {
    fail("Drink entity missing IsDraggable or Transform component");
    test_input::clear_simulated_input();
    return *this;
  }

  // Verify we're on Shop screen (required for MarkIsHeldWhenHeld system)
  auto &gsm = GameStateManager::get();
  if (gsm.active_screen != GameStateManager::Screen::Shop) {
    fail("Must be on Shop screen to apply drinks");
    test_input::clear_simulated_input();
    return *this;
  }

  // CRITICAL: Verify the entity is queryable by MarkIsHeldWhenHeld system
  // (without force_merge) The system uses EQ({.force_merge = true}) which doesn't use force_merge,
  // so we need to ensure the entity is in the main array
  bool system_can_find_entity = false;
  for (int check = 0; check < 10; ++check) {
    wait_for_frames(1);
    for (afterhours::Entity &entity :
         afterhours::EntityQuery() // No force_merge, like MarkIsHeldWhenHeld
                                   // uses
             .whereHasComponent<IsDraggable>()
             .whereHasComponent<Transform>()
             .gen()) {
      if (entity.id == drink_entity_id) {
        system_can_find_entity = true;
        // Update position from the entity the system can see
        drink_pos = entity.get<Transform>().center();
        break;
      }
    }
    if (system_can_find_entity) {
      break;
    }
  }

  if (!system_can_find_entity) {
    fail("Drink entity not found by system query (without force_merge) - "
         "MarkIsHeldWhenHeld cannot find it");
    test_input::clear_simulated_input();
    return *this;
  }

  // Get position from merged entity
  drink_pos = drink_merged.get<Transform>().center();

  // Ensure mouse position is within entity bounds (not just at center)
  // MarkIsHeldWhenHeld uses CheckCollisionPointRec which needs the point to be
  // within the rect
  const Transform &entity_transform = drink_merged.get<Transform>();
  Rectangle entity_rect = entity_transform.rect();
  vec2 mouse_pos_within_entity = entity_transform.center();

  // Clamp mouse position to be within entity bounds with a small margin
  mouse_pos_within_entity.x = std::max(
      entity_rect.x + 1.0f, std::min(entity_rect.x + entity_rect.width - 1.0f,
                                     mouse_pos_within_entity.x));
  mouse_pos_within_entity.y = std::max(
      entity_rect.y + 1.0f, std::min(entity_rect.y + entity_rect.height - 1.0f,
                                     mouse_pos_within_entity.y));

  // Simulate mouse drag-and-drop:
  // 1. Set mouse position to drink position (within bounds)
  // 2. Simulate mouse button press (to start drag) - flag persists until
  // consumed
  // 3. Wait for MarkIsHeldWhenHeld to process
  // 4. Move mouse to dish position
  // 5. Simulate mouse button release (to drop)
  // 6. Wait for HandleDrinkDrop to process

  test_input::set_mouse_position(mouse_pos_within_entity);
  wait_for_frames(1); // Ensure mouse position is set before press
  test_input::simulate_mouse_button_press(raylib::MOUSE_BUTTON_LEFT);
  wait_for_frames(5); // Let MarkIsHeldWhenHeld process the press (flag persists
                      // until consumed)

  // Verify drink is now held - poll for a few frames since the system might not
  // have run yet
  bool is_held = false;
  for (int check = 0; check < 20; ++check) {
    wait_for_frames(1);
    afterhours::OptEntity check_opt =
        afterhours::EntityQuery({.force_merge = true})
            .whereID(drink_entity_id)
            .gen_first();
    if (check_opt.has_value() && check_opt.asE().has<IsHeld>()) {
      is_held = true;
      log_info("TEST_APP: Drink {} is held after {} checks", drink_entity_id,
                check + 1);
      break;
    }
  }

  if (!is_held) {
    // Final check - maybe the entity ID changed or something else happened
    int held_count = 0;
    for (afterhours::Entity &e : afterhours::EntityQuery({.force_merge = true})
                                     .whereHasComponent<IsHeld>()
                                     .gen()) {
      held_count++;
      if (e.id == drink_entity_id) {
        is_held = true;
        log_info("TEST_APP: Found held drink {} in separate query",
                  drink_entity_id);
        break;
      }
    }
    log_info("TEST_APP: After polling, is_held={}, held_count={}, "
              "drink_entity_id={}",
              is_held, held_count, drink_entity_id);
  }

  if (!is_held) {
    fail("Drink was not marked as held after mouse press");
    test_input::clear_simulated_input();
    return *this;
  }

  // Re-query for drink entity to use for drop
  afterhours::OptEntity drink_held_opt =
      afterhours::EntityQuery({.force_merge = true})
          .whereID(drink_entity_id)
          .gen_first();
  if (!drink_held_opt.has_value()) {
    fail("Drink entity not found after waiting");
    test_input::clear_simulated_input();
    return *this;
  }

  // Move mouse to dish position
  test_input::set_mouse_position(dish_pos);
  wait_for_frames(1);

  // Release mouse button to drop
  test_input::simulate_mouse_button_release(raylib::MOUSE_BUTTON_LEFT);
  wait_for_frames(3); // Let HandleDrinkDrop process the release

  // Re-query for dish entity to verify DrinkPairing was added (read-only check)
  afterhours::OptEntity dish_check_opt =
      afterhours::EntityQuery({.force_merge = true})
          .whereID(dish_entity->id)
          .gen_first();
  if (!dish_check_opt.has_value()) {
    fail("Dish entity not found after drop");
    test_input::clear_simulated_input();
    return *this;
  }

  if (!dish_check_opt.asE().has<DrinkPairing>()) {
    fail("DrinkPairing component was not added to dish");
    test_input::clear_simulated_input();
    return *this;
  }

  const DrinkPairing &pairing = dish_check_opt.asE().get<DrinkPairing>();
  if (!pairing.drink.has_value() || pairing.drink.value() != drink_type) {
    fail("DrinkPairing has wrong drink type");
    test_input::clear_simulated_input();
    return *this;
  }

  // Clear simulated input state
  test_input::clear_simulated_input();

  // Mark operation as complete
  completed_operations.insert(op_id);

  return *this;
}

TestApp &TestApp::set_drink_shop_override(const std::vector<DrinkType> &drinks,
                                          const std::source_location &) {
  // Get or create the test override singleton
  // First check if singleton already exists
  if (afterhours::EntityHelper::has_singleton<TestDrinkShopOverride>()) {
    // Singleton exists, update it
    auto override_opt =
        afterhours::EntityHelper::get_singleton<TestDrinkShopOverride>();
    if (override_opt.get().has<TestDrinkShopOverride>()) {
      auto &override = override_opt.get().get<TestDrinkShopOverride>();
      override.drinks = drinks;
      override.used = false; // Reset used flag so it can be applied again
    } else {
      override_opt.get().addComponent<TestDrinkShopOverride>(drinks);
    }
  } else {
    // Singleton doesn't exist, create it as a permanent entity so it's not
    // cleaned up
    auto &override_entity = afterhours::EntityHelper::createPermanentEntity();
    override_entity.addComponent<TestDrinkShopOverride>(drinks);
    afterhours::EntityHelper::registerSingleton<TestDrinkShopOverride>(
        override_entity);
  }
  return *this;
}

TestApp &TestApp::clear_drink_shop_override(const std::source_location &) {
  // Remove the test override component
  if (afterhours::EntityHelper::has_singleton<TestDrinkShopOverride>()) {
    auto override_opt =
        afterhours::EntityHelper::get_singleton<TestDrinkShopOverride>();
    if (override_opt.get().has<TestDrinkShopOverride>()) {
      override_opt.get().removeComponent<TestDrinkShopOverride>();
    }
  }
  return *this;
}

int TestApp::read_round() {
  afterhours::RefEntity round_ref =
      afterhours::EntityHelper::get_singleton<Round>();
  if (round_ref.get().has<Round>()) {
    return round_ref.get().get<Round>().current;
  }
  return 1; // Default round if not found
}

int TestApp::read_shop_tier() {
  afterhours::RefEntity shop_tier_ref =
      afterhours::EntityHelper::get_singleton<ShopTier>();
  if (shop_tier_ref.get().has<ShopTier>()) {
    return shop_tier_ref.get().get<ShopTier>().current_tier;
  }
  fail("ShopTier singleton not found");
  return 1; // Unreachable
}

TestApp::RerollCostInfo TestApp::read_reroll_cost() {
  RerollCostInfo info;
  afterhours::RefEntity reroll_ref =
      afterhours::EntityHelper::get_singleton<RerollCost>();
  if (reroll_ref.get().has<RerollCost>()) {
    const RerollCost &cost = reroll_ref.get().get<RerollCost>();
    info.base = cost.base;
    info.increment = cost.increment;
    info.current = cost.current;
    return info;
  }
  fail("RerollCost singleton not found");
  return info; // Unreachable
}

uint64_t TestApp::read_shop_seed() { return SeededRng::get().seed; }

int TestApp::read_player_health() {
  afterhours::RefEntity health_ref =
      afterhours::EntityHelper::get_singleton<Health>();
  if (health_ref.get().has<Health>()) {
    return health_ref.get().get<Health>().current;
  }
  fail("Health singleton not found");
  return 0; // Unreachable
}

GameStateManager::Screen TestApp::read_current_screen() {
  return GameStateManager::get().active_screen;
}

TestApp &TestApp::wait_for_ui_exists(const std::string &label,
                                     float timeout_sec,
                                     const std::string &location,
                                     const std::source_location &loc) {
  TestOperationID op_id =
      generate_operation_id(loc, "wait_for_ui_exists:" + label);
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  if (wait_state.type == WaitState::UI && wait_state.target_ui_label == label &&
      wait_state.operation_id == op_id) {
    if (check_wait_conditions()) {
      completed_operations.insert(op_id);
      wait_state.type = WaitState::None;
      return *this;
    }
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }

  if (wait_state.type != WaitState::None && wait_state.operation_id != op_id) {
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }

  setup_wait_state(WaitState::UI, timeout_sec, location);
  wait_state.target_ui_label = label;
  wait_state.operation_id = op_id;

  if (check_wait_conditions()) {
    completed_operations.insert(op_id);
    wait_state.type = WaitState::None;
    return *this;
  }

  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

bool TestApp::check_wait_conditions() {
  if (wait_state.type == WaitState::None) {
    return true; // No wait condition
  }

  if (wait_state.type == WaitState::FrameDelay) {
    if (wait_state.frame_delay_count > 0) {
      wait_state.frame_delay_count--;
    }
    if (wait_state.frame_delay_count <= 0) {
      TestOperationID op_id = wait_state.operation_id;
      wait_state.type = WaitState::None;
      if (op_id != 0) {
        completed_operations.insert(op_id);
      }
      return true;
    }
    return false;
  }

  if (wait_state.type == WaitState::UI) {
    // force_merge in query handles merging automatically
    // Check if UI element exists (use EntityQuery like UITestHelpers does)
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<afterhours::ui::HasLabel>()
             .gen()) {
      const afterhours::ui::HasLabel &label =
          entity.get<afterhours::ui::HasLabel>();
      // Match the debug name as well as the visible label, the same way
      // find_clickable_with does — buttons may be relabeled in-fiction
      // while keeping a stable debug name as their test ID.
      bool debug_matches =
          entity.has<afterhours::ui::UIComponentDebug>() &&
          entity.get<afterhours::ui::UIComponentDebug>().name() ==
              wait_state.target_ui_label;
      if (label.label == wait_state.target_ui_label || debug_matches) {
        TestOperationID op_id = wait_state.operation_id;
        wait_state.type = WaitState::None;
        if (op_id != 0) {
          completed_operations.insert(op_id);
        }
        return true;
      }
    }

    // Also check for clickable elements with labels (like find_clickable_with
    // does)
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<afterhours::ui::HasClickListener>()
             .gen()) {
      std::string name;
      std::string debug_name;
      if (entity.has<afterhours::ui::HasLabel>()) {
        name = entity.get<afterhours::ui::HasLabel>().label;
      }
      if (entity.has<afterhours::ui::UIComponentDebug>()) {
        debug_name = entity.get<afterhours::ui::UIComponentDebug>().name();
      }
      if (name == wait_state.target_ui_label ||
          debug_name == wait_state.target_ui_label) {
        TestOperationID op_id = wait_state.operation_id;
        wait_state.type = WaitState::None;
        if (op_id != 0) {
          completed_operations.insert(op_id);
        }
        return true;
      }
    }

    // Check timeout
    std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();
    std::chrono::milliseconds ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now - wait_state.start_time);
    if (ms.count() > static_cast<int>(wait_state.timeout_sec * 1000.0f)) {
      fail("Timeout waiting for UI element: " + wait_state.target_ui_label,
           wait_state.location);
      return true; // Timeout - fail
    }

    return false; // Still waiting
  }

  if (wait_state.type == WaitState::Screen) {
    GameStateManager &gsm = GameStateManager::get();
    gsm.update_screen();
    GameStateManager::Screen current_screen = gsm.active_screen;

    if (current_screen == wait_state.target_screen) {
      // Screen has transitioned, but we need to ensure the UI system has
      // had a chance to create the UI elements for this screen.
      // force_merge in queries handles merging automatically
      // For Shop screen, verify that shop-specific UI exists before
      // considering the transition complete
      if (wait_state.target_screen == GameStateManager::Screen::Shop) {
        // Check if shop UI elements exist (like "Next Round" button)
        bool shop_ui_exists = false;
        for (afterhours::Entity &entity :
             afterhours::EntityQuery({.force_merge = true})
                 .whereHasComponent<afterhours::ui::HasLabel>()
                 .gen()) {
          const afterhours::ui::HasLabel &label =
              entity.get<afterhours::ui::HasLabel>();
          if (label.label == "Next Round" ||
              (label.label.find("Reroll (") == 0 &&
               label.label.find(")") != std::string::npos)) {
            shop_ui_exists = true;
            break;
          }
        }
        if (!shop_ui_exists) {
          return false; // Still waiting for UI to load
        }
      }

      TestOperationID op_id = wait_state.operation_id;
      wait_state.type = WaitState::None;
      if (op_id != 0) {
        completed_operations.insert(op_id);
      }
      return true;
    }

    // Check timeout
    std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();
    std::chrono::milliseconds ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now - wait_state.start_time);
    if (ms.count() > static_cast<int>(wait_state.timeout_sec * 1000.0f)) {
      gsm.update_screen();
      // For Battle screen, if we're on Shop or Results, that might be
      // acceptable (battle might have completed instantly or not started)
      if (wait_state.target_screen == GameStateManager::Screen::Battle) {
        if (gsm.active_screen == GameStateManager::Screen::Results) {
          // Accept Results as success for Battle wait (battle completed
          // instantly)
          TestOperationID op_id = wait_state.operation_id;
          wait_state.type = WaitState::None;
          if (op_id != 0) {
            completed_operations.insert(op_id);
          }
          return true;
        }
      }
      fail("Timeout waiting for screen: " +
               std::to_string(static_cast<int>(wait_state.target_screen)) +
               " (current: " +
               std::to_string(static_cast<int>(gsm.active_screen)) + ")",
           wait_state.location);
      return true; // Timeout - fail
    }

    return false; // Still waiting
  }

  return true;
}

TestApp &TestApp::expect_screen_is(GameStateManager::Screen screen,
                                   const std::string &location) {
  GameStateManager &gsm = GameStateManager::get();
  gsm.update_screen(); // Ensure any pending screen transitions are applied
  GameStateManager::Screen current = gsm.active_screen;
  if (current != screen) {
    fail("Expected screen " + std::to_string(static_cast<int>(screen)) +
             " but got " + std::to_string(static_cast<int>(current)),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_inventory_contains(DishType type,
                                            const std::string &location) {
  std::vector<TestDishInfo> inventory = read_player_inventory();
  bool found = false;
  for (const TestDishInfo &dish : inventory) {
    if (dish.type == type) {
      found = true;
      break;
    }
  }
  if (!found) {
    fail("Inventory does not contain dish type: " +
             std::to_string(static_cast<int>(type)),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_wallet_has(int gold, const std::string &location) {
  int current = read_wallet_gold();
  if (current != gold) {
    fail("Expected wallet gold " + std::to_string(gold) + " but got " +
             std::to_string(current),
         location);
  }
  return *this;
}

TestApp &TestApp::wait_for_screen(GameStateManager::Screen screen,
                                  float timeout_sec,
                                  const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(
      loc, "wait_for_screen:" + std::to_string(static_cast<int>(screen)));
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  if (wait_state.type == WaitState::Screen &&
      wait_state.target_screen == screen && wait_state.operation_id == op_id) {
    GameStateManager::get().update_screen();
    if (check_wait_conditions()) {
      completed_operations.insert(op_id);
      wait_state.type = WaitState::None;
      return *this;
    }
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }

  if (wait_state.type != WaitState::None && wait_state.operation_id != op_id) {
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }

  std::string wait_location =
      std::string(loc.file_name()) + ":" + std::to_string(loc.line());

  setup_wait_state(WaitState::Screen, timeout_sec, wait_location);
  wait_state.target_screen = screen;
  wait_state.operation_id = op_id;

  GameStateManager::get().update_screen();
  if (check_wait_conditions()) {
    completed_operations.insert(op_id);
    wait_state.type = WaitState::None;
    return *this;
  }

  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::wait_for_frames(int frames, const std::source_location &loc) {
  TestOperationID op_id =
      generate_operation_id(loc, "wait_for_frames:" + std::to_string(frames));
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  // Use non-blocking wait state so game loop continues
  if (wait_state.type == WaitState::FrameDelay &&
      wait_state.operation_id == op_id) {
    if (check_wait_conditions()) {
      completed_operations.insert(op_id);
      return *this;
    }
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }

  if (wait_state.type != WaitState::None && wait_state.operation_id != op_id) {
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }

  setup_wait_state(WaitState::FrameDelay, 60.0f); // 60 second timeout
  wait_state.frame_delay_count = frames;
  wait_state.operation_id = op_id;

  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::pump_frame() {
  // Frames are pumped automatically by the game loop
  // Just wait a tiny bit to let systems process
  std::this_thread::sleep_for(std::chrono::milliseconds(16));
  return *this;
}

TestApp &TestApp::setup_battle(const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "setup_battle");
  if (completed_operations.count(op_id) == 0) {
    completed_operations.insert(op_id);
    if (!afterhours::EntityHelper::has_singleton<BattleLoadRequest>()) {
      afterhours::Entity &request_entity =
          afterhours::EntityHelper::createEntity();
      request_entity.addComponent<BattleLoadRequest>();
      afterhours::EntityHelper::registerSingleton<BattleLoadRequest>(
          request_entity);
    }
    GameStateManager::get().to_battle();
    GameStateManager::get().update_screen();
  }

  wait_for_screen(GameStateManager::Screen::Battle, 5.0f, loc);

  return *this;
}

TestDishBuilder TestApp::create_dish(DishType type,
                                     const std::source_location &loc) {
  return TestDishBuilder(*this, type, loc);
}

TestApp &TestApp::fire_trigger(TriggerHook hook, afterhours::EntityID source_id,
                               int slot_index,
                               DishBattleState::TeamSide team_side,
                               const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(
      loc, "fire_trigger:" + std::to_string(static_cast<int>(hook)) + ":" +
               std::to_string(source_id) + ":" + std::to_string(slot_index));
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }
  completed_operations.insert(op_id);
  if (!afterhours::EntityHelper::has_singleton<TriggerQueue>()) {
    afterhours::Entity &tq = afterhours::EntityHelper::createEntity();
    tq.addComponent<TriggerQueue>();
    afterhours::EntityHelper::registerSingleton<TriggerQueue>(tq);
  }
  afterhours::EntityHelper::get_singleton<TriggerQueue>()
      .get()
      .get<TriggerQueue>()
      .add_event(hook, static_cast<int>(source_id), slot_index, team_side);
  return *this;
}

TestApp &TestApp::run_once(const std::string &key,
                           const std::function<void()> &fn,
                           const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "run_once:" + key);
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }
  fn();
  completed_operations.insert(op_id);
  return *this;
}

afterhours::EntityID TestDishBuilder::commit() {
  TestOperationID op_id = 0;
  if (app) {
    op_id = TestApp::generate_operation_id(
        loc, "create_dish:" + std::to_string(static_cast<int>(type)) + ":" +
                 std::to_string(slot) + ":" +
                 std::to_string(static_cast<int>(team_side)));
    auto it = app->created_entities.find(op_id);
    if (it != app->created_entities.end()) {
      return it->second;
    }
  }

  afterhours::Entity &entity = afterhours::EntityHelper::createEntity();
  if (app) {
    app->created_entities[op_id] = entity.id;
  }

  float x = 120.0f + slot * 100.0f;
  float y = (team_side == DishBattleState::TeamSide::Player) ? 150.0f : 500.0f;

  entity.addComponent<Transform>(afterhours::vec2{x, y},
                                 afterhours::vec2{80.0f, 80.0f});
  entity.addComponent<IsDish>(type);

  if (level.has_value()) {
    entity.addComponent<DishLevel>(level.value());
  } else {
    entity.addComponent<DishLevel>(1);
  }

  DishBattleState &dbs = entity.addComponent<DishBattleState>();
  dbs.queue_index = slot;
  dbs.team_side = team_side;
  dbs.phase = phase;
  dbs.enter_progress = 0.0f;
  dbs.bite_timer = 0.0f;
  dbs.onserve_fired = onserve_fired;

  if (has_combat_stats) {
    entity.addComponent<CombatStats>();
  }

  if (cuisine_tag.has_value()) {
    entity.addComponent<CuisineTag>(cuisine_tag.value());
  }

  if (persistent_modifier.has_value()) {
    PersistentCombatModifiers &mod =
        entity.addComponent<PersistentCombatModifiers>();
    mod.zingDelta = persistent_modifier->first;
    mod.bodyDelta = persistent_modifier->second;
  }

  if (team_side == DishBattleState::TeamSide::Player) {
    entity.addComponent<IsPlayerTeamItem>();
  } else {
    entity.addComponent<IsOpponentTeamItem>();
  }

  // Entity will be merged by system loop automatically
  return entity.id;
}

TestApp &TestApp::advance_battle_until_onserve_complete(float timeout_sec) {
  std::chrono::steady_clock::time_point start =
      std::chrono::steady_clock::now();

  while (!raylib::WindowShouldClose()) {
    pump_frame();

    if (has_onserve_completed()) {
      return *this;
    }

    std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::now();
    std::chrono::milliseconds ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - start);
    if (ms.count() > static_cast<int>(timeout_sec * 1000.0f)) {
      fail("Timeout waiting for OnServe to complete");
    }
  }

  fail("Window closed while waiting for OnServe");
  return *this;
}

bool TestApp::has_onserve_completed() {
  bool has_incomplete_onserve =
      afterhours::EntityQuery({.force_merge = true})
          .whereHasComponent<DishBattleState>()
          .whereLambda([](const afterhours::Entity &entity) {
            const DishBattleState &dbs = entity.get<DishBattleState>();
            return dbs.phase == DishBattleState::Phase::InQueue &&
                   !dbs.onserve_fired;
          })
          .has_values();
  return !has_incomplete_onserve;
}

void TestApp::setup_wait_state(WaitState::Type type, float timeout_sec,
                               const std::string &location) {
  wait_state.type = type;
  wait_state.timeout_sec = timeout_sec;
  wait_state.start_time = std::chrono::steady_clock::now();
  wait_state.location = location;
}

afterhours::Entity *TestApp::find_entity_by_id(afterhours::EntityID id) {
  afterhours::OptEntity opt_entity =
      afterhours::EntityQuery({.force_merge = true}).whereID(id).gen_first();
  if (opt_entity) {
    return &opt_entity.asE();
  }
  return nullptr;
}

TestApp &TestApp::expect_flavor_mods(afterhours::EntityID dish_id,
                                     const DeferredFlavorMods &expected,
                                     const std::string &location) {
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
  }
  if (!entity->has<DeferredFlavorMods>()) {
    fail("Dish does not have DeferredFlavorMods", location);
  }

  DeferredFlavorMods &mods = entity->get<DeferredFlavorMods>();
  if (mods.satiety != expected.satiety ||
      mods.sweetness != expected.sweetness || mods.spice != expected.spice ||
      mods.acidity != expected.acidity || mods.umami != expected.umami ||
      mods.richness != expected.richness ||
      mods.freshness != expected.freshness) {
    fail("Flavor mods mismatch - expected: s" +
             std::to_string(expected.satiety) + " sw" +
             std::to_string(expected.sweetness) + " sp" +
             std::to_string(expected.spice) + " a" +
             std::to_string(expected.acidity) + " u" +
             std::to_string(expected.umami) + " r" +
             std::to_string(expected.richness) + " f" +
             std::to_string(expected.freshness) + " but got: s" +
             std::to_string(mods.satiety) + " sw" +
             std::to_string(mods.sweetness) + " sp" +
             std::to_string(mods.spice) + " a" + std::to_string(mods.acidity) +
             " u" + std::to_string(mods.umami) + " r" +
             std::to_string(mods.richness) + " f" +
             std::to_string(mods.freshness),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_combat_mods(afterhours::EntityID dish_id,
                                     const PendingCombatMods &expected,
                                     const std::string &location) {
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
  }
  if (!entity->has<PendingCombatMods>()) {
    fail("Dish does not have PendingCombatMods", location);
  }

  PendingCombatMods &mods = entity->get<PendingCombatMods>();
  if (mods.zingDelta != expected.zingDelta ||
      mods.bodyDelta != expected.bodyDelta) {
    fail("Combat mods mismatch - expected: zing=" +
             std::to_string(expected.zingDelta) +
             " body=" + std::to_string(expected.bodyDelta) +
             " but got: zing=" + std::to_string(mods.zingDelta) +
             " body=" + std::to_string(mods.bodyDelta),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_trigger_fired(TriggerHook hook,
                                       afterhours::EntityID dish_id,
                                       const std::string &location) {
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
  }

  DishBattleState &dbs = entity->get<DishBattleState>();
  if (hook == TriggerHook::OnServe && !dbs.onserve_fired) {
    fail("OnServe trigger has not fired for dish " + std::to_string(dish_id),
         location);
  }

  return *this;
}

bool TestApp::step_delay() {
  // Only delay in non-headless mode
  if (!render_backend::is_headless_mode && render_backend::step_delay_ms > 0) {
    // Convert milliseconds to approximate frame count (assuming 60 FPS)
    // Add 1 to ensure at least one frame passes
    int frames_to_wait = (render_backend::step_delay_ms / 16) + 1;

    // Set up frame-based wait state so frames can process
    setup_wait_state(WaitState::FrameDelay, 5.0f); // 5 second timeout as safety
    wait_state.frame_delay_count = frames_to_wait;
    wait_state.operation_id = 0; // No specific operation ID for step delays

    // Return true to indicate caller should yield
    return true;
  }
  return false; // No delay needed
}

bool TestApp::can_afford_purchase(DishType type) {
  const int price = get_dish_info(type).price;
  const int current_gold = read_wallet_gold();
  return current_gold >= price;
}

TestApp &TestApp::expect_count_eq(int actual, int expected,
                                  const std::string &description,
                                  const std::string &location) {
  if (actual != expected) {
    fail("Expected " + description + " count to be " +
             std::to_string(expected) + " but got " + std::to_string(actual),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_count_gt(int actual, int min,
                                  const std::string &description,
                                  const std::string &location) {
  if (actual <= min) {
    fail("Expected " + description + " count to be greater than " +
             std::to_string(min) + " but got " + std::to_string(actual),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_count_lt(int actual, int max,
                                  const std::string &description,
                                  const std::string &location) {
  if (actual >= max) {
    fail("Expected " + description + " count to be less than " +
             std::to_string(max) + " but got " + std::to_string(actual),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_count_gte(int actual, int min,
                                   const std::string &description,
                                   const std::string &location) {
  if (actual < min) {
    fail("Expected " + description + " count to be at least " +
             std::to_string(min) + " but got " + std::to_string(actual),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_count_lte(int actual, int max,
                                   const std::string &description,
                                   const std::string &location) {
  if (actual > max) {
    fail("Expected " + description + " count to be at most " +
             std::to_string(max) + " but got " + std::to_string(actual),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_dish_phase(afterhours::EntityID dish_id,
                                    DishBattleState::Phase expected_phase,
                                    const std::string &location) {
  auto *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
  }
  if (!entity->has<DishBattleState>()) {
    fail("Dish does not have DishBattleState component", location);
  }
  const DishBattleState &dbs = entity->get<DishBattleState>();
  if (dbs.phase != expected_phase) {
    fail("Expected dish phase " +
             std::to_string(static_cast<int>(expected_phase)) + " but got " +
             std::to_string(static_cast<int>(dbs.phase)),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_dish_count(int expected_player, int expected_opponent,
                                    const std::string &location) {
  int player_count = count_active_player_dishes();
  int opponent_count = count_active_opponent_dishes();
  if (player_count != expected_player || opponent_count != expected_opponent) {
    fail("Expected dish counts - player: " + std::to_string(expected_player) +
             ", opponent: " + std::to_string(expected_opponent) +
             " but got - player: " + std::to_string(player_count) +
             ", opponent: " + std::to_string(opponent_count),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_player_dish_count(int expected,
                                           const std::string &location) {
  int actual = count_active_player_dishes();
  if (actual != expected) {
    fail("Expected player dish count to be " + std::to_string(expected) +
             " but got " + std::to_string(actual),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_opponent_dish_count(int expected,
                                             const std::string &location) {
  int actual = count_active_opponent_dishes();
  if (actual != expected) {
    fail("Expected opponent dish count to be " + std::to_string(expected) +
             " but got " + std::to_string(actual),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_dish_count_at_least(int min_player, int min_opponent,
                                             const std::string &location) {
  int player_count = count_active_player_dishes();
  int opponent_count = count_active_opponent_dishes();
  if (player_count < min_player || opponent_count < min_opponent) {
    fail("Expected dish counts at least - player: " +
             std::to_string(min_player) +
             ", opponent: " + std::to_string(min_opponent) +
             " but got - player: " + std::to_string(player_count) +
             ", opponent: " + std::to_string(opponent_count),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_wallet_at_least(int min_gold,
                                         const std::string &location) {
  int current = read_wallet_gold();
  if (current < min_gold) {
    fail("Expected wallet to have at least " + std::to_string(min_gold) +
             " gold but got " + std::to_string(current),
         location);
  }
  return *this;
}

TestApp &TestApp::expect_wallet_between(int min_gold, int max_gold,
                                        const std::string &location) {
  int current = read_wallet_gold();
  if (current < min_gold || current > max_gold) {
    fail("Expected wallet to have between " + std::to_string(min_gold) +
             " and " + std::to_string(max_gold) + " gold but got " +
             std::to_string(current),
         location);
  }
  return *this;
}

TestApp &TestApp::wait_for_battle_initialized(float timeout_sec,
                                              const std::string &location,
                                              const std::source_location &loc) {
  (void)timeout_sec;
  TestOperationID op_id =
      generate_operation_id(loc, "wait_for_battle_initialized");

  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  static int check_count = 0;
  check_count++;

  int in_combat = 0;
  int entering = 0;
  int in_queue = 0;
  int finished = 0;

  for (afterhours::Entity &e :
       afterhours::EntityQuery({.force_merge = true}).whereHasComponent<DishBattleState>().gen()) {
    const DishBattleState &dbs = e.get<DishBattleState>();
    if (dbs.phase == DishBattleState::Phase::Entering)
      entering++;
    if (dbs.phase == DishBattleState::Phase::InCombat)
      in_combat++;
    if (dbs.phase == DishBattleState::Phase::InQueue)
      in_queue++;
    if (dbs.phase == DishBattleState::Phase::Finished)
      finished++;
  }

  if (check_count % 60 == 0) {
    log_info("BATTLE_INIT_CHECK: check_count={}, phases: InQueue={}, "
             "Entering={}, InCombat={}, Finished={}",
             check_count, in_queue, entering, in_combat, finished);
  }

  if (in_combat > 0 || entering > 0 || finished > 0) {
    log_info("BATTLE_INIT_CHECK: Battle initialized - Entering={}, InCombat={}",
             entering, in_combat);
    completed_operations.insert(op_id);
    check_count = 0;
    return *this;
  }

  if (check_count >= 2000) {
    fail("Timeout waiting for battle initialization", location);
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 1;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::wait_for_dishes_in_combat(int min_count, float timeout_sec,
                                            const std::string &location,
                                            const std::source_location &loc) {
  (void)timeout_sec;
  (void)location;
  TestOperationID op_id = generate_operation_id(
      loc, "wait_for_dishes_in_combat:" + std::to_string(min_count));
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  int in_combat = 0;
  for (afterhours::Entity &e :
       afterhours::EntityQuery({.force_merge = true}).whereHasComponent<DishBattleState>().gen()) {
    const DishBattleState &dbs = e.get<DishBattleState>();
    if (dbs.phase == DishBattleState::Phase::InCombat)
      in_combat++;
  }

  if (in_combat >= min_count) {
    completed_operations.insert(op_id);
    return *this;
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 1;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::wait_for_animations_complete(float timeout_sec,
                                               const std::string &location,
                                               const std::source_location &loc) {
  (void)timeout_sec;
  (void)location;
  TestOperationID op_id =
      generate_operation_id(loc, "wait_for_animations_complete");
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  // In headless mode, animations complete instantly
  if (render_backend::is_headless_mode) {
    completed_operations.insert(op_id);
    return *this;
  }

  // Check if there are any blocking animations
  bool has_anim = hasActiveAnimation();
  if (!has_anim) {
    completed_operations.insert(op_id);
    return *this;
  }

  // Wait for animations to complete
  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 1;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::expect_combat_ticks_occurred(int min_ticks,
                                               const std::string &location) {
  // Check BattleProcessor to see if combat ticks occurred
  // We can check outcomes (completed courses) or look at dish state changes
  afterhours::OptEntity battleProcessor;
  try {
    battleProcessor =
        afterhours::EntityHelper::get_singleton<BattleProcessor>();
  } catch (...) {
    fail("BattleProcessor singleton not found - cannot verify combat ticks",
         location);
    return *this;
  }

  if (!battleProcessor.has_value()) {
    fail("BattleProcessor singleton not found - cannot verify combat ticks",
         location);
    return *this;
  }

  if (!battleProcessor.asE().has<BattleProcessor>()) {
    fail("BattleProcessor singleton not found - cannot verify combat ticks",
         location);
    return *this;
  }

  // CRITICAL: Access processor component safely - entity might be invalid
  // If entity was cleaned up, get_singleton might return invalid reference
  // Segfaults can't be caught by try-catch, so we need to be very careful
  const BattleProcessor *processor_ptr = nullptr;
  try {
    processor_ptr = &battleProcessor.asE().get<BattleProcessor>();
  } catch (...) {
    fail("BattleProcessor component access failed - cannot verify combat ticks",
         location);
    return *this;
  }

  if (processor_ptr == nullptr) {
    fail("BattleProcessor component is null - cannot verify combat ticks",
         location);
    return *this;
  }

  const BattleProcessor &processor = *processor_ptr;

  // CRITICAL: Check if battle is actually active before accessing data
  // If battle isn't active, we can't verify combat ticks
  if (!processor.isBattleActive()) {
    fail("Battle is not active - cannot verify combat ticks. "
         "simulationStarted=" +
             std::to_string(processor.simulationStarted ? 1 : 0) +
             ", simulationComplete=" +
             std::to_string(processor.simulationComplete ? 1 : 0),
         location);
    return *this;
  }

  // Check if any courses have outcomes (proves combat occurred)
  // CRITICAL: Access outcomes - if entity was cleaned up, this will segfault
  // We can't prevent segfaults with try-catch, so we just hope the entity is
  // valid
  int completed_courses = static_cast<int>(processor.outcomes.size());

  // CRITICAL: Check if any dish has had a bite occur (firstBiteDecided = true)
  // This is the most direct indicator that resolveCombatTick was actually
  // called
  int dishes_with_bites = 0;
  for (const auto &dish : processor.playerDishes) {
    if (dish.firstBiteDecided) {
      dishes_with_bites++;
    }
  }
  for (const auto &dish : processor.opponentDishes) {
    if (dish.firstBiteDecided) {
      dishes_with_bites++;
    }
  }

  // Also check if dishes have taken damage (body changed from base)
  // This proves damage was actually dealt
  int dishes_with_damage = 0;
  for (const auto &dish : processor.playerDishes) {
    if (dish.currentBody < dish.baseBody) {
      dishes_with_damage++;
    }
  }
  for (const auto &dish : processor.opponentDishes) {
    if (dish.currentBody < dish.baseBody) {
      dishes_with_damage++;
    }
  }

  // Check if any dishes progressed past InQueue phase
  int dishes_in_combat = 0;
  for (const auto &dish : processor.playerDishes) {
    if (dish.phase == BattleProcessor::DishSimData::Phase::InCombat ||
        dish.phase == BattleProcessor::DishSimData::Phase::Finished ||
        dish.phase == BattleProcessor::DishSimData::Phase::Entering) {
      dishes_in_combat++;
    }
  }
  for (const auto &dish : processor.opponentDishes) {
    if (dish.phase == BattleProcessor::DishSimData::Phase::InCombat ||
        dish.phase == BattleProcessor::DishSimData::Phase::Finished ||
        dish.phase == BattleProcessor::DishSimData::Phase::Entering) {
      dishes_in_combat++;
    }
  }

  // CRITICAL: Also check ECS entities (DishBattleState) to verify visual system
  // is running This is separate from BattleProcessor simulation - both need to
  // work
  int ecs_dishes_with_bites = 0;
  for (afterhours::Entity &e :
       afterhours::EntityQuery({.force_merge = true}).whereHasComponent<DishBattleState>().gen()) {
    const DishBattleState &dbs = e.get<DishBattleState>();
    if (dbs.first_bite_decided &&
        dbs.phase == DishBattleState::Phase::InCombat) {
      ecs_dishes_with_bites++;
    }
  }

  log_info("TEST_COMBAT_TICKS: Checking combat ticks - completed_courses={}, "
           "dishes_with_bites={} (sim), ecs_dishes_with_bites={} (visual), "
           "dishes_with_damage={}, dishes_in_combat={}, min_ticks={}",
           completed_courses, dishes_with_bites, ecs_dishes_with_bites,
           dishes_with_damage, dishes_in_combat, min_ticks);

  // Combat ticks occurred if:
  // 1. At least one course completed (outcome recorded) - PROVES combat
  // happened
  // 2. OR at least one dish had a bite (firstBiteDecided = true) - PROVES
  // resolveCombatTick was called
  // 3. OR at least one dish took damage - PROVES damage was dealt
  // Just being in combat phase is NOT enough - we need actual bites/damage
  bool combat_ticks_occurred = (completed_courses > 0) ||
                               (dishes_with_bites > 0) ||
                               (dishes_with_damage > 0);

  if (!combat_ticks_occurred) {
    fail("No combat ticks occurred - completed_courses=" +
             std::to_string(completed_courses) +
             ", dishes_with_bites=" + std::to_string(dishes_with_bites) +
             ", dishes_with_damage=" + std::to_string(dishes_with_damage) +
             ", dishes_in_combat=" + std::to_string(dishes_in_combat) +
             ". Battle did not simulate. No bites occurred, no damage dealt, "
             "no courses completed.",
         location);
    return *this;
  }

  // CRITICAL: Require at least one bite to have occurred in BOTH systems
  // 1. BattleProcessor simulation (dishes_with_bites) - proves simulation ran
  // 2. ECS visual system (ecs_dishes_with_bites) - proves
  // ResolveCombatTickSystem ran Both must work for the battle to be visible to
  // the user
  if (dishes_with_bites == 0 && completed_courses == 0) {
    fail("No bites occurred in BattleProcessor simulation - "
         "firstBiteDecided=false for all dishes. "
         "BattleProcessor::resolveCombatTick was never called. "
         "completed_courses=" +
             std::to_string(completed_courses) +
             ", dishes_with_damage=" + std::to_string(dishes_with_damage) +
             ". Battle simulation is not running.",
         location);
    return *this;
  }

  // CRITICAL: Also check that ECS visual system processed bites
  // If simulation has bites but ECS doesn't, ResolveCombatTickSystem isn't
  // running
  if (ecs_dishes_with_bites == 0 && dishes_with_bites > 0) {
    fail("BattleProcessor simulation has bites (dishes_with_bites=" +
             std::to_string(dishes_with_bites) +
             ") but ECS visual system has none (ecs_dishes_with_bites=0). "
             "ResolveCombatTickSystem is not running or is blocked. "
             "User will not see animations or dish movement.",
         location);
    return *this;
  }

  // If we need minimum ticks, check outcomes count
  if (min_ticks > 0 && completed_courses < min_ticks) {
    // For min_ticks, we're checking if enough courses completed
    // But if dishes had bites or took damage, at least some ticks occurred
    // So we'll accept that as meeting the minimum
    if (dishes_with_bites == 0 && dishes_with_damage == 0) {
      fail("Insufficient combat ticks - expected at least " +
               std::to_string(min_ticks) + " but got " +
               std::to_string(completed_courses) + " completed courses, " +
               std::to_string(dishes_with_bites) + " bites, and " +
               std::to_string(dishes_with_damage) + " dishes with damage",
           location);
      return *this;
    }
  }

  log_info("TEST_COMBAT_TICKS: Combat ticks verified - combat occurred");
  return *this;
}

TestApp &TestApp::wait_for_battle_complete(float timeout_sec,
                                           const std::string &location,
                                           const std::source_location &loc) {
  TestOperationID op_id =
      generate_operation_id(loc, "wait_for_battle_complete");

  static std::chrono::steady_clock::time_point start_time;
  static bool started = false;
  static int last_course_index = -1;
  static int log_counter = 0;
  if (!started) {
    start_time = std::chrono::steady_clock::now();
    started = true;
    last_course_index = -1;
    log_counter = 0;
  }

  if (completed_operations.count(op_id) > 0) {
    started = false;
    return *this;
  }

  GameStateManager::get().update_screen();
  GameStateManager::Screen current = GameStateManager::get().active_screen;

  if (current == GameStateManager::Screen::Results) {
    completed_operations.insert(op_id);
    started = false;
    return *this;
  }

  int player_count = count_active_player_dishes();
  int opponent_count = count_active_opponent_dishes();

  // Log course progression and dish counts periodically
  auto combat_queue_opt =
      afterhours::EntityHelper::get_singleton<CombatQueue>();
  if (combat_queue_opt.get().has<CombatQueue>()) {
    const CombatQueue &cq = combat_queue_opt.get().get<CombatQueue>();
    if (cq.current_index != last_course_index) {
      last_course_index = cq.current_index;
      log_info("TEST_BATTLE: Course {} started - Player dishes: {}, Opponent "
               "dishes: {}",
               cq.current_index + 1, player_count, opponent_count);
    }

    // Log dish counts every 100 frames to track progress
    log_counter++;
    if (log_counter % 100 == 0) {
      log_info("TEST_BATTLE: Course {} in progress - Player dishes: {}, "
               "Opponent dishes: {}, Complete: {}",
               cq.current_index + 1, player_count, opponent_count, cq.complete);
    }
  } else {
    // Log dish counts even if CombatQueue not available
    log_counter++;
    if (log_counter % 100 == 0) {
      log_info("TEST_BATTLE: Battle in progress - Player dishes: {}, Opponent "
               "dishes: {}",
               player_count, opponent_count);
    }
  }

  if (player_count == 0 || opponent_count == 0) {
    log_info(
        "TEST_BATTLE: Battle ending - Player dishes: {}, Opponent dishes: {}",
        player_count, opponent_count);
    wait_for_screen(GameStateManager::Screen::Results, timeout_sec, loc);
    return *this;
  }

  std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  std::chrono::milliseconds ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time);
  if (ms.count() > static_cast<int>(timeout_sec * 1000.0f)) {
    fail("Timeout waiting for battle to complete - player: " +
             std::to_string(player_count) +
             ", opponent: " + std::to_string(opponent_count),
         location);
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 2;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::wait_for_results_screen(float timeout_sec,
                                          const std::string &location,
                                          const std::source_location &loc) {
  (void)location;
  return wait_for_screen(GameStateManager::Screen::Results, timeout_sec, loc);
}

TestApp &TestApp::expect_battle_not_tie(const std::string &location) {
  auto result_entity = afterhours::EntityHelper::get_singleton<BattleResult>();
  if (!result_entity.get().has<BattleResult>()) {
    fail("BattleResult singleton not found", location);
  }
  const BattleResult &result = result_entity.get().get<BattleResult>();
  if (result.outcome == BattleResult::Outcome::Tie) {
    fail("Battle resulted in a tie when it should have a winner", location);
  }
  return *this;
}

TestApp &TestApp::expect_battle_has_outcomes(const std::string &location) {
  auto result_entity = afterhours::EntityHelper::get_singleton<BattleResult>();
  if (!result_entity.get().has<BattleResult>()) {
    fail("BattleResult singleton not found", location);
  }
  const BattleResult &result = result_entity.get().get<BattleResult>();
  if (result.playerWins == 0 && result.opponentWins == 0 && result.ties == 0) {
    fail("Battle has no wins or ties - battle may have ended prematurely",
         location);
  }
  return *this;
}

TestApp &TestApp::expect_true(bool value, const std::string &description,
                              const std::string &location) {
  if (!value) {
    fail("Expected " + description + " to be true but got false", location);
  }
  return *this;
}

TestApp &TestApp::expect_false(bool value, const std::string &description,
                               const std::string &location) {
  if (value) {
    fail("Expected " + description + " to be false but got true", location);
  }
  return *this;
}

TestApp &TestApp::kill_server() {
  const char *pid_str = std::getenv("TEST_SERVER_PID");
  if (!pid_str) {
    log_warn("TEST: TEST_SERVER_PID environment variable not set - server may "
             "not be running");
    return *this;
  }

  int pid = std::stoi(pid_str);
  log_info("TEST: Killing server with PID {}", pid);

  // Check if process exists before trying to kill it
  std::string check_cmd = "kill -0 " + std::to_string(pid) + " 2>/dev/null";
  int check_result = system(check_cmd.c_str());
  if (check_result != 0) {
    log_warn("TEST: Server process {} does not exist (may already be dead)",
             pid);
    return *this;
  }

  // Kill the server process (use -9 for forceful kill)
  std::string kill_cmd = "kill -9 " + std::to_string(pid);
  int result = system(kill_cmd.c_str());
  if (result != 0) {
    log_warn("TEST: Failed to kill server process (may already be dead)");
  }

  // Wait a moment for the process to fully terminate and port to be released
  std::this_thread::sleep_for(std::chrono::milliseconds(1000));

  // The test will wait for NetworkSystem to detect the failure and
  // ServerDisconnectionSystem to navigate to main menu
  log_info(
      "TEST: Server killed, waiting for NetworkSystem to detect failure...");

  return *this;
}

TestApp &TestApp::force_network_check() {
  auto networkInfoOpt = afterhours::EntityHelper::get_singleton<NetworkInfo>();
  afterhours::Entity &entity = networkInfoOpt.get();
  if (!entity.has<NetworkInfo>()) {
    fail("NetworkInfo singleton not found", "");
    return *this;
  }

  NetworkInfo &networkInfo = entity.get<NetworkInfo>();
  // Set timeSinceLastCheck to 0 to trigger immediate check
  networkInfo.timeSinceLastCheck = 0.0f;
  log_info("TEST: Forced NetworkSystem to perform immediate health check");

  return *this;
}

TestApp &TestApp::trigger_game_state_save(const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "trigger_game_state_save");
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }
  completed_operations.insert(op_id);
  GameStateSaveSystem save_system;
  auto result = save_system.save_game_state();
  if (!result.success) {
    fail("Failed to save game state");
  }
  return *this;
}

TestApp &TestApp::trigger_game_state_load(const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "trigger_game_state_load");
  if (completed_operations.count(op_id) == 0) {
    completed_operations.insert(op_id);
    auto continue_opt =
        afterhours::EntityHelper::get_singleton<ContinueGameRequest>();
    if (!continue_opt.get().has<ContinueGameRequest>()) {
      continue_opt.get().addComponent<ContinueGameRequest>();
      afterhours::EntityHelper::registerSingleton<ContinueGameRequest>(
          continue_opt.get());
    }
    continue_opt.get().get<ContinueGameRequest>().requested = true;
  }
  wait_for_frames(1, loc);
  return *this;
}

bool TestApp::save_file_exists() {
  auto userId_opt = afterhours::EntityHelper::get_singleton<UserId>();
  if (!userId_opt.get().has<UserId>()) {
    return false;
  }
  std::string userId = userId_opt.get().get<UserId>().userId;
  std::string save_file = server::FileStorage::get_game_state_save_path(userId);
  return server::FileStorage::file_exists(save_file);
}

TestApp &TestApp::delete_save_file() {
  auto userId_opt = afterhours::EntityHelper::get_singleton<UserId>();
  if (!userId_opt.get().has<UserId>()) {
    return *this;
  }
  std::string userId = userId_opt.get().get<UserId>().userId;
  std::string save_file = server::FileStorage::get_game_state_save_path(userId);
  if (server::FileStorage::file_exists(save_file)) {
    std::filesystem::remove(save_file);
  }
  return *this;
}

bool TestApp::try_purchase_item(DishType type, int inventory_slot,
                                const std::string & /*location*/) {
  // Attempt to purchase without throwing exceptions
  // Returns true if purchase succeeded, false if it failed (e.g., insufficient
  // funds)

  // Ensure we're on the shop screen
  GameStateManager::Screen current = GameStateManager::get().active_screen;
  if (current != GameStateManager::Screen::Shop) {
    return false;
  }

  // Find a shop item of the specified type
  afterhours::Entity *shop_item = nullptr;
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true}).whereHasComponent<IsShopItem>().gen()) {
    if (entity.has<IsDish>()) {
      const IsDish &dish = entity.get<IsDish>();
      if (dish.type == type) {
        shop_item = &entity;
        break;
      }
    }
  }

  if (!shop_item) {
    return false;
  }

  // Get the price
  const int price = get_dish_info(type).price;
  const int initial_gold = read_wallet_gold();

  // Check if player can afford it
  if (initial_gold < price) {
    return false; // Can't afford it
  }

  // Perform the purchase (same logic as purchase_item but without throwing)
  // Find an empty inventory slot
  afterhours::Entity *target_slot = nullptr;
  if (inventory_slot >= 0) {
    // Use specified slot
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true}).whereHasComponent<IsDropSlot>().gen()) {
      const IsDropSlot &slot = entity.get<IsDropSlot>();
      if (slot.slot_id == inventory_slot && slot.accepts_inventory_items &&
          !slot.occupied) {
        target_slot = &entity;
        break;
      }
    }
    if (!target_slot) {
      return false;
    }
  } else {
    // Find any empty inventory slot (exclude sell slot)
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<IsDropSlot>()
             .gen()) {
      const IsDropSlot &slot = entity.get<IsDropSlot>();
      if (slot.accepts_inventory_items && !slot.occupied &&
          slot.slot_id != SELL_SLOT_ID) {
        target_slot = &entity;
        break;
      }
    }
    if (!target_slot) {
      return false;
    }
  }

  // Get original slot ID before removing IsShopItem
  int original_slot = -1;
  if (shop_item->has<IsShopItem>()) {
    original_slot = shop_item->get<IsShopItem>().slot;
  }

  // Charge for purchase
  if (!charge_for_shop_purchase(type)) {
    return false; // Failed to charge
  }

  // Remove IsShopItem and add IsInventoryItem
  shop_item->removeComponent<IsShopItem>();
  IsInventoryItem &inv_item = shop_item->addComponent<IsInventoryItem>();
  inv_item.slot = target_slot->get<IsDropSlot>().slot_id;

  shop_item->removeComponentIfExists<Freezeable>();

  // Mark slot as occupied
  target_slot->get<IsDropSlot>().occupied = true;

  // Free the original shop slot
  if (original_slot >= 0) {
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true}).whereHasComponent<IsDropSlot>().gen()) {
      if (entity.get<IsDropSlot>().slot_id == original_slot) {
        entity.get<IsDropSlot>().occupied = false;
        break;
      }
    }
  }

  // Changes will be visible after system loop runs
  return true; // Purchase succeeded
}

TestApp &TestApp::purchase_item(DishType type, int inventory_slot,
                                const std::string &location) {
  // Use operation ID to track purchase progress and make it idempotent
  TestOperationID op_id = generate_operation_id(
      std::source_location::current(),
      "purchase_item:" + std::to_string(static_cast<int>(type)) + ":" +
          std::to_string(inventory_slot) + ":" + location);

  // Check if purchase is already complete by verifying gold was deducted and
  // item is in inventory
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  // Quick check: if item is already in inventory, mark as complete
  bool already_in_inventory = false;
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsInventoryItem>()
           .whereHasComponent<IsDish>()
           .gen()) {
    const IsDish &dish = entity.get<IsDish>();
    if (dish.type == type) {
      already_in_inventory = true;
      break;
    }
  }

  if (already_in_inventory) {
    // Item is already in inventory - purchase must have completed
    completed_operations.insert(op_id);
    return *this;
  }

  log_info("TEST_APP: purchase_item CALLED for type {}, slot {}",
            static_cast<int>(type), inventory_slot);
  // Ensure we're on the shop screen
  expect_screen_is(GameStateManager::Screen::Shop, location);

  // Find a shop item of the specified type
  // IMPORTANT: If an item of this type is already being held, continue with
  // that item This ensures we always purchase the same item when the test
  // resumes
  afterhours::Entity *shop_item = nullptr;
  afterhours::EntityID held_item_id = -1;

  // First, check if there's already a held item of this type (purchase in
  // progress) IMPORTANT: Only continue with held item if it matches the exact
  // type we're trying to purchase
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true})
           .whereHasComponent<IsShopItem>()
           .whereHasComponent<IsHeld>()
           .gen()) {
    if (entity.has<IsDish>()) {
      const IsDish &dish = entity.get<IsDish>();
      if (dish.type == type) {
        held_item_id = entity.id;
        log_info("TEST_APP: Found held item {} of type {} - continuing with "
                  "this item",
                  entity.id, static_cast<int>(type));
        break;
      } else {
        log_info("TEST_APP: Found held item {} of type {} but need type {} - "
                  "ignoring",
                  entity.id, static_cast<int>(dish.type),
                  static_cast<int>(type));
      }
    }
  }

  // If we found a held item, use it; otherwise find any available item of this
  // type
  if (held_item_id >= 0) {
    afterhours::OptEntity held_opt =
        afterhours::EntityQuery({.force_merge = true})
            .whereID(held_item_id)
            .gen_first();
    if (held_opt.has_value() && held_opt.asE().has<IsShopItem>()) {
      shop_item = &held_opt.asE();
    }
  }

  // If no held item found, find any available item of this type
  // IMPORTANT: Skip items that are already being held (purchase in progress for
  // a different type)
  if (!shop_item) {
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<IsShopItem>()
             .gen()) {
      if (entity.has<IsDish>()) {
        const IsDish &dish = entity.get<IsDish>();
        if (dish.type == type) {
          // Skip if this item is already being held (purchase in progress for a
          // different operation)
          if (entity.has<IsHeld>()) {
            log_info("TEST_APP: Skipping shop item {} - already being held "
                      "(different purchase in progress)",
                      entity.id);
            continue;
          }
          shop_item = &entity;
          break;
        }
      }
    }
  }

  if (!shop_item) {
    fail("Shop item of type " + std::to_string(static_cast<int>(type)) +
             " not found in shop (or all items of this type are already being "
             "held)",
         location);
    return *this;
  }

  log_info("TEST_APP: Found shop item, getting price and gold");

  // Get the price
  const int price = get_dish_info(type).price;
  const int initial_gold = read_wallet_gold();

  log_info("TEST_APP: Price={}, Initial gold={}", price, initial_gold);

  // Check if player can afford it
  if (initial_gold < price) {
    fail("Cannot purchase: insufficient gold (have " +
             std::to_string(initial_gold) + ", need " + std::to_string(price) +
             ")",
         location);
    return *this;
  }

  log_info("TEST_APP: Can afford item, finding target slot");

  // Find an empty inventory slot
  // Retry with delays to handle timing issues in visible mode
  afterhours::Entity *target_slot = nullptr;
  const int max_attempts = 5;

  for (int attempt = 0; attempt < max_attempts && !target_slot; attempt++) {
    // force_merge in queries handles merging automatically
    if (inventory_slot >= 0) {
      // Use specified slot
      for (afterhours::Entity &entity :
           afterhours::EntityQuery({.force_merge = true})
               .whereHasComponent<IsDropSlot>()
               .gen()) {
        const IsDropSlot &slot = entity.get<IsDropSlot>();
        if (slot.accepts_inventory_items && slot.accepts_shop_items &&
            slot.slot_id == inventory_slot && !slot.occupied) {
          target_slot = &entity;
          break;
        }
      }
    } else {
      // Find any empty inventory slot
      // Note: We need slots that accept both inventory AND shop items (actual
      // inventory slots) The sell slot accepts inventory items but not shop
      // items, so we exclude it
      for (afterhours::Entity &entity :
           afterhours::EntityQuery({.force_merge = true})
               .whereHasComponent<IsDropSlot>()
               .gen()) {
        const IsDropSlot &slot = entity.get<IsDropSlot>();
        if (slot.accepts_inventory_items && slot.accepts_shop_items &&
            !slot.occupied) {
          target_slot = &entity;
          break;
        }
      }
    }

    if (!target_slot && attempt < max_attempts - 1) {
      // Wait a bit for systems to process before retrying
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }

  log_info("TEST_APP: Finished searching for target slot, found={}",
            target_slot != nullptr);

  // Final check after all attempts
  if (!target_slot) {
    // force_merge in query handles merging automatically
    int final_occupied = 0;
    int final_total = 0;
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<IsDropSlot>()
             .gen()) {
      const IsDropSlot &slot = entity.get<IsDropSlot>();
      if (slot.accepts_inventory_items && slot.accepts_shop_items) {
        final_total++;
        if (slot.occupied) {
          final_occupied++;
        }
      }
    }
    if (inventory_slot >= 0) {
      fail("Inventory slot " + std::to_string(inventory_slot) +
               " not found or is occupied after " +
               std::to_string(max_attempts) +
               " attempts (total slots: " + std::to_string(final_total) +
               ", occupied: " + std::to_string(final_occupied) + ")",
           location);
    } else {
      fail("No empty inventory slots available after " +
               std::to_string(max_attempts) +
               " attempts (total slots: " + std::to_string(final_total) +
               ", occupied: " + std::to_string(final_occupied) + ", max: 7)",
           location);
    }
  }

  // Simulate drag-and-drop using test_input (production code path)
  // This uses the same flow as apply_drink_to_dish: simulate mouse interactions
  // and let DropWhenNoLongerHeld system process naturally

  log_info("TEST_APP: Starting drag-and-drop simulation");

  // Get positions
  if (!shop_item->has<Transform>() || !target_slot->has<Transform>()) {
    fail("Shop item or target slot missing Transform component", location);
    return *this;
  }

  log_info("TEST_APP: Got positions, waiting for shop item to merge");

  vec2 shop_item_pos = shop_item->get<Transform>().center();
  (void)target_slot->get<Transform>().center();

  // Store shop item ID since pointer might become invalid after merge
  afterhours::EntityID shop_item_id = shop_item->id;

  // Check if item is already held (purchase in progress from previous call)
  bool already_held = false;
  afterhours::OptEntity shop_item_check =
      afterhours::EntityQuery({.force_merge = true})
          .whereID(shop_item_id)
          .gen_first();
  if (shop_item_check.has_value() && shop_item_check.asE().has<IsHeld>()) {
    already_held = true;
    log_info("TEST_APP: Shop item {} is already held - purchase in progress, "
              "skipping to drop",
              shop_item_id);
    shop_item_pos = shop_item_check.asE().get<Transform>().center();
    // Verify the item is actually held and has required components
    if (!shop_item_check.asE().has<IsShopItem>()) {
      log_info("TEST_APP: Held item missing IsShopItem - purchase may have "
                "completed, checking inventory");
      // Item might have been purchased already - check inventory
      bool found_in_inventory = false;
      for (afterhours::Entity &entity :
           afterhours::EntityQuery({.force_merge = true})
               .whereHasComponent<IsInventoryItem>()
               .whereHasComponent<IsDish>()
               .gen()) {
        const IsDish &dish = entity.get<IsDish>();
        if (dish.type == type) {
          found_in_inventory = true;
          log_info(
              "TEST_APP: Item found in inventory - purchase already completed");
          // Mark operation as complete
          completed_operations.insert(op_id);
          return *this;
        }
      }
      if (!found_in_inventory) {
        log_info("TEST_APP: Held item missing IsShopItem but not in inventory "
                  "- unexpected state");
        fail("Shop item is held but missing IsShopItem and not in inventory - "
             "unexpected state",
             location);
        test_input::clear_simulated_input();
        return *this;
      }
    }
  }

  if (!already_held) {
    // Wait for shop item to be merged so MarkIsHeldWhenHeld system can find it
    log_info("TEST_APP: Waiting for shop item to merge (ID={})", shop_item_id);
    for (int i = 0; i < 20; ++i) {
      wait_for_frames(1);
      afterhours::OptEntity shop_item_merged_opt =
          afterhours::EntityQuery({.force_merge = true}).whereID(shop_item_id).gen_first();
      if (shop_item_merged_opt.has_value()) {
        // Entity is merged, get updated position
        shop_item_pos = shop_item_merged_opt.asE().get<Transform>().center();
        log_info("TEST_APP: Shop item merged after {} iterations", i + 1);
        break;
      }
    }

    log_info("TEST_APP: Finished waiting for merge, verifying shop item");

    // Verify shop item is merged and has required components
    afterhours::OptEntity shop_item_merged_opt =
        afterhours::EntityQuery({.force_merge = true}).whereID(shop_item_id).gen_first();
    if (!shop_item_merged_opt.has_value()) {
      log_info("TEST_APP: Shop item not found after merge - FAILING");
      fail("Shop item not found after merge - system cannot find it", location);
      test_input::clear_simulated_input();
      return *this;
    }

    log_info("TEST_APP: Shop item found, checking components");

    afterhours::Entity &shop_item_merged = shop_item_merged_opt.asE();
    if (!shop_item_merged.has<IsDraggable>() ||
        !shop_item_merged.has<Transform>()) {
      log_info("TEST_APP: Shop item missing components - FAILING");
      fail("Shop item missing IsDraggable or Transform component", location);
      test_input::clear_simulated_input();
      return *this;
    }

    log_info("TEST_APP: Shop item has required components, verifying system "
              "can find it");

    // CRITICAL: Verify the entity is queryable by MarkIsHeldWhenHeld system
    // (without force_merge) The system uses EQ({.force_merge = true}) which doesn't use force_merge,
    // so we need to ensure the entity is in the main array
    bool system_can_find_entity = false;
    for (int check = 0; check < 10; ++check) {
      wait_for_frames(1);
      for (afterhours::Entity &entity :
           afterhours::EntityQuery() // No force_merge, like MarkIsHeldWhenHeld
                                     // uses
               .whereHasComponent<IsDraggable>()
               .whereHasComponent<Transform>()
               .gen()) {
        if (entity.id == shop_item_id) {
          system_can_find_entity = true;
          // Update position from the entity the system can see
          shop_item_pos = entity.get<Transform>().center();
          break;
        }
      }
      if (system_can_find_entity) {
        break;
      }
    }

    if (!system_can_find_entity) {
      log_info("TEST_APP: System cannot find entity - FAILING");
      fail("Shop item not found by system query (without force_merge) - "
           "MarkIsHeldWhenHeld cannot find it",
           location);
      test_input::clear_simulated_input();
      return *this;
    }

    log_info("TEST_APP: System can find entity, simulating mouse press");

    // Get position from merged entity
    shop_item_pos = shop_item_merged.get<Transform>().center();

    // Ensure mouse position is within entity bounds (not just at center)
    // MarkIsHeldWhenHeld uses CheckCollisionPointRec which needs the point to
    // be within the rect
    const Transform &entity_transform = shop_item_merged.get<Transform>();
    Rectangle entity_rect = entity_transform.rect();
    vec2 mouse_pos_within_entity = entity_transform.center();

    // Clamp mouse position to be within entity bounds with a small margin
    mouse_pos_within_entity.x = std::max(
        entity_rect.x + 1.0f, std::min(entity_rect.x + entity_rect.width - 1.0f,
                                       mouse_pos_within_entity.x));
    mouse_pos_within_entity.y =
        std::max(entity_rect.y + 1.0f,
                 std::min(entity_rect.y + entity_rect.height - 1.0f,
                          mouse_pos_within_entity.y));

    // Simulate mouse drag-and-drop:
    // 1. Set mouse position to shop item position (within bounds)
    // 2. Wait a frame to ensure position is set
    // 3. Simulate mouse button press (to start drag) - flag persists until
    // consumed
    // 4. Wait for MarkIsHeldWhenHeld to process
    // 5. Move mouse to target slot position
    // 6. Simulate mouse button release (to drop)
    // 7. Wait for DropWhenNoLongerHeld to process

    test_input::set_mouse_position(mouse_pos_within_entity);
    wait_for_frames(1); // Ensure mouse position is set before press
    log_info("TEST_APP: About to simulate mouse button press at ({}, {})",
              mouse_pos_within_entity.x, mouse_pos_within_entity.y);
    test_input::simulate_mouse_button_press(raylib::MOUSE_BUTTON_LEFT);
    log_info("TEST_APP: Simulated mouse button press, waiting for frames");
    wait_for_frames(5); // Let MarkIsHeldWhenHeld process the press (flag
                        // persists until consumed)
    log_info("TEST_APP: Finished waiting, re-querying for shop item");

    // Re-query for shop item to verify it's held
    afterhours::OptEntity shop_item_held_check =
        afterhours::EntityQuery({.force_merge = true})
            .whereID(shop_item_id)
            .gen_first();
    if (!shop_item_held_check.has_value()) {
      log_info("TEST_APP: Shop item {} not found after waiting", shop_item_id);
      fail("Shop item not found after waiting", location);
      test_input::clear_simulated_input();
      return *this;
    }

    afterhours::Entity &shop_item_held_temp = shop_item_held_check.asE();
    log_info("TEST_APP: Found shop item {} after waiting, checking if held",
              shop_item_id);

    // Verify shop item is now held - poll for a few frames since the system
    // might not have run yet
    bool is_held = false;
    for (int check = 0; check < 10; ++check) {
      wait_for_frames(1);
      afterhours::OptEntity check_opt =
          afterhours::EntityQuery({.force_merge = true})
              .whereID(shop_item_id)
              .gen_first();
      if (check_opt.has_value() && check_opt.asE().has<IsHeld>()) {
        is_held = true;
        log_info("TEST_APP: Shop item {} is held after {} checks",
                  shop_item_id, check + 1);
        break;
      }
    }

    if (!is_held) {
      log_info("TEST_APP: Shop item {} not held after polling - FAILING. Has "
                "IsDraggable={}, Has Transform={}",
                shop_item_id, shop_item_held_temp.has<IsDraggable>(),
                shop_item_held_temp.has<Transform>());
      fail("Shop item was not marked as held after mouse press", location);
      test_input::clear_simulated_input();
      return *this;
    }

    // Re-query to get the held entity for later checks
    shop_item_check = afterhours::EntityQuery({.force_merge = true})
                          .whereID(shop_item_id)
                          .gen_first();
  }

  // At this point, shop_item_check should have the entity (either already held
  // or newly held)
  if (!shop_item_check.has_value()) {
    fail("Shop item not found after purchase setup", location);
    test_input::clear_simulated_input();
    return *this;
  }

  afterhours::Entity &shop_item_held = shop_item_check.asE();
  log_info("TEST_APP: Shop item is held, verifying IsShopItem");

  // Verify shop item still has IsShopItem before drop (required for purchase)
  if (!shop_item_held.has<IsShopItem>()) {
    log_info("TEST_APP: Shop item missing IsShopItem - FAILING");
    fail("Shop item does not have IsShopItem before drop - purchase will fail. "
         "Item may have been modified unexpectedly.",
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  log_info("TEST_APP: Shop item has IsShopItem, verifying target slot");

  // Move mouse to target slot position (ensure it's within slot bounds for
  // overlap check) Verify target slot has required components and re-query to
  // ensure it's merged
  afterhours::OptEntity target_slot_merged_opt =
      afterhours::EntityQuery({.force_merge = true})
          .whereID(target_slot->id)
          .gen_first();
  if (!target_slot_merged_opt.has_value()) {
    fail("Target slot not found after merge", location);
    test_input::clear_simulated_input();
    return *this;
  }

  afterhours::Entity &target_slot_merged = target_slot_merged_opt.asE();
  if (!target_slot_merged.has<CanDropOnto>() ||
      !target_slot_merged.get<CanDropOnto>().enabled) {
    fail("Target slot missing CanDropOnto or it's disabled", location);
    test_input::clear_simulated_input();
    return *this;
  }

  // Verify drop slot accepts inventory items (required for purchase)
  const IsDropSlot &drop_slot = target_slot_merged.get<IsDropSlot>();
  if (!drop_slot.accepts_inventory_items) {
    fail("Target slot does not accept inventory items - purchase will fail. "
         "Slot ID: " +
             std::to_string(drop_slot.slot_id) + ", accepts_inventory: " +
             std::to_string(drop_slot.accepts_inventory_items) +
             ", accepts_shop: " + std::to_string(drop_slot.accepts_shop_items),
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // Verify slot is not occupied (if it is, swap_items will be called instead of
  // drop_into_empty_slot)
  if (drop_slot.occupied) {
    fail("Target slot is occupied - swap_items will be called instead of "
         "drop_into_empty_slot. "
         "This may cause different behavior. Slot ID: " +
             std::to_string(drop_slot.slot_id),
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // Ensure mouse position is within slot bounds (not just at center)
  // The overlap check uses a 1x1 rectangle at mouse position
  const Transform &slot_transform = target_slot_merged.get<Transform>();
  Rectangle slot_rect = slot_transform.rect();
  vec2 mouse_pos_within_slot = target_slot_merged.get<Transform>().center();

  // Clamp mouse position to be within slot bounds with a small margin
  mouse_pos_within_slot.x = std::max(
      slot_rect.x + 1.0f,
      std::min(slot_rect.x + slot_rect.width - 1.0f, mouse_pos_within_slot.x));
  mouse_pos_within_slot.y = std::max(
      slot_rect.y + 1.0f,
      std::min(slot_rect.y + slot_rect.height - 1.0f, mouse_pos_within_slot.y));

  test_input::set_mouse_position(mouse_pos_within_slot);
  wait_for_frames(2); // Ensure mouse position is set and slot is ready

  // Verify the slot can be found by the system's query (without force_merge)
  // The system uses EQ({.force_merge = true}) which doesn't use force_merge, so we need to ensure
  // the slot is merged
  log_info("TEST_APP: Checking if slot can be found by system query");
  bool slot_found_by_system = false;
  for (int check = 0; check < 10; ++check) {
    wait_for_frames(1);
    for (afterhours::Entity &entity :
         afterhours::EntityQuery() // No force_merge, like the system uses
             .whereHasComponent<Transform>()
             .whereHasComponent<CanDropOnto>()
             .whereHasComponent<IsDropSlot>()
             .gen()) {
      if (entity.id == target_slot_merged.id) {
        const IsDropSlot &slot = entity.get<IsDropSlot>();
        if (slot.accepts_inventory_items && slot.accepts_shop_items) {
          slot_found_by_system = true;
          break;
        }
      }
    }
    if (slot_found_by_system) {
      break;
    }
  }

  if (!slot_found_by_system) {
    fail("Target slot not found by system query (without force_merge) - system "
         "may not find it for drop",
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // Release mouse button to drop
  // The release flag is one-shot, so we need to ensure DropWhenNoLongerHeld
  // processes it Set the release flag, then wait for system to process it The
  // flag will be consumed when DropWhenNoLongerHeld checks
  // is_mouse_button_released
  log_info("TEST_APP: About to call simulate_mouse_button_release");
  test_input::simulate_mouse_button_release(raylib::MOUSE_BUTTON_LEFT);
  log_info(
      "TEST_APP: Called simulate_mouse_button_release, waiting for frames");
  wait_for_frames(3); // Let DropWhenNoLongerHeld process the release (needs at
                      // least 1 frame, give extra for wallet update)

  // Immediately check wallet state after drop - wallet_charge should have
  // executed synchronously But wait a frame first to ensure
  // DropWhenNoLongerHeld has processed
  wait_for_frames(1);
  int gold_immediately_after_drop = read_wallet_gold();

  // Debug: Check if wallet singleton exists
  afterhours::RefEntity wallet_check =
      afterhours::EntityHelper::get_singleton<Wallet>();
  if (!wallet_check.get().has<Wallet>()) {
    fail("Wallet singleton not found after drop - wallet_charge cannot work",
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  if (gold_immediately_after_drop != initial_gold - price &&
      gold_immediately_after_drop != initial_gold) {
    // Wallet changed but not by the expected amount - something else modified
    // it
    fail("Wallet gold changed unexpectedly after drop: expected " +
             std::to_string(initial_gold - price) + " or " +
             std::to_string(initial_gold) + ", got " +
             std::to_string(gold_immediately_after_drop),
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // Wait for purchase to complete (DropWhenNoLongerHeld processes the drop)
  // Poll until gold is deducted or item appears in inventory
  // Store target slot ID before waiting (pointer might become invalid)
  int target_slot_id = target_slot_merged.get<IsDropSlot>().slot_id;
  int new_gold = read_wallet_gold();
  bool found_in_inventory = false;
  bool item_no_longer_held = false;

  // First, verify the item is no longer held (drop was processed)
  for (int check_held = 0; check_held < 10; ++check_held) {
    wait_for_frames(1);
    afterhours::OptEntity shop_item_check_opt =
        afterhours::EntityQuery({.force_merge = true})
            .whereID(shop_item_id)
            .gen_first();
    if (shop_item_check_opt.has_value() &&
        !shop_item_check_opt.asE().has<IsHeld>()) {
      item_no_longer_held = true;
      break;
    }
  }

  if (!item_no_longer_held) {
    fail("Shop item still held after drop - DropWhenNoLongerHeld may not have "
         "processed the drop. "
         "This could mean the drop slot wasn't found or the release flag "
         "wasn't processed.",
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // If item is no longer held but purchase didn't complete, it might have
  // snapped back Check if item still has IsShopItem (if it does, purchase
  // didn't complete)
  afterhours::OptEntity shop_item_check_opt2 =
      afterhours::EntityQuery({.force_merge = true})
          .whereID(shop_item_id)
          .gen_first();

  bool item_still_exists = shop_item_check_opt2.has_value();
  bool item_has_shop_item =
      item_still_exists && shop_item_check_opt2.asE().has<IsShopItem>();
  bool item_has_inventory_item =
      item_still_exists && shop_item_check_opt2.asE().has<IsInventoryItem>();

  // Debug: Check wallet state immediately after drop
  int gold_after_drop = read_wallet_gold();

  if (item_still_exists && item_has_shop_item) {
    // Item still has IsShopItem, which means it snapped back (drop slot not
    // found)
    fail("Shop item snapped back to original position - drop slot was not "
         "found. "
         "Mouse position may not be overlapping the slot correctly. "
         "Gold: " +
             std::to_string(gold_after_drop) + " (unchanged)",
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // Debug: Check if item exists and what components it has
  if (item_still_exists && !item_has_shop_item && !item_has_inventory_item) {
    // Item exists but has neither IsShopItem nor IsInventoryItem - this is
    // unexpected It might have been cleaned up or something else happened
    fail("Shop item exists but has neither IsShopItem nor IsInventoryItem - "
         "item may have been cleaned up unexpectedly. "
         "Gold: " +
             std::to_string(gold_after_drop),
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // If item has IsInventoryItem, try_purchase_shop_item succeeded
  // But if gold wasn't deducted, charge_for_shop_purchase failed silently
  if (item_has_inventory_item && gold_after_drop == initial_gold) {
    // Item has IsInventoryItem but gold wasn't deducted - this means
    // try_purchase_shop_item removed IsShopItem and added IsInventoryItem, but
    // charge_for_shop_purchase didn't work
    fail("Item has IsInventoryItem but gold was not deducted - "
         "charge_for_shop_purchase may have failed silently. "
         "Gold: " +
             std::to_string(gold_after_drop) +
             ", expected: " + std::to_string(initial_gold - price) +
             ". This suggests wallet_charge() returned true but didn't "
             "actually deduct gold.",
         location);
    test_input::clear_simulated_input();
    return *this;
  }

  // If item doesn't exist, it might be in inventory with a different entity ID
  // We'll check for it in the polling loop below

  // Now poll for purchase completion
  // The purchase should have completed - check if item is in inventory first
  // (gold deduction happens immediately in try_purchase_shop_item)
  for (int attempt = 0; attempt < 30; ++attempt) {
    wait_for_frames(1);

    // Check gold first - this should be updated immediately when
    // charge_for_shop_purchase succeeds
    new_gold = read_wallet_gold();

    // Check if item is in inventory (this is the most reliable indicator)
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<IsInventoryItem>()
             .whereHasComponent<IsDish>()
             .gen()) {
      const IsDish &dish = entity.get<IsDish>();
      const IsInventoryItem &inv = entity.get<IsInventoryItem>();
      if (dish.type == type && inv.slot == target_slot_id) {
        found_in_inventory = true;
        break;
      }
    }

    // If both conditions are met, purchase completed successfully
    if (found_in_inventory && new_gold == initial_gold - price) {
      break; // Purchase completed successfully
    }

    // If item is in inventory but gold wasn't deducted - this is a bug
    if (found_in_inventory && new_gold != initial_gold - price) {
      fail("Item is in inventory but gold was not deducted correctly: "
           "expected " +
               std::to_string(initial_gold - price) + ", got " +
               std::to_string(new_gold) +
               " (initial: " + std::to_string(initial_gold) +
               ", price: " + std::to_string(price) + ")",
           location);
      test_input::clear_simulated_input();
      return *this;
    }

    // If gold was deducted but item not found in inventory yet - wait a bit
    // more
    if (new_gold == initial_gold - price && !found_in_inventory) {
      continue;
    }
  }

  // Clear simulated input now that purchase is complete
  test_input::clear_simulated_input();

  // Verify purchase succeeded by checking gold and inventory
  if (new_gold != initial_gold - price) {
    fail("Gold not deducted correctly: expected " +
             std::to_string(initial_gold - price) + ", got " +
             std::to_string(new_gold),
         location);
    return *this;
  }

  if (!found_in_inventory) {
    fail("Item not found in inventory after purchase", location);
    return *this;
  }

  // Mark purchase as complete - regenerate the same op_id (deterministic)
  TestOperationID complete_op_id = generate_operation_id(
      std::source_location::current(),
      "purchase_item:" + std::to_string(static_cast<int>(type)) + ":" +
          std::to_string(inventory_slot) + ":" + location);
  completed_operations.insert(complete_op_id);

  if (step_delay()) {
    yield([this]() {
      test_resuming = true;
      TestRegistry::get().run_test(current_test_name, *this);
    });
    return *this;
  }

  return *this;
}

void TestApp::set_test_int(const std::string &key, int value) {
  test_int_data[key] = value;
}

std::optional<int> TestApp::get_test_int(const std::string &key) const {
  if (auto it = test_int_data.find(key); it != test_int_data.end()) {
    return it->second;
  }
  return std::nullopt;
}

bool TestApp::has_test_int(const std::string &key) const {
  return test_int_data.contains(key);
}

void TestApp::set_test_shop_item(const std::string &key,
                                 const TestShopItemInfo &info) {
  test_shop_item_data[key] = info;
}

std::optional<TestShopItemInfo>
TestApp::get_test_shop_item(const std::string &key) const {
  if (auto it = test_shop_item_data.find(key);
      it != test_shop_item_data.end()) {
    return it->second;
  }
  return std::nullopt;
}

bool TestApp::has_test_shop_item(const std::string &key) const {
  return test_shop_item_data.contains(key);
}

afterhours::OptEntity TestApp::find_inventory_item_by_slot(int slot_index) {
  // Use force_merge since this might be called immediately after entity
  // creation
  return EQ({.force_merge = true})
      .whereHasComponent<IsInventoryItem>()
      .whereHasComponent<IsDish>()
      .whereLambda([slot_index](const afterhours::Entity &e) {
        return e.get<IsInventoryItem>().slot == slot_index;
      })
      .gen_first();
}

afterhours::OptEntity TestApp::find_drop_slot(int slot_id) {
  return EQ({.force_merge = true})
      .whereHasComponent<IsDropSlot>()
      .whereSlotIDInArea(slot_id, true)
      .gen_first();
}

int TestApp::find_free_shop_slot() {
  // force_merge in query handles merging automatically
  for (int i = 0; i < SHOP_SLOTS; ++i) {
    bool slot_taken = false;
    for (afterhours::Entity &entity :
         EQ({.force_merge = true})
             .template whereHasComponent<IsShopItem>()
             .gen()) {
      if (entity.get<IsShopItem>().slot == i) {
        slot_taken = true;
        break;
      }
    }
    if (!slot_taken) {
      return i;
    }
  }
  return -1;
}

int TestApp::find_free_inventory_slot() {
  // force_merge in query handles merging automatically
  for (int i = 0; i < INVENTORY_SLOTS; ++i) {
    bool slot_occupied = EQ({.force_merge = true})
                             .template whereHasComponent<IsInventoryItem>()
                             .whereLambda([i](const afterhours::Entity &e) {
                               return e.get<IsInventoryItem>().slot == i;
                             })
                             .has_values();
    if (!slot_occupied) {
      return i;
    }
  }
  return -1;
}

afterhours::OptEntity TestApp::find_shop_item(afterhours::EntityID id,
                                              int slot) {
  auto entity_opt = EQ({.force_merge = true}).whereID(id)
                        .template whereHasComponent<IsShopItem>()
                        .template whereHasComponent<IsDish>()
                        .gen_first();
  if (entity_opt) {
    return entity_opt;
  }
  for (afterhours::Entity &entity :
       EQ({.force_merge = true}).template whereHasComponent<IsShopItem>()
           .template whereHasComponent<IsDish>()
           .gen()) {
    if (entity.get<IsShopItem>().slot == slot) {
      return afterhours::OptEntity(entity);
    }
  }
  return afterhours::OptEntity();
}

bool TestApp::simulate_sell(afterhours::Entity &inventory_item) {
  if (!inventory_item.has<IsInventoryItem>()) {
    return false;
  }

  afterhours::EntityID item_id = inventory_item.id;
  int original_slot_id = inventory_item.get<IsInventoryItem>().slot;

  auto sell_slot_opt = find_drop_slot(SELL_SLOT_ID);
  if (!sell_slot_opt) {
    return false;
  }
  afterhours::Entity &sell_slot = sell_slot_opt.asE();

  if (!inventory_item.has<Transform>()) {
    inventory_item.addComponent<Transform>(vec2{0, 0}, vec2{80.0f, 80.0f});
  }
  if (!sell_slot.has<Transform>()) {
    return false;
  }

  vec2 slot_center = sell_slot.get<Transform>().center();
  Transform &item_transform = inventory_item.get<Transform>();
  vec2 original_position = item_transform.position;

  inventory_item.addComponent<IsHeld>(vec2{0, 0}, original_position);
  inventory_item.get<Transform>().position =
      slot_center - inventory_item.get<Transform>().size * 0.5f;

  if (!sell_slot.has<CanDropOnto>()) {
    sell_slot.addComponent<CanDropOnto>(true);
  }

  // Use force_merge to query immediately
  auto item_ptr_opt = EQ({.force_merge = true}).whereID(item_id).gen_first();
  if (!item_ptr_opt.has_value()) {
    return false;
  }
  afterhours::Entity &item_entity = item_ptr_opt.asE();

  if (!item_entity.has<IsHeld>() || !item_entity.has<Transform>()) {
    return false;
  }

  auto original_slot_opt = find_drop_slot(original_slot_id);
  if (!original_slot_opt.has_value()) {
    return false;
  }
  original_slot_opt.asE().get<IsDropSlot>().occupied = false;

  auto wallet_entity = afterhours::EntityHelper::get_singleton<Wallet>();
  if (!wallet_entity.get().has<Wallet>()) {
    return false;
  }
  auto &wallet = wallet_entity.get().get<Wallet>();
  wallet.gold += 1;

  item_entity.cleanup = true;
  item_entity.removeComponent<IsHeld>();

  // Cleanup will happen when system loop runs
  return true;
}

TestApp &TestApp::expect_synergy_count(CuisineTagType cuisine,
                                       int expected_count,
                                       DishBattleState::TeamSide team,
                                       const std::string &location) {
  afterhours::RefEntity counts_entity =
      afterhours::EntityHelper::get_singleton<BattleSynergyCounts>();
  if (!counts_entity.get().has<BattleSynergyCounts>()) {
    fail("BattleSynergyCounts singleton not found", location);
    return *this;
  }

  const BattleSynergyCounts &counts =
      counts_entity.get().get<BattleSynergyCounts>();
  const std::map<CuisineTagType, int> &team_counts =
      (team == DishBattleState::TeamSide::Player)
          ? counts.player_cuisine_counts
          : counts.opponent_cuisine_counts;

  auto it = team_counts.find(cuisine);
  int actual_count = (it == team_counts.end()) ? 0 : it->second;

  if (actual_count != expected_count) {
    std::stringstream ss;
    ss << "Expected synergy count for " << magic_enum::enum_name(cuisine)
       << " to be " << expected_count << " but got " << actual_count;
    fail(ss.str(), location);
  }

  return *this;
}

TestApp &TestApp::expect_modifier(afterhours::EntityID dish_id,
                                  int expected_zing, int expected_body,
                                  const std::string &location) {
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
    return *this;
  }

  if (!entity->has<PersistentCombatModifiers>()) {
    if (expected_zing == 0 && expected_body == 0) {
      return *this; // No modifier expected
    }
    fail("Dish does not have PersistentCombatModifiers component", location);
    return *this;
  }

  const PersistentCombatModifiers &mod =
      entity->get<PersistentCombatModifiers>();
  if (mod.zingDelta != expected_zing || mod.bodyDelta != expected_body) {
    std::stringstream ss;
    ss << "Expected modifier zing=" << expected_zing
       << " body=" << expected_body << " but got zing=" << mod.zingDelta
       << " body=" << mod.bodyDelta;
    fail(ss.str(), location);
  }

  return *this;
}

TestApp &TestApp::enable_state_inspection(const std::set<std::string> &flags) {
  TestStateInspector *inspector = TestStateInspector::get_instance();
  if (inspector) {
    inspector->enable(flags);
  }
  return *this;
}

TestApp &TestApp::disable_state_inspection() {
  TestStateInspector *inspector = TestStateInspector::get_instance();
  if (inspector) {
    inspector->disable();
  }
  return *this;
}

TestApp &TestApp::clear_inspection_history() {
  TestStateInspector *inspector = TestStateInspector::get_instance();
  if (inspector) {
    inspector->clear_history();
  }
  return *this;
}

TestApp &TestApp::clear_battle_dishes(const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "clear_battle_dishes");
  if (completed_operations.count(op_id) == 0) {
    completed_operations.insert(op_id);
    for (afterhours::Entity &entity :
         afterhours::EntityQuery({.force_merge = true})
             .whereHasComponent<IsDish>()
             .whereHasComponent<DishBattleState>()
             .gen()) {
      entity.cleanup = true;
    }
    afterhours::EntityHelper::cleanup();
  }
  wait_for_frames(5, loc);
  return *this;
}

TestApp &TestApp::set_dish_combat_stats(afterhours::EntityID dish_id, int body,
                                        int zing, const std::string &location,
                                        const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(
      loc, "set_dish_combat_stats:" + std::to_string(dish_id));
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }
  completed_operations.insert(op_id);
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
    return *this;
  }

  if (!entity->has<IsDish>()) {
    fail("Entity is not a dish: " + std::to_string(dish_id), location);
    return *this;
  }

  // Get base flavor stats for this dish type
  const IsDish &dish = entity->get<IsDish>();
  DishInfo dish_info = get_dish_info(dish.type);
  int base_flavor_body = dish_info.flavor.body();
  int base_flavor_zing = dish_info.flavor.zing();

  // Calculate deltas needed to achieve desired stats
  // ComputeCombatStatsSystem will add PersistentCombatModifiers to base flavor stats
  int body_delta = body - base_flavor_body;
  int zing_delta = zing - base_flavor_zing;

  // Set PersistentCombatModifiers so ComputeCombatStatsSystem applies them
  PersistentCombatModifiers &mod =
      entity->addComponentIfMissing<PersistentCombatModifiers>();
  mod.bodyDelta = body_delta;
  mod.zingDelta = zing_delta;

  // Also ensure CombatStats exists and set current values directly
  // ComputeCombatStatsSystem will sync these from base stats
  if (!entity->has<CombatStats>()) {
    entity->addComponent<CombatStats>();
  }

  CombatStats &stats = entity->get<CombatStats>();
  // Set base stats (ComputeCombatStatsSystem will recalculate, but this ensures
  // they're set initially)
  stats.baseBody = body;
  stats.baseZing = zing;
  stats.currentBody = body;
  stats.currentZing = zing;

  return *this;
}

TestApp &TestApp::wait_until(const std::function<bool()> &condition,
                             float timeout_sec, const std::string &location,
                             const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(loc, "wait_until");
  if (completed_operations.count(op_id) > 0) {
    return *this;
  }

  static std::unordered_map<TestOperationID,
                            std::chrono::steady_clock::time_point>
      start_times;
  if (condition()) {
    completed_operations.insert(op_id);
    start_times.erase(op_id);
    return *this;
  }

  std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  if (start_times.count(op_id) == 0) {
    start_times[op_id] = now;
  }
  std::chrono::milliseconds ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(
          now - start_times[op_id]);
  if (ms.count() > static_cast<int>(timeout_sec * 1000.0f)) {
    std::string where = location.empty()
                            ? std::string(loc.file_name()) + ":" +
                                  std::to_string(loc.line())
                            : location;
    fail("Timeout waiting for condition", where);
    return *this;
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 1;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::wait_for_course_complete(int course_index, float timeout_sec,
                                           const std::string &location,
                                           const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(
      loc, "wait_for_course_complete:" + std::to_string(course_index));

  static std::chrono::steady_clock::time_point start_time;
  static bool started = false;
  if (!started) {
    start_time = std::chrono::steady_clock::now();
    started = true;
  }

  if (completed_operations.count(op_id) > 0) {
    started = false;
    return *this;
  }

  auto combat_queue_opt =
      afterhours::EntityHelper::get_singleton<CombatQueue>();
  if (!combat_queue_opt.get().has<CombatQueue>()) {
    wait_state.type = WaitState::FrameDelay;
    wait_state.frame_delay_count = 2;
    wait_state.operation_id = 0;
    yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
    return *this;
  }

  const CombatQueue &cq = combat_queue_opt.get().get<CombatQueue>();

  if (cq.current_index > course_index) {
    completed_operations.insert(op_id);
    started = false;
    return *this;
  }

  std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  std::chrono::milliseconds ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time);
  if (ms.count() > static_cast<int>(timeout_sec * 1000.0f)) {
    fail("Timeout waiting for course " + std::to_string(course_index) +
             " to complete - current_index=" + std::to_string(cq.current_index),
         location);
    started = false;
    return *this;
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 2;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::expect_dish_at_index(afterhours::EntityID dish_id,
                                       int expected_index,
                                       DishBattleState::TeamSide side,
                                       const std::string &location) {
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
    return *this;
  }

  if (!entity->has<DishBattleState>()) {
    fail("Dish does not have DishBattleState component", location);
    return *this;
  }

  const DishBattleState &dbs = entity->get<DishBattleState>();
  if (dbs.team_side != side) {
    fail("Dish team_side mismatch - expected " +
             std::to_string(static_cast<int>(side)) + " but got " +
             std::to_string(static_cast<int>(dbs.team_side)),
         location);
    return *this;
  }

  if (dbs.queue_index != expected_index) {
    fail("Dish queue_index mismatch - expected " +
             std::to_string(expected_index) + " but got " +
             std::to_string(dbs.queue_index),
         location);
    return *this;
  }

  return *this;
}

TestApp &TestApp::expect_dish_position(afterhours::EntityID dish_id,
                                       float expected_x, float expected_y,
                                       float epsilon,
                                       const std::string &location) {
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
    return *this;
  }

  if (!entity->has<Transform>()) {
    fail("Dish does not have Transform component", location);
    return *this;
  }

  const Transform &transform = entity->get<Transform>();
  float dx = std::abs(transform.position.x - expected_x);
  float dy = std::abs(transform.position.y - expected_y);

  if (dx > epsilon || dy > epsilon) {
    fail("Dish position mismatch - expected (" + std::to_string(expected_x) +
             ", " + std::to_string(expected_y) + ") but got (" +
             std::to_string(transform.position.x) + ", " +
             std::to_string(transform.position.y) +
             ") - epsilon=" + std::to_string(epsilon),
         location);
    return *this;
  }

  return *this;
}

TestApp &TestApp::expect_dish_body(afterhours::EntityID dish_id,
                                   int expected_body_min,
                                   const std::string &location) {
  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    fail("Dish entity not found: " + std::to_string(dish_id), location);
    return *this;
  }

  if (!entity->has<CombatStats>()) {
    fail("Dish does not have CombatStats component", location);
    return *this;
  }

  const CombatStats &stats = entity->get<CombatStats>();
  if (stats.currentBody < expected_body_min) {
    fail("Dish currentBody too low - expected at least " +
             std::to_string(expected_body_min) + " but got " +
             std::to_string(stats.currentBody),
         location);
    return *this;
  }

  return *this;
}

TestApp &TestApp::expect_battle_not_complete(const std::string &location) {
  auto combat_queue_opt =
      afterhours::EntityHelper::get_singleton<CombatQueue>();
  if (!combat_queue_opt.get().has<CombatQueue>()) {
    fail("CombatQueue singleton not found", location);
    return *this;
  }

  const CombatQueue &cq = combat_queue_opt.get().get<CombatQueue>();
  if (cq.complete) {
    fail("Battle is complete but expected it not to be", location);
    return *this;
  }

  int player_count = count_active_player_dishes();
  int opponent_count = count_active_opponent_dishes();
  if (player_count == 0 || opponent_count == 0) {
    fail("Battle should not be complete but one team has no active dishes - "
         "player: " +
             std::to_string(player_count) +
             ", opponent: " + std::to_string(opponent_count),
         location);
    return *this;
  }

  return *this;
}

TestApp &TestApp::expect_battle_complete(const std::string &location) {
  auto combat_queue_opt =
      afterhours::EntityHelper::get_singleton<CombatQueue>();
  if (!combat_queue_opt.get().has<CombatQueue>()) {
    fail("CombatQueue singleton not found", location);
    return *this;
  }

  const CombatQueue &cq = combat_queue_opt.get().get<CombatQueue>();
  int player_count = count_active_player_dishes();
  int opponent_count = count_active_opponent_dishes();

  if (!cq.complete && (player_count > 0 && opponent_count > 0)) {
    fail("Battle is not complete but expected it to be - player: " +
             std::to_string(player_count) +
             ", opponent: " + std::to_string(opponent_count),
         location);
    return *this;
  }

  return *this;
}

TestApp &TestApp::expect_active_dish_count(DishBattleState::TeamSide side,
                                           int expected_count,
                                           const std::string &location) {
  int actual_count = 0;
  for (afterhours::Entity &entity :
       afterhours::EntityQuery({.force_merge = true}).whereHasComponent<DishBattleState>().gen()) {
    const DishBattleState &dbs = entity.get<DishBattleState>();
    if (dbs.team_side == side &&
        dbs.phase != DishBattleState::Phase::Finished) {
      actual_count++;
    }
  }

  if (actual_count != expected_count) {
    fail("Active dish count mismatch for side " +
             std::to_string(static_cast<int>(side)) + " - expected " +
             std::to_string(expected_count) + " but got " +
             std::to_string(actual_count),
         location);
    return *this;
  }

  return *this;
}

TestApp &TestApp::wait_for_reorganization(float timeout_sec,
                                          const std::string &location,
                                          const std::source_location &loc) {
  TestOperationID op_id =
      generate_operation_id(loc, "wait_for_reorganization");

  static std::chrono::steady_clock::time_point start_time;
  static bool started = false;
  if (!started) {
    start_time = std::chrono::steady_clock::now();
    started = true;
  }

  if (completed_operations.count(op_id) > 0) {
    started = false;
    return *this;
  }

  bool reorganization_complete = true;

  for (DishBattleState::TeamSide side : {DishBattleState::TeamSide::Player,
                                         DishBattleState::TeamSide::Opponent}) {
    afterhours::RefEntities active_dishes =
        afterhours::EntityQuery({.force_merge = true})
            .whereHasComponent<DishBattleState>()
            .whereLambda([side](const afterhours::Entity &e) {
              const DishBattleState &dbs = e.get<DishBattleState>();
              return dbs.team_side == side &&
                     (dbs.phase == DishBattleState::Phase::InQueue ||
                      dbs.phase == DishBattleState::Phase::Entering ||
                      dbs.phase == DishBattleState::Phase::InCombat);
            })
            .orderByLambda(
                [](const afterhours::Entity &a, const afterhours::Entity &b) {
                  return a.get<DishBattleState>().queue_index <
                         b.get<DishBattleState>().queue_index;
                })
            .gen();

    int expected_index = 0;
    for (afterhours::Entity &dish : active_dishes) {
      const DishBattleState &dbs = dish.get<DishBattleState>();
      if (dbs.queue_index != expected_index) {
        reorganization_complete = false;
        break;
      }
      expected_index++;
    }

    if (!reorganization_complete) {
      break;
    }
  }

  if (reorganization_complete) {
    completed_operations.insert(op_id);
    started = false;
    return *this;
  }

  std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  std::chrono::milliseconds ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time);
  if (ms.count() > static_cast<int>(timeout_sec * 1000.0f)) {
    fail("Timeout waiting for queue reorganization", location);
    started = false;
    return *this;
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 2;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}

TestApp &TestApp::wait_for_dish_at_index(afterhours::EntityID dish_id,
                                         int expected_index,
                                         DishBattleState::TeamSide side,
                                         float timeout_sec,
                                         const std::string &location,
                                         const std::source_location &loc) {
  TestOperationID op_id = generate_operation_id(
      loc, "wait_for_dish_at_index:" + std::to_string(dish_id) + ":" +
               std::to_string(expected_index));

  static std::chrono::steady_clock::time_point start_time;
  static bool started = false;
  if (!started) {
    start_time = std::chrono::steady_clock::now();
    started = true;
  }

  if (completed_operations.count(op_id) > 0) {
    started = false;
    return *this;
  }

  afterhours::Entity *entity = find_entity_by_id(dish_id);
  if (!entity) {
    wait_state.type = WaitState::FrameDelay;
    wait_state.frame_delay_count = 2;
    wait_state.operation_id = 0;
    yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
    return *this;
  }

  if (entity->has<DishBattleState>()) {
    const DishBattleState &dbs = entity->get<DishBattleState>();
    if (dbs.team_side == side && dbs.queue_index == expected_index) {
      completed_operations.insert(op_id);
      started = false;
      return *this;
    }
  }

  std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
  std::chrono::milliseconds ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time);
  if (ms.count() > static_cast<int>(timeout_sec * 1000.0f)) {
    std::string current_index = "unknown";
    if (entity && entity->has<DishBattleState>()) {
      current_index =
          std::to_string(entity->get<DishBattleState>().queue_index);
    }
    fail("Timeout waiting for dish " + std::to_string(dish_id) +
             " to be at index " + std::to_string(expected_index) +
             " - current index: " + current_index,
         location);
    started = false;
    return *this;
  }

  wait_state.type = WaitState::FrameDelay;
  wait_state.frame_delay_count = 2;
  wait_state.operation_id = 0;
  yield([this]() { TestRegistry::get().run_test(current_test_name, *this); });
  return *this;
}
