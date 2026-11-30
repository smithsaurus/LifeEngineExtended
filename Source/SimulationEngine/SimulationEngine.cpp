// This is an open source non-commercial project. Dear PVS-Studio, please check it.

// PVS-Studio Static Code Analyzer for C, C++, C#, and Java: http://www.viva64.com

//
// Created by spaceeye on 16.03.2022.
//

#include "SimulationEngine.h"

#include <chrono>

SimulationEngine::SimulationEngine(EngineDataContainer &engine_data_container,
                                   EngineControlParameters &engine_control_parameters,
                                   OrganismBlockParameters &organism_block_parameters,
                                   SimulationParameters &simulation_parameters,
                                   OCCParameters &occp) :
        edc(engine_data_container), ecp(engine_control_parameters), op(organism_block_parameters), sp(simulation_parameters),
        occp(occp) {
    boost::random_device rd;
    gen = lehmer64(rd());
    //TODO only do if enabled?
    init_auto_food_drop(edc.simulation_width, edc.simulation_height);
}

void SimulationEngine::threaded_mainloop() {
    auto point = std::chrono::high_resolution_clock::now();
    while (ecp.engine_working) {
        if (!edc.unlimited_simulation_fps && ecp.calculate_simulation_tick_delta_time) { point = std::chrono::high_resolution_clock::now();}
        if (ecp.stop_engine) {
            ecp.engine_working = false;
            ecp.engine_paused = true;
            ecp.stop_engine = false;
            return;
        }
        if (ecp.engine_pause || ecp.engine_global_pause) { ecp.engine_paused = true; } else { ecp.engine_paused = false;}
        process_user_action_pool();
        // Skipped during internal pauses (resizing, saving, loading) when the UI owns the grid.
        if (!ecp.engine_pause && !ecp.engine_global_pause) { update_silhouette(); }
        if ((!ecp.engine_paused || ecp.engine_pass_tick) && (!ecp.pause_button_pause || ecp.pass_tick)) {
            simulation_tick();
            ecp.engine_paused = false;
            ecp.engine_pass_tick = false;
            ecp.pass_tick = false;
            if (sp.auto_produce_n_food > 0) {random_food_drop();}
            if (edc.record_data) {
                edc.stc.tbuffer.record_recenter_to_imaginary_pos(sp.recenter_to_imaginary_pos);
                edc.stc.tbuffer.record_food_threshold(sp.food_threshold);
                edc.stc.tbuffer.record_transaction();
            }
            if (edc.total_engine_ticks % ecp.update_info_every_n_tick == 0) {info.parse_info(&edc, &ecp);}
            if (ecp.execute_world_events && edc.total_engine_ticks % ecp.update_world_events_every_n_tick == 0) {
                world_events_controller.tick_events(edc.total_engine_ticks, ecp.pause_world_events);
            }
        }
        if (ecp.calculate_simulation_tick_delta_time) { edc.delta_time = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::high_resolution_clock::now() - point).count();}
        if (!edc.unlimited_simulation_fps) {std::this_thread::sleep_for(std::chrono::microseconds(int(edc.simulation_interval * 1000000 - edc.delta_time)));}
    }
}

void SimulationEngine::simulation_tick() {
    edc.engine_ticks_between_updates++;
    edc.total_engine_ticks++;

    ecp.organisms_extinct = edc.stc.num_alive_organisms == 0;

    // Nobody in front of the Kinect: the world is dark and empty on purpose, so don't keep
    // resetting it. Life returns when someone walks in (spawning, or a normal reset).
    if (ecp.organisms_extinct && silhouette_is_active() && silhouette_nobody) { return; }

    if (ecp.organisms_extinct && (sp.pause_on_total_extinction || sp.reset_on_total_extinction)) {
        ecp.engine_paused = true;
        if (sp.reset_on_total_extinction) {
            reset_world();
            edc.auto_reset_counter++;
            if (sp.generate_random_walls_on_reset) {
                clear_walls();
                make_random_walls();
            }
        }
        if (sp.pause_on_total_extinction) {
            ecp.tb_paused = true;
        }
        return;
    }
#ifdef __DEBUG__
    try {
#endif
        SimulationEngineSingleThread::single_threaded_tick(edc, sp, gen);
#ifdef __DEBUG__
    } catch (std::exception & e) {
        std::cout << e.what() << std::endl;
        ecp.stop_engine = true;
    } catch (std::logic_error & e) {
        std::cout << e.what() << std::endl;
        ecp.stop_engine = true;
    } catch (std::runtime_error & e){
        std::cout << e.what() << std::endl;
        ecp.stop_engine = true;
    } catch (...) {
        ecp.stop_engine = true;
    }
#endif
}

void SimulationEngine::process_user_action_pool() {
    ecp.do_not_use_user_actions_engine = true;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (!ecp.do_not_use_user_actions_ui && !edc.ui_user_actions_pool.empty()) {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::swap(edc.ui_user_actions_pool, edc.engine_user_actions_pool);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        ecp.do_not_use_user_actions_engine = false;
    } else { ecp.do_not_use_user_actions_engine = false; return; }

    bool have_sorted = false;

    for (auto & action : edc.engine_user_actions_pool) {
        if (check_if_out_of_bounds(&edc, action.x, action.y)) {continue;}
        switch (action.type) {
            case ActionType::TryAddFood: {
                auto &type = edc.st_grid.get_type(action.x, action.y);
                if (type != BlockTypes::EmptyBlock) { continue; }
                //TODO
                auto & num = edc.st_grid.get_food_num(action.x, action.y);
                if (num + 1 > sp.max_food) { continue; }
                if (edc.record_data) { edc.stc.tbuffer.record_user_food_change(action.x, action.y, 1); }
                num+=1;
            }
                break;
            case ActionType::TryRemoveFood:
                try_remove_food(action.x, action.y);
                break;
            case ActionType::TryAddWall:
                set_wall(action);
                break;
            case ActionType::TryRemoveWall: {
                if (action.x == 0 || action.y == 0 || action.x == edc.simulation_width - 1 || action.y == edc.simulation_height - 1) {continue;}
                auto & type = edc.st_grid.get_type(action.x, action.y);
                if (type != BlockTypes::WallBlock) {continue;}
                type = BlockTypes::EmptyBlock;
                if (edc.record_data) { edc.stc.tbuffer.record_user_wall_change(action.x, action.y, false);}
            }
                break;
            case ActionType::TryAddOrganism: {
                bool continue_flag = false;
                edc.chosen_organism.pre_init();
                edc.chosen_organism.init_values();

                continue_flag = action_check_if_space_for_organism_is_free(action, continue_flag);
                if (continue_flag) { continue; }
                if (!have_sorted) {OrganismsController::precise_sort_high_to_low_dead_organisms_positions(edc); have_sorted = true;}
                action_place_organism(action);
            }
                break;
            case ActionType::TryKillOrganism: {
                try_kill_organism(action.x, action.y);
                have_sorted = false;
            }
                break;
            case ActionType::TrySelectOrganism: {
                auto & type = edc.st_grid.get_type(action.x, action.y);
                if (type == BlockTypes::EmptyBlock || type == BlockTypes::WallBlock) { continue; }
                edc.selected_organism = OrganismsController::get_organism_by_index(edc.st_grid.get_organism_index(action.x, action.y), edc);
                goto endfor;
                }
                break;
            case ActionType::DebugDisplayInfo: {
                auto idx = edc.st_grid.get_organism_index(action.x, action.y);
                auto o = OrganismsController::get_organism_by_index(idx, edc);
                if (o == nullptr) { continue;}
                std::cout << "Food collected: " << o->food_collected << "\n";
                std::cout << "Max age: " << o->max_lifetime << "\n";
                std::cout << "Age: " << o->lifetime << "\n";
                std::cout << "Max size: " << o->anatomy.organism_blocks.size() << "\n";
                std::cout << "Size: " << o->size << "\n";
                std::cout << "Is adult: " << o->is_adult << "\n";
                std::cout << "\n";

                goto endfor;
                }
                break;
        }
    }
    endfor:

    for (auto & action: edc.engine_user_actions_pool) {
        if (action.type == ActionType::TrySelectOrganism && edc.selected_organism != nullptr) {
            edc.chosen_organism.copy_organism(*edc.selected_organism);
            edc.selected_organism = nullptr;
            ecp.update_editor_organism = true;
            break;
        }
    }

    edc.engine_user_actions_pool.clear();
}

void SimulationEngine::action_place_organism(const Action &action, Organism * tmpl) {
    Organism & t = tmpl ? *tmpl : edc.chosen_organism;
    auto * new_organism = OrganismsController::get_new_main_organism(edc);

    auto array_place = new_organism->vector_index;
    new_organism->copy_organism(t);
    new_organism->vector_index = array_place;

    if (array_place > edc.stc.last_alive_position) { edc.stc.last_alive_position = array_place; }

    new_organism->x = action.x;
    new_organism->y = action.y;

    new_organism->pre_init();
    new_organism->init_values();

    new_organism->size = new_organism->anatomy.organism_blocks.size();
    new_organism->is_adult = true;
    new_organism->c = new_organism->anatomy.c;

    for (auto &block: new_organism->get_organism_blocks_view()) {
        int x = block.get_pos(t.rotation).x + new_organism->x;
        int y = block.get_pos(t.rotation).y + new_organism->y;

        edc.st_grid.get_type(x, y)           = block.type;
        edc.st_grid.get_organism_index(x, y) = new_organism->vector_index;
        edc.st_grid.get_rotation(x, y)       = get_global_rotation(block.rotation, t.rotation);
    }

    if (edc.record_data) { edc.stc.tbuffer.record_user_new_organism(*new_organism);}
}

bool SimulationEngine::action_check_if_space_for_organism_is_free(const Action &action, bool continue_flag, Organism * tmpl) {
    Organism & t = tmpl ? *tmpl : edc.chosen_organism;
    for (auto &block: t.anatomy.organism_blocks) {
        const auto pos = block.get_pos(t.rotation);
        const auto x = pos.x + action.x;
        const auto y = pos.y + action.y;

        continue_flag = check_if_out_of_bounds(&edc, x, y);
        if (continue_flag) { break; }

        auto type = edc.st_grid.get_type(x, y);
        auto num = edc.st_grid.get_food_num(x, y);

        if (sp.food_blocks_reproduction) {
            if (type != BlockTypes::EmptyBlock || num > sp.food_threshold) {
                continue_flag = true;
                break;
            }
        } else {
            if (type != BlockTypes::EmptyBlock) {
                continue_flag = true;
                break;
            }
        }
    }
    return continue_flag;
}

void SimulationEngine::clear_walls() {
    for (int x = 1; x < edc.simulation_width - 1; x++) {
        for (int y = 1; y < edc.simulation_height - 1; y++) {
            auto & type = edc.st_grid.get_type(x, y);
            if (type == BlockTypes::WallBlock) {
                type = BlockTypes::EmptyBlock;
                if (edc.record_data) { edc.stc.tbuffer.record_user_wall_change(x, y, false);}
            }
        }
    }
}

void SimulationEngine::set_wall(const Action &action) {
    try_kill_organism(action.x, action.y);
    try_remove_food(action.x, action.y);
    edc.st_grid.get_type(action.x, action.y) = BlockTypes::WallBlock;
    if (edc.record_data) { edc.stc.tbuffer.record_user_wall_change(action.x, action.y, true);}
}

void SimulationEngine::random_food_drop() {
    if (sp.auto_produce_food_every_n_ticks <= 0) {return;}
    if (edc.total_engine_ticks % sp.auto_produce_food_every_n_ticks == 0) {
        for (int i = 0; i < sp.auto_produce_n_food; i++) {
            auto & vec = auto_food_drop_coordinates_shuffled[auto_food_drop_index % auto_food_drop_coordinates_shuffled.size()];
            auto_food_drop_index++;
            edc.ui_user_actions_pool.emplace_back(ActionType::TryAddFood, vec.x, vec.y);
        }
    }
}

void SimulationEngine::try_remove_food(int x, int y) {
    auto & num = edc.st_grid.get_food_num(x, y);
    if (edc.record_data) {edc.stc.tbuffer.record_user_food_change(x, y, -num);}
    num = 0;
}

void SimulationEngine::try_kill_organism(int x, int y) {
    auto & type = edc.st_grid.get_type(x, y);
    if (type == BlockTypes::EmptyBlock || type == BlockTypes::WallBlock) { return; }
    Organism * organism_ptr = OrganismsController::get_organism_by_index(edc.st_grid.get_organism_index(x, y), edc);
    //TODO why this happens.
    if (organism_ptr == nullptr) {;return;}
    for (auto & block: organism_ptr->get_organism_blocks_view()) {
        const auto pos = block.get_pos(organism_ptr->rotation);
        const auto ox = organism_ptr->x + pos.x;
        const auto oy = organism_ptr->y + pos.y;
        const auto fc = block.get_food_cost(*organism_ptr->bp);

        edc.st_grid.get_type(ox, oy) = BlockTypes::EmptyBlock;
        edc.st_grid.add_food_num(ox, oy, fc, sp.max_food);
        if (edc.record_data) {
            edc.stc.tbuffer.record_food_change(ox, oy, fc);
        }
    }
    if (edc.record_data) {edc.stc.tbuffer.record_user_kill_organism(organism_ptr->vector_index);}
    for (int i = 0; i <= edc.stc.last_alive_position; i++) {
        if (&edc.stc.organisms[i] == organism_ptr) {
            edc.stc.organisms[i].kill_organism(edc);
            break;
        }
    }
}

bool SimulationEngine::check_if_out_of_bounds(EngineDataContainer *dc, int x, int y) {
    return (x < 0 ||
            x > dc->simulation_width -1 ||
            y < 0 ||
            y > dc->simulation_height-1);
}

void SimulationEngine::reset_world() {
    partial_clear_world();
    make_walls();

    Vector2<int> start_pos{edc.simulation_width / 2, edc.simulation_height / 2};
    // With a body outline, rebuild its walls and start the new organism somewhere inside it.
    if (silhouette_is_active()) {
        apply_silhouette(true);
        start_pos = random_position_inside_silhouette(3);
    }

    edc.base_organism.x = start_pos.x;
    edc.base_organism.y = start_pos.y;

    edc.chosen_organism.x = start_pos.x;
    edc.chosen_organism.y = start_pos.y;

    Organism * organism = OrganismsController::get_new_main_organism(edc);
    auto array_place = organism->vector_index;

    if (ecp.reset_with_editor_organism) {
        organism->copy_organism(edc.chosen_organism);
    } else {
        organism->copy_organism(edc.base_organism);
    }
    organism->vector_index = array_place;
    edc.stc.last_alive_position = organism->vector_index;

    if (edc.record_data) {
        edc.stc.tbuffer.record_new_organism(*organism);
        edc.stc.tbuffer.record_reset();
        edc.stc.tbuffer.record_transaction();}

    SimulationEngineSingleThread::place_organism(edc, *organism, sp);

    if (ecp.execute_world_events) { stop_world_events(true); start_world_events();}

    ecp.engine_pass_tick = true;
}

void SimulationEngine::partial_clear_world() {
    clear_organisms();

    for (int x = 0; x < edc.simulation_width; x++) {
        for (int y = 0; y < edc.simulation_height; y++) {
            auto & type = edc.st_grid.get_type(x, y);

            if (type == BlockTypes::WallBlock) {
                if (!sp.clear_walls_on_reset) { continue;}
                if (edc.record_data) { edc.stc.tbuffer.record_user_wall_change(x, y, false);}
            }

            type = BlockTypes::EmptyBlock;

            edc.st_grid.get_food_num(x, y) = 0;
        }
    }

    for (auto & block: edc.simple_state_grid) {
        if (!sp.clear_walls_on_reset) {
            if (block.type == BlockTypes::WallBlock) { continue; }
        }
        block.type = BlockTypes::EmptyBlock;
    }
    edc.total_engine_ticks = 0;
}

void SimulationEngine::clear_organisms() {
    edc.stc.organisms = std::vector<Organism>();
    edc.stc.child_organisms = std::vector<Organism>();
    edc.stc.dead_organisms_positions = std::vector<uint32_t>();
    edc.stc.free_child_organisms_positions = std::vector<uint32_t>();

    edc.stc.num_alive_organisms = 0;
    edc.stc.num_dead_organisms  = 0;
    edc.stc.last_alive_position = 0;
    edc.stc.dead_organisms_before_last_alive_position = 0;
}

void SimulationEngine::make_walls() {
    for (int x = 0; x < edc.simulation_width; x++) {
        edc.st_grid.get_type(x, 0) = BlockTypes::WallBlock;
        edc.st_grid.get_type(x, edc.simulation_height - 1) = BlockTypes::WallBlock;

        if (edc.record_data) {
            edc.stc.tbuffer.record_user_wall_change(x, 0, true);
            edc.stc.tbuffer.record_user_wall_change(x, edc.simulation_height - 1, true);}
    }

    for (int y = 0; y < edc.simulation_height; y++) {
        edc.st_grid.get_type(0, y) = BlockTypes::WallBlock;
        edc.st_grid.get_type(edc.simulation_width - 1, y) = BlockTypes::WallBlock;

        if (edc.record_data) {
            edc.stc.tbuffer.record_user_wall_change(0, y, true);
            edc.stc.tbuffer.record_user_wall_change(edc.simulation_width - 1, y, true);}
    }
}

void SimulationEngine::make_random_walls() {
    perlin.reseed(gen());

    for (int x = 0; x < edc.simulation_width; x++) {
        for (int y = 0; y < edc.simulation_height; y++) {
            auto noise = perlin.octave2D_01((x * sp.perlin_x_modifier), (y * sp.perlin_y_modifier), sp.perlin_octaves, sp.perlin_persistence);

            if (noise >= sp.perlin_lower_bound && noise <= sp.perlin_upper_bound) {
                set_wall(Action{ActionType::TryAddWall, x, y});
            }
        }
    }
}

void SimulationEngine::reinit_organisms() {
    pause();

    for (auto & organism: edc.stc.organisms) {
        if (!organism.is_dead) {
            organism.init_values();
        }
    }

    unpause();
}

void SimulationEngine::init_auto_food_drop(int width, int height) {
    auto_food_drop_coordinates_shuffled.reserve((width-2)*(height-2));
    for (int x = 1; x < width-1; x++) {
        for (int y = 1; y < height-1; y++) {
            auto_food_drop_coordinates_shuffled.emplace_back(Vector2<int>{x, y});
        }
    }

    std::shuffle(auto_food_drop_coordinates_shuffled.begin(), auto_food_drop_coordinates_shuffled.end(), gen);
}

bool SimulationEngine::wait_for_engine_to_pause() {
    while (!ecp.engine_paused) {}
    std::atomic_thread_fence(std::memory_order_release);
    do_not_unpause = false;
    return ecp.engine_paused;
}

void SimulationEngine::pause() {
    do_not_unpause = true;
    std::atomic_thread_fence(std::memory_order_release);
    ecp.engine_pause = true;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    wait_for_engine_to_pause();
}

void SimulationEngine::unpause() {
    if (do_not_unpause) { return;}
    std::atomic_thread_fence(std::memory_order_seq_cst);
    ecp.engine_pause = false;
}

void SimulationEngine::parse_full_simulation_grid() {
    for (int x = 0; x < edc.simulation_width; x++) {
        for (int y = 0; y < edc.simulation_height; y++) {
            auto type = edc.st_grid.get_type(x, y);
            auto & simple_block = edc.simple_state_grid[x + y * edc.simulation_width];
            simple_block.type = type;
            simple_block.rotation = edc.st_grid.get_rotation(x, y);

            if (type == BlockTypes::EmptyBlock && edc.st_grid.get_food_num(x, y) >= sp.food_threshold) {
                simple_block.type = BlockTypes::FoodBlock;}
        }
    }
}

void SimulationEngine::update_info() {
    info.parse_info(&edc, &ecp);
}

const OrganismInfoContainer & SimulationEngine::get_info() {
    return info.get_info();
}

void SimulationEngine::reset_world_events(std::vector<WorldEventNodes::BaseEventNode *> start_nodes,
                                          std::vector<char> repeating_branch,
                                          std::vector<WorldEventNodes::BaseEventNode *> node_storage) {
    stop_world_events_no_setting_reset();
    world_events_controller.reset_events(std::move(start_nodes), std::move(repeating_branch), std::move(node_storage));
    unpause();
}

void SimulationEngine::start_world_events() {
    pause();
    sp_copy = SimulationParameters{sp};
    ecp.execute_world_events = true;
    ecp.pause_world_events = false;
    unpause();
}

void SimulationEngine::resume_world_events() {
    ecp.pause_world_events = true;
}

void SimulationEngine::pause_world_events() {
    ecp.pause_world_events = false;
}

void SimulationEngine::stop_world_events(bool no_resume) {
    if (!ecp.execute_world_events) { return;}
    pause();
    sp = SimulationParameters{sp_copy};
    ecp.execute_world_events = false;
    ecp.pause_world_events = false;
    world_events_controller.reset();
    if (!no_resume) {unpause();}
}

void SimulationEngine::stop_world_events_no_setting_reset() {
    pause();
    ecp.execute_world_events = false;
    ecp.pause_world_events = false;
    world_events_controller.reset();
    unpause();
}

void SimulationEngine::set_seed(uint64_t new_seed) {
    gen.set_seed(new_seed);
}
// ---------------------------------------------------------------------------------------------
// Body outline (Kinect)

bool SimulationEngine::silhouette_is_active() const {
    return silhouette_feed && silhouette_feed->enabled && !silhouette_mask.empty();
}

void SimulationEngine::update_silhouette() {
    if (!silhouette_feed) { return; }

    const size_t world_size = size_t(edc.simulation_width) * edc.simulation_height;
    bool world_resized = silhouette_walls.size() != world_size;
    if (world_resized) { silhouette_walls.assign(world_size, 0); }

    if (!silhouette_feed->enabled) {
        if (!silhouette_mask.empty()) {
            remove_silhouette_walls();
            silhouette_mask.clear();
            silhouette_nobody = false;
            silhouette_absent_since_ms = 0;
            std::fill(silhouette_new_cells.begin(), silhouette_new_cells.end(), 0);
            silhouette_new_count = 0;
        }
        return;
    }

    // How long the outline is kept after everyone leaves, so a moment of lost tracking
    // doesn't wipe the world. After that the world goes dark until someone walks in.
    constexpr int64_t ABSENT_GRACE_MS = 1500;

    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();

    std::vector<uint8_t> mask;
    int w = 0, h = 0;
    bool changed = world_resized;
    // The very first outline (just switched on) or a resized world is applied without delay.
    bool immediate = world_resized;
    // Changing Fit / Fill / Stretch moves the whole outline: rebuild the walls right away.
    if (silhouette_fit_mode != silhouette_feed->fit_mode) {
        silhouette_fit_mode = silhouette_feed->fit_mode;
        changed = true;
        immediate = true;
    }
    if (silhouette_feed->read_if_newer(silhouette_version, mask, w, h) && w > 0 && h > 0) {
        // Nobody in view (or only a few stray pixels)?
        size_t inside = std::count(mask.begin(), mask.end(), 1);
        bool nobody = inside < mask.size() / 200;

        bool accept = true;
        if (nobody) {
            if (silhouette_absent_since_ms == 0) { silhouette_absent_since_ms = now; }
            // Keep the last outline during the grace period (unless there is none yet).
            accept = silhouette_mask.empty() || now - silhouette_absent_since_ms >= ABSENT_GRACE_MS;
            // Clear stray pixels completely, so no fragments are left behind.
            if (accept) { std::fill(mask.begin(), mask.end(), 0); }
        } else {
            silhouette_absent_since_ms = 0;
        }

        if (accept) {
            if (silhouette_mask.empty()) { immediate = true; }
            silhouette_mask.swap(mask);
            silhouette_mask_w = w;
            silhouette_mask_h = h;
            silhouette_nobody = nobody;
            changed = true;
        }
    }
    if (silhouette_mask.empty()) { return; }

    // Cells waiting out their edge delay need re-checking even when the outline is unchanged.
    // Limited to ~60 times a second.
    bool pending_due = silhouette_pending > 0 && now - silhouette_last_apply_ms >= 16;

    if (changed || pending_due) { apply_silhouette(immediate); }
}

// Maps a world cell to the outline mask, centred, using the Fit / Fill / Stretch setting.
// Cells outside the mapped area count as outside the outline.
bool SimulationEngine::silhouette_inside(int x, int y) const {
    float scale_x = float(edc.simulation_width)  / silhouette_mask_w;
    float scale_y = float(edc.simulation_height) / silhouette_mask_h;
    if (silhouette_fit_mode == SilhouetteFeed::Fit) {
        scale_x = scale_y = std::min(scale_x, scale_y);    // whole image fits, strips left over
    } else if (silhouette_fit_mode != SilhouetteFeed::Stretch) {
        scale_x = scale_y = std::max(scale_x, scale_y);    // Fill: covers the world, edges cropped
    }
    const float off_x = (edc.simulation_width  - silhouette_mask_w * scale_x) / 2;
    const float off_y = (edc.simulation_height - silhouette_mask_h * scale_y) / 2;

    const int mx = int((x + 0.5f - off_x) / scale_x);
    const int my = int((y + 0.5f - off_y) / scale_y);
    if (mx < 0 || my < 0 || mx >= silhouette_mask_w || my >= silhouette_mask_h) { return false; }
    return silhouette_mask[mx + my * silhouette_mask_w];
}

void SimulationEngine::apply_silhouette(bool immediate) {
    const int W = edc.simulation_width;
    const int H = edc.simulation_height;
    const size_t world_size = size_t(W) * H;
    if (silhouette_walls.size() != world_size) { silhouette_walls.assign(world_size, 0); }
    if (silhouette_new_cells.size() != world_size) {
        silhouette_new_cells.assign(world_size, 0);
        silhouette_new_count = 0;
    }
    if (silhouette_outside_since.size() != world_size) { silhouette_outside_since.assign(world_size, 0); }

    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    const int64_t delay = immediate ? 0 : silhouette_feed->edge_delay_ms.load();
    silhouette_last_apply_ms = now;
    silhouette_pending = 0;

    // The outer border (x/y == 0 or max) always stays a wall.
    for (int y = 1; y < H - 1; y++) {
        for (int x = 1; x < W - 1; x++) {
            const int i = x + y * W;
            auto & flag = silhouette_walls[i];
            auto & is_new = silhouette_new_cells[i];
            auto & since = silhouette_outside_since[i];
            auto & type = edc.st_grid.get_type(x, y);

            if (!silhouette_inside(x, y)) {
                // Area that wobbles back out doesn't count as new.
                if (is_new) { is_new = 0; silhouette_new_count--; }

                if (type == BlockTypes::WallBlock) { since = 0; continue; }

                // Edge delay: only turn into wall after staying outside long enough.
                if (since == 0) { since = now; }
                if (now - since < delay) { silhouette_pending++; continue; }
                since = 0;

                // Move any organism out of the way first; if it can't move, set_wall kills it.
                if (type != BlockTypes::EmptyBlock) { push_organism_out_of(x, y); }
                set_wall(Action{ActionType::TryAddWall, x, y});
                flag = 1;
            } else {
                since = 0;
                if (flag) {
                    if (type == BlockTypes::WallBlock) {
                        type = BlockTypes::EmptyBlock;
                        if (edc.record_data) { edc.stc.tbuffer.record_user_wall_change(x, y, false); }
                    }
                    flag = 0;
                    if (!is_new) { is_new = 1; silhouette_new_count++; }
                }
            }
        }
    }

    spawn_in_new_silhouette_area();
}

// Same collision rules as normal movement, plus every block must land inside the outline.
bool SimulationEngine::organism_fits_inside_silhouette(Organism & organism, int new_x, int new_y) {
    for (auto & block: organism.get_organism_blocks_view()) {
        auto pos = block.get_pos(organism.rotation);
        const int x = new_x + pos.x;
        const int y = new_y + pos.y;
        if (x < 1 || y < 1 || x >= edc.simulation_width - 1 || y >= edc.simulation_height - 1) { return false; }
        if (!silhouette_inside(x, y)) { return false; }

        auto type = edc.st_grid.get_type(x, y);
        if (type != BlockTypes::EmptyBlock && edc.st_grid.get_organism_index(x, y) != organism.vector_index) { return false; }
        if (sp.food_blocks_movement && type == BlockTypes::EmptyBlock
            && edc.st_grid.get_food_num(x, y) >= sp.food_threshold) { return false; }
    }
    return true;
}

// Like normal movement, but any distance.
void SimulationEngine::move_organism_to(Organism & organism, int new_x, int new_y) {
    for (auto & block: organism.get_organism_blocks_view()) {
        auto pos = block.get_pos(organism.rotation);
        edc.st_grid.get_type(organism.x + pos.x, organism.y + pos.y) = BlockTypes::EmptyBlock;
        edc.st_grid.get_organism_index(organism.x + pos.x, organism.y + pos.y) = -1;
    }
    for (auto & block: organism.get_organism_blocks_view()) {
        auto pos = block.get_pos(organism.rotation);
        edc.st_grid.get_type(new_x + pos.x, new_y + pos.y) = block.type;
        edc.st_grid.get_rotation(new_x + pos.x, new_y + pos.y) = get_global_rotation(block.rotation, organism.rotation);
        edc.st_grid.get_organism_index(new_x + pos.x, new_y + pos.y) = organism.vector_index;
        if (sp.organisms_destroy_food) { edc.st_grid.get_food_num(new_x + pos.x, new_y + pos.y) = 0; }
    }

    // Keep the smooth-movement position in step, or it would snap the organism back.
    if (organism.cdata.initialized) {
        organism.cdata.p_x += float(new_x - organism.x);
        organism.cdata.p_y += float(new_y - organism.y);
    }
    organism.x = new_x;
    organism.y = new_y;
}

// Pushes the organism occupying (x, y) to the nearest spot within the push distance where it
// fits completely inside the outline. If there is none, optionally relocates it to a random
// free spot in the body. Returns false if it couldn't be moved (it will then die).
bool SimulationEngine::push_organism_out_of(int x, int y) {
    auto * organism = OrganismsController::get_organism_by_index(edc.st_grid.get_organism_index(x, y), edc);
    if (organism == nullptr || organism->is_dead) { return false; }

    const int distance = std::clamp(silhouette_feed->push_distance.load(), 0, 50);
    if (distance != silhouette_push_offsets_distance) {
        silhouette_push_offsets.clear();
        for (int dy = -distance; dy <= distance; dy++) {
            for (int dx = -distance; dx <= distance; dx++) {
                if ((dx || dy) && dx * dx + dy * dy <= distance * distance) { silhouette_push_offsets.emplace_back(dx, dy); }
            }
        }
        std::stable_sort(silhouette_push_offsets.begin(), silhouette_push_offsets.end(), [](auto & a, auto & b) {
            return a.x * a.x + a.y * a.y < b.x * b.x + b.y * b.y;
        });
        silhouette_push_offsets_distance = distance;
    }

    for (auto & offset: silhouette_push_offsets) {
        const int nx = organism->x + offset.x;
        const int ny = organism->y + offset.y;
        if (organism_fits_inside_silhouette(*organism, nx, ny)) {
            move_organism_to(*organism, nx, ny);
            return true;
        }
    }

    if (silhouette_feed->relocate_when_stuck) {
        const int W = edc.simulation_width;
        const int H = edc.simulation_height;
        for (int attempt = 0; attempt < 500; attempt++) {
            const int nx = 1 + int(gen() % uint64_t(W - 2));
            const int ny = 1 + int(gen() % uint64_t(H - 2));
            if (organism_fits_inside_silhouette(*organism, nx, ny)) {
                move_organism_to(*organism, nx, ny);
                return true;
            }
        }
    }
    return false;
}

// When enough body area has newly appeared (e.g. a new person walked in), fill it with
// creatures (the same organism a world reset uses), spread across the new area.
void SimulationEngine::spawn_in_new_silhouette_area() {
    if (!silhouette_feed || !silhouette_feed->spawn_in_new_area) { return; }

    const int W = edc.simulation_width;
    const int H = edc.simulation_height;
    const int interior = (W - 2) * (H - 2);
    const int threshold = std::max(1, interior * silhouette_feed->spawn_threshold_percent / 100);
    if (silhouette_new_count < threshold) { return; }

    std::vector<int> candidates;
    candidates.reserve(silhouette_new_count);
    for (int i = 0; i < W * H; i++) { if (silhouette_new_cells[i]) { candidates.push_back(i); } }

    const int per_creature = std::max(1, silhouette_feed->spawn_cells_per_creature.load());
    const int to_spawn = std::clamp(int(candidates.size()) / per_creature, 1, 500);

    // Same organism a world reset uses (the editor's only if "reset with editor organism" is on).
    Organism * tmpl = ecp.reset_with_editor_organism ? &edc.chosen_organism : &edc.base_organism;
    if (tmpl == &edc.chosen_organism) {
        edc.chosen_organism.pre_init();
        edc.chosen_organism.init_values();
    }
    OrganismsController::precise_sort_high_to_low_dead_organisms_positions(edc);

    // Random picks from the new area; skip spots where the organism doesn't fit.
    int spawned = 0;
    for (int attempt = 0; attempt < to_spawn * 10 && spawned < to_spawn && !candidates.empty(); attempt++) {
        size_t pick = gen() % candidates.size();
        int cell = candidates[pick];
        candidates[pick] = candidates.back();
        candidates.pop_back();

        Action action{ActionType::TryAddOrganism, cell % W, cell / W};
        if (action_check_if_space_for_organism_is_free(action, false, tmpl)) { continue; }
        action_place_organism(action, tmpl);
        spawned++;
    }

    std::fill(silhouette_new_cells.begin(), silhouette_new_cells.end(), 0);
    silhouette_new_count = 0;
}

void SimulationEngine::remove_silhouette_walls() {
    const int W = edc.simulation_width;
    const int H = edc.simulation_height;
    if (silhouette_walls.size() != size_t(W) * H) { silhouette_walls.assign(size_t(W) * H, 0); return; }

    for (int y = 1; y < H - 1; y++) {
        for (int x = 1; x < W - 1; x++) {
            auto & flag = silhouette_walls[x + y * W];
            if (!flag) { continue; }
            auto & type = edc.st_grid.get_type(x, y);
            if (type == BlockTypes::WallBlock) {
                type = BlockTypes::EmptyBlock;
                if (edc.record_data) { edc.stc.tbuffer.record_user_wall_change(x, y, false); }
            }
            flag = 0;
        }
    }
}

// A random cell inside the outline whose surrounding square (of `margin` cells) is empty,
// so a new organism fits. Falls back to the centre of the world.
Vector2<int> SimulationEngine::random_position_inside_silhouette(int margin) {
    const int W = edc.simulation_width;
    const int H = edc.simulation_height;
    if (W <= 2 * margin + 2 || H <= 2 * margin + 2) { return {W / 2, H / 2}; }

    for (int attempt = 0; attempt < 2000; attempt++) {
        int x = margin + 1 + int(gen() % uint64_t(W - 2 * margin - 2));
        int y = margin + 1 + int(gen() % uint64_t(H - 2 * margin - 2));

        bool fits = true;
        for (int dy = -margin; dy <= margin && fits; dy++) {
            for (int dx = -margin; dx <= margin && fits; dx++) {
                fits = edc.st_grid.get_type(x + dx, y + dy) == BlockTypes::EmptyBlock
                       && silhouette_inside(x + dx, y + dy);
            }
        }
        if (fits) { return {x, y}; }
    }
    return {W / 2, H / 2};
}
