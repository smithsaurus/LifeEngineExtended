// This is an open source non-commercial project. Dear PVS-Studio, please check it.

// PVS-Studio Static Code Analyzer for C, C++, C#, and Java: http://www.viva64.com

//
// Created by spaceeye on 16.03.2022.
//

#include "MainWindow.h"

#include <QDir>
#include <QGroupBox>
#include <QScrollArea>

MainWindow::MainWindow(QWidget *parent):
        QWidget(parent){
    ui.setupUi(this);
    setup_fullscreen_display_controls();
    setup_installation_tab();
    setup_silhouette_controls();
    setup_sound_controls();
    engine.set_silhouette_feed(&silhouette_feed);

    ui.simulation_graphicsView->show();
    //If not false, the graphics view allows scrolling of an image after window resizing and only this helps.
    //Disabling graphics view doesn't change anything anyway.
    ui.simulation_graphicsView->setEnabled(false);

    //https://stackoverflow.com/questions/32714105/mousemoveevent-is-not-called
    QCoreApplication::instance()->installEventFilter(this);

    edc.simulation_width = 400;
    edc.simulation_height = 200;

    edc.st_grid.resize(edc.simulation_width, edc.simulation_height);
    edc.simple_state_grid.resize(edc.simulation_width * edc.simulation_height, BaseGridBlock{});

    update_simulation_size_label();

    engine.make_walls();

    #ifndef __NO_RECORDER__
    rc.set_engine(&engine);
    #endif

    //In mingw compiler std::random_device is deterministic?
    //https://stackoverflow.com/questions/18880654/why-do-i-get-the-same-sequence-for-every-run-with-stdrandom-device-with-mingw

    cc = ColorContainer{};
    sp = SimulationParameters{};
//    sp.growth_of_organisms = false;

    cuda_is_available_var = cuda_is_available();

#ifndef __NO_RECORDER__
    rc.init_gui();
#endif

    auto anatomy = Anatomy();

    auto brain = Brain(BrainTypes::RandomActions);

    auto occ = OrganismConstructionCode();
    occ.set_code(std::vector<OCCInstruction>{OCCInstruction::SetBlockMouth,
                                             OCCInstruction::ShiftUpLeft, OCCInstruction::SetBlockProducer,
                                             OCCInstruction::ShiftDownRight, OCCInstruction::SetBlockProducer});

    if (sp.use_occ) {
        anatomy = Anatomy(occ.compile_code(edc.stc.occl, sp.growth_of_organisms));
    } else {
        anatomy.set_block(BlockTypes::MouthBlock, Rotation::UP, 0, 0);
        anatomy.set_block(BlockTypes::ProducerBlock, Rotation::UP, -1, -1);
        anatomy.set_block(BlockTypes::ProducerBlock, Rotation::UP, 1, 1);
    }

    ee.occ_mode(sp.use_occ);

    edc.base_organism = Organism(edc.simulation_width / 2, edc.simulation_height / 2,
                                 Rotation::UP, anatomy, brain, occ, &sp, &bp, &occp,
                                 &edc.stc.occl, 1, 0.05, 0.1, false);
    edc.chosen_organism = Organism(edc.simulation_width / 2, edc.simulation_height / 2,
                                   Rotation::UP, Anatomy(anatomy), Brain(), OrganismConstructionCode(occ), &sp, &bp,
                                   &occp, &edc.stc.occl, 1, 0.05, 0.1, false);

    edc.base_organism.last_decision_observation = DecisionObservation{};
    edc.chosen_organism.last_decision_observation = DecisionObservation{};

    auto * organism = OrganismsController::get_new_main_organism(edc);
    auto array_place = organism->vector_index;
    organism->copy_organism(edc.base_organism);
    organism->vector_index = array_place;

    SimulationEngineSingleThread::place_organism(edc, *organism, sp);

    resize_image(image_width, image_height);
    reset_scale_view();

    //Will execute on first QT show event
    QTimer::singleShot(0, [&]{
        engine_thread = std::thread{&SimulationEngine::threaded_mainloop, std::ref(engine)};
        engine_thread.detach();

        create_image_creation_thread();

        fps_timer = clock_now();

        scene.addItem(&pixmap_item);
        ui.simulation_graphicsView->setScene(&scene);

        timer->start();

        reset_scale_view();
        get_current_font_size();
        initialize_gui();
        #if defined(__WIN32)
        ShowWindow(GetConsoleWindow(), SW_HIDE);
        #endif

        load_state();

        le_update_info_every_n_milliseconds_slot();
    });

    timer = new QTimer(parent);
    //Will execute as fast as possible
    connect(timer, &QTimer::timeout, [&]{mainloop_tick();});

    set_image_creator_interval(30);
    set_simulation_interval(30);

    cb_show_extended_statistics_slot(false);

    auto executable_path = QCoreApplication::applicationDirPath().toStdString();
    if (!std::filesystem::exists(executable_path + "/temp")) {
        std::filesystem::create_directory(executable_path + "/temp");
    }

    if (!std::filesystem::exists(executable_path + "/videos")) {
        std::filesystem::create_directory(executable_path + "/videos");
    }

    if (!std::filesystem::exists(executable_path + "/textures")) {
        std::filesystem::create_directory(executable_path + "/textures");
    }

    load_textures_from_disk();

    //TODO
    ui.tb_open_benchmarks->setEnabled(false);
    ui.tb_open_benchmarks->hide();
    ui.cb_benchmarks_always_on_top->hide();
    //biome buttons
    ui.pushButton->hide();
    ui.checkBox->hide();
}

void MainWindow::mainloop_tick() {
    ui_tick();
    statistics_tick();
}

void MainWindow::statistics_tick() {
    auto info_update = std::chrono::duration_cast<std::chrono::microseconds>(clock_now() - fps_timer).count();

    if (synchronise_info_update_with_window_update || info_update >= update_info_every_n_milliseconds * 1000) {
        uint32_t simulation_frames = edc.engine_ticks_between_updates;
        edc.engine_ticks_between_updates = 0;

        if (info_update == 0) {info_update = 1;}

        auto scale = (info_update/1000000.);

        last_fps = last_fps * 0.5 + (image_frames / scale) * 0.5;
        last_sps = last_sps * 0.5 + (simulation_frames / scale) * 0.5;
        last_ups = last_ups * 0.5 + (window_frames / scale) * 0.5;

        image_frames = 0;

        update_fps_labels(last_fps, last_sps, last_ups);
        window_frames = 0;
        fps_timer = clock_now();

        engine.update_info();
        auto info = engine.get_info();

        update_statistics_info(info);
    }
}

void MainWindow::ui_tick() {
#ifdef __DEBUG__
    if (!ecp.engine_working && !engine_error) {
        display_message("Simulation Engine has stopped unexpectedly.");
        engine_error = true;
    }
#endif
    if (ecp.update_editor_organism) { ee.load_chosen_organism(); ecp.update_editor_organism = false;}

    if (resize_simulation_grid_flag) { resize_simulation_grid(); resize_simulation_grid_flag=false;}
    if (ecp.tb_paused) {ui.tb_pause->setChecked(true);}

    if (left_mouse_button_pressed  && change_main_simulation_grid) {change_main_grid_left_click();}
    if (right_mouse_button_pressed && change_main_simulation_grid) {change_main_grid_right_click();}

    if (left_mouse_button_pressed  && change_editing_grid) {change_editing_grid_left_click();}
    if (right_mouse_button_pressed && change_editing_grid) {change_editing_grid_right_click();}

    if (ecp.execute_world_events && (!ecp.tb_paused && !ecp.pause_world_events) || ecp.update_world_events_ui_once) {update_world_event_values_ui(); ecp.update_world_events_ui_once = false;}

    if (update_textures) {load_textures_from_disk(); update_textures = false;}

    bs.update_();

#ifndef __NO_RECORDER__
    rc.update_label();
#endif

    window_frames++;

    load_grid_image();
}

//loads constructed image of simulation from image creation thread with minimal main thread blocking
void MainWindow::load_grid_image() {
    if (pause_grid_parsing && really_stop_render) { return;}
    if (do_not_parse_image_data_ct) { return;}
    do_not_parse_image_data_mt.store(true);
    // Keep the scene exactly the size of the image; otherwise it stays at its largest
    // size ever (e.g. after fullscreen) and the image is drawn off-centre.
    if (scene.sceneRect() != QRectF(0, 0, image_width, image_height)) {
        scene.setSceneRect(0, 0, image_width, image_height);
    }
    QImage frame = QImage(image_vectors[ready_buffer].data(), image_width, image_height, QImage::Format_RGB32).copy();
    if (shader_display && shader_display->isVisible()) {
        // Tell the rim glow which colours mean "outside the body".
        auto & wall = textures.textures[static_cast<int>(BlockTypes::WallBlock)].texture;
        if (!wall.empty()) { effects_settings.outside_a = QColor(wall[0].r, wall[0].g, wall[0].b); }
        auto & bg = cc.simulation_background_color;
        effects_settings.outside_b = QColor(bg.r, bg.g, bg.b);
        shader_display->set_frame(frame);
    } else {
        pixmap_item.setPixmap(QPixmap::fromImage(frame));
    }
    have_read_buffer = true;
    do_not_parse_image_data_mt.store(false);
}

void MainWindow::update_fps_labels(int fps, int tps, int ups) {
    ui.lb_fps->setText(QString::fromStdString("fps: " + std::to_string(fps)));
    ui.lb_sps->setText(QString::fromStdString("tps: " + std::to_string(tps)));
    ui.lb_ups->setText(QString::fromStdString("ups: " + std::to_string(ups)));
}

void MainWindow::resize_image(int image_width, int image_height) {
    if (image_vectors[0].size() == 4 * image_width * image_height) {return;}
    image_vectors[0].resize(4 * image_width * image_height, 255);
    image_vectors[1].resize(4 * image_width * image_height, 255);
}

void MainWindow::move_center(int delta_x, int delta_y) {
    if (change_main_simulation_grid) {
        center_x -= delta_x * scaling_zoom;
        center_y -= delta_y * scaling_zoom;
    } else {
        ee.move_center(delta_x, delta_y);
    }
}

void MainWindow::reset_scale_view() {
    float exp;
    center_x = (float)edc.simulation_width / 2;
    center_y = (float)edc.simulation_height / 2;
    // finds exponent needed to scale the image

    //if simulation dimensions are equal, then exponent depends on window size
    if (edc.simulation_width == edc.simulation_height) {
        if (ui.simulation_graphicsView->viewport()->height() < ui.simulation_graphicsView->viewport()->width()) {
            exp = log((float) edc.simulation_height / (float) ui.simulation_graphicsView->viewport()->height()) /
                  log(scaling_coefficient);
        } else {
            exp = log((float) edc.simulation_width / (float) ui.simulation_graphicsView->viewport()->width()) /
                  log(scaling_coefficient);
        }
    // if not equal, then to capture full view you need to scale by largest dimension
    } else {
        if (edc.simulation_width > edc.simulation_height) {
            exp = log((float) edc.simulation_width / (float) ui.simulation_graphicsView->viewport()->width()) /
                  log(scaling_coefficient);
        } else {
            exp = log((float) edc.simulation_height / (float) ui.simulation_graphicsView->viewport()->height()) /
                  log(scaling_coefficient);
        }
    }
    scaling_zoom = pow(scaling_coefficient, exp);
}


void MainWindow::set_image_creator_interval(int max_window_fps) {
    if (max_window_fps <= 0) {
        image_creation_interval = 0.;
        timer->setInterval(1000./max_ups);
        return;
    }
    image_creation_interval = 1. / max_window_fps;
    if (max_window_fps > max_ups) {
        timer->setInterval(1000./max_window_fps);
    } else {
        timer->setInterval(1000./max_ups);
    }
}

void MainWindow::set_simulation_interval(int max_simulation_fps) {
    if (max_simulation_fps <= 0) {
        edc.simulation_interval = 0.;
        edc.unlimited_simulation_fps = true;
        return;
    }
    edc.simulation_interval = 1. / max_simulation_fps;
    edc.unlimited_simulation_fps = false;
}


void MainWindow::parse_full_simulation_grid(bool parse) {
    if (!parse) {return;}
    engine.pause();
    engine.parse_full_simulation_grid();
    engine.unpause();
}

void MainWindow::set_simulation_num_threads(uint8_t num_threads) {
//    engine.pause();
//
//    ecp.num_threads = num_threads;
//    if (ecp.simulation_mode == SimulationModes::CPU_Partial_Multi_threaded) {
//        ecp.build_threads = true;
//    }
//
//    engine.unpause();
}

void MainWindow::set_simulation_mode(SimulationModes mode) {
    ecp.change_to_mode = mode;
    ecp.change_simulation_mode = true;
}

void MainWindow::calculate_fill_window_simulation_size() {
    auto window_size = ui.simulation_graphicsView->viewport()->size();

    new_simulation_width  = window_size.width() / starting_cell_size_on_resize;
    new_simulation_height = window_size.height() / starting_cell_size_on_resize;
}

void MainWindow::just_resize_simulation_grid() {
    edc.simulation_width = new_simulation_width;
    edc.simulation_height = new_simulation_height;

    edc.st_grid.clear();
    edc.simple_state_grid.clear();

#ifdef __CUDA_USED__
    if (cuda_is_available_var && use_cuda) {
        cuda_creator.device_state_grid.clear();
        cuda_creator.device_state_grid.resize(edc.simulation_width*edc.simulation_height);
    }
#endif

    edc.st_grid.resize(edc.simulation_width, edc.simulation_height);
    edc.simple_state_grid.resize(edc.simulation_width * edc.simulation_height, BaseGridBlock{});

    engine.init_auto_food_drop(edc.simulation_width, edc.simulation_height);
}

void MainWindow::resize_simulation_grid() {
    if (fill_window) { calculate_fill_window_simulation_size();}

    if (!disable_warnings) {
        if (!use_cuda) {
            auto msg = DescisionMessageBox("Warning",
                                           QString::fromStdString("Simulation space will be rebuilt and all organisms cleared.\n"),
                                           "OK", "Cancel", this);
            auto result = msg.exec();
            if (!result) {
                return;
            }
        } else {
            auto msg = DescisionMessageBox("Warning",
                                           QString::fromStdString("Simulation space will be rebuilt and all organisms cleared.\n"),
                                           "OK", "Cancel", this);
            auto result = msg.exec();
            if (!result) {
                return;
            }
        }
    }

    engine.pause();

    just_resize_simulation_grid();

//    if (ecp.simulation_mode == SimulationModes::CPU_Partial_Multi_threaded) {
//        ecp.build_threads = true;
//    }

    engine.reset_world();
    engine.unpause();

    update_simulation_size_label();

    reset_scale_view();
}

void MainWindow::clear_world() {
    engine.partial_clear_world();
    engine.make_walls();
    engine.unpause();
}

void MainWindow::update_statistics_info(const OrganismInfoContainer &info) {
    st.update_statistics(info, edc, float_precision, scaling_zoom, center_x, center_y);
}

// So that changes in code values would be set by default in gui.
void MainWindow::initialize_gui() {
    auto temp = disable_warnings;
    disable_warnings = true;

    //World settings
    ui.le_cell_size         ->setText(QString::fromStdString(std::to_string(starting_cell_size_on_resize)));
    ui.le_simulation_width  ->setText(QString::fromStdString(std::to_string(edc.simulation_width)));
    ui.le_simulation_height ->setText(QString::fromStdString(std::to_string(edc.simulation_height)));
    ui.le_max_organisms     ->setText(QString::fromStdString(std::to_string(edc.max_organisms)));
    ui.le_brush_size        ->setText(QString::fromStdString(std::to_string(brush_size)));
    ui.cb_reset_on_total_extinction ->setChecked(sp.reset_on_total_extinction);
    ui.cb_pause_on_total_extinction ->setChecked(sp.pause_on_total_extinction);
    ui.cb_fill_window               ->setChecked(fill_window);
    //Evolution settings
    ui.le_food_production_probability       ->setText(QString::fromStdString(to_str(sp.food_production_probability, 4)));
    ui.le_global_anatomy_mutation_rate      ->setText(QString::fromStdString(to_str(sp.global_anatomy_mutation_rate, 2)));
    ui.le_global_brain_mutation_rate        ->setText(QString::fromStdString(to_str(sp.global_brain_mutation_rate, 2)));
    ui.le_anatomy_mutation_rate_delimiter   ->setText(QString::fromStdString(to_str(sp.anatomy_mutation_rate_delimiter, 2)));
    ui.le_brain_mutation_rate_delimiter     ->setText(QString::fromStdString(to_str(sp.brain_mutation_rate_delimiter, 2)));
    ui.le_move_range_delimiter              ->setText(QString::fromStdString(to_str(sp.move_range_delimiter, 2)));
    ui.le_lifespan_multiplier               ->setText(QString::fromStdString(to_str(sp.lifespan_multiplier, 3)));
    ui.le_brain_min_possible_mutation_rate  ->setText(QString::fromStdString(to_str(sp.brain_min_possible_mutation_rate, 3)));
    ui.le_anatomy_min_possible_mutation_rate->setText(QString::fromStdString(to_str(sp.anatomy_min_possible_mutation_rate, 3)));
    ui.le_extra_mover_reproduction_cost     ->setText(QString::fromStdString(to_str(sp.extra_mover_reproductive_cost, 0)));
    ui.le_extra_reproduction_cost           ->setText(QString::fromStdString(to_str(sp.extra_reproduction_cost, 0)));
    ui.le_anatomy_mutation_rate_step        ->setText(QString::fromStdString(to_str(sp.anatomy_mutations_rate_mutation_step, 2)));
    ui.le_brain_mutation_rate_step          ->setText(QString::fromStdString(to_str(sp.brain_mutation_rate_mutation_step, 2)));
    ui.le_continuous_movement_drag          ->setText(QString::fromStdString(to_str(sp.continuous_movement_drag, 2)));
    ui.le_food_threshold                    ->setText(QString::fromStdString(to_str(sp.food_threshold, 2)));
    ui.le_max_food                          ->setText(QString::fromStdString(to_str(sp.max_food)));
    ui.le_cell_growth_modifier              ->setText(QString::fromStdString(to_str(sp.cell_growth_modifier)));
    ui.le_produce_food_every_n_tick         ->setText(QString::fromStdString(std::to_string(sp.produce_food_every_n_life_ticks)));
    ui.le_look_range                        ->setText(QString::fromStdString(std::to_string(sp.look_range)));
    ui.le_auto_produce_n_food               ->setText(QString::fromStdString(std::to_string(sp.auto_produce_n_food)));
    ui.le_auto_produce_food_every_n_tick    ->setText(QString::fromStdString(std::to_string(sp.auto_produce_food_every_n_ticks)));
    ui.le_add                               ->setText(QString::fromStdString(std::to_string(sp.add_cell)));
    ui.le_change                            ->setText(QString::fromStdString(std::to_string(sp.change_cell)));
    ui.le_remove                            ->setText(QString::fromStdString(std::to_string(sp.remove_cell)));
    ui.le_min_reproduction_distance         ->setText(QString::fromStdString(std::to_string(sp.min_reproducing_distance)));
    ui.le_max_reproduction_distance         ->setText(QString::fromStdString(std::to_string(sp.max_reproducing_distance)));
    ui.le_min_move_range                    ->setText(QString::fromStdString(std::to_string(sp.min_move_range)));
    ui.le_max_move_range                    ->setText(QString::fromStdString(std::to_string(sp.max_move_range)));
    ui.le_starting_organism_size            ->setText(QString::fromStdString(std::to_string(sp.starting_organism_size)));

    ui.cb_reproducing_rotation_enabled      ->setChecked(sp.reproduction_rotation_enabled);
    ui.cb_runtime_rotation_enabled          ->setChecked(sp.runtime_rotation_enabled);
    ui.cb_on_touch_kill                     ->setChecked(sp.on_touch_kill);
    ui.cb_movers_can_produce_food           ->setChecked(sp.movers_can_produce_food);
    ui.cb_food_blocks_reproduction          ->setChecked(sp.food_blocks_reproduction);
    ui.cb_food_blocks_movement              ->setChecked(sp.food_blocks_movement);
    ui.cb_fix_reproduction_distance         ->setChecked(sp.reproduction_distance_fixed);
    ui.cb_use_evolved_brain_mutation_rate   ->setChecked(sp.use_brain_evolved_mutation_rate);
    ui.cb_use_evolved_anatomy_mutation_rate ->setChecked(sp.use_anatomy_evolved_mutation_rate);
    ui.cb_disable_warnings                  ->setChecked(disable_warnings);
    ui.cb_self_organism_blocks_block_sight  ->setChecked(sp.organism_self_blocks_block_sight);
    ui.cb_set_fixed_move_range              ->setChecked(sp.set_fixed_move_range);
    ui.cb_failed_reproduction_eats_food     ->setChecked(sp.failed_reproduction_eats_food);
    ui.cb_rotate_every_move_tick            ->setChecked(sp.rotate_every_move_tick);
    ui.cb_multiply_food_production_prob     ->setChecked(sp.multiply_food_production_prob);
    ui.cb_simplified_food_production        ->setChecked(sp.simplified_food_production);
    ui.cb_stop_when_one_food_generated      ->setChecked(sp.stop_when_one_food_generated);
    ui.cb_eat_then_produce                  ->setChecked(sp.eat_then_produce);
    ui.cb_checks_if_path_is_clear           ->setChecked(sp.check_if_path_is_clear);
    ui.cb_no_random_decisions               ->setChecked(sp.no_random_decisions);
    ui.cb_use_organism_construction_code    ->setChecked(sp.use_occ);
    ui.cb_recenter_to_imaginary             ->setChecked(sp.recenter_to_imaginary_pos);
    ui.cb_do_not_mutate_brain_of_plants     ->setChecked(sp.do_not_mutate_brains_of_plants);
    ui.cb_use_weighted_brain                ->setChecked(sp.use_weighted_brain);
    ui.cb_organisms_destroy_food            ->setChecked(sp.organisms_destroy_food);
    ui.cb_use_continuous_movement           ->setChecked(sp.use_continuous_movement);
    ui.cb_enable_organism_growth            ->setChecked(sp.growth_of_organisms);
    ui.cb_food_blocks_growth                ->setChecked(sp.food_blocks_growth);

    //Settings
    ui.le_perlin_persistence->setText(QString::fromStdString(to_str(sp.perlin_persistence, 3)));
    ui.le_perlin_upper_bound->setText(QString::fromStdString(to_str(sp.perlin_upper_bound, 3)));
    ui.le_perlin_lower_bound->setText(QString::fromStdString(to_str(sp.perlin_lower_bound, 3)));
    ui.le_perlin_x_modifier ->setText(QString::fromStdString(to_str(sp.perlin_x_modifier, 3)));
    ui.le_perlin_y_modifier ->setText(QString::fromStdString(to_str(sp.perlin_y_modifier, 3)));
    ui.le_keyboard_movement_amount->setText(QString::fromStdString(to_str(keyboard_movement_amount, 1)));
    ui.le_scaling_coefficient->setText(QString::fromStdString(to_str(scaling_coefficient, 1)));
    ui.le_memory_allocation_strategy_modifier->setText(QString::fromStdString(
            to_str(edc.stc.memory_allocation_strategy_modifier, 0)));

    ui.le_num_threads->setText(QString::fromStdString(std::to_string(ecp.num_threads)));
    ui.le_float_number_precision->setText(QString::fromStdString(std::to_string(float_precision)));
    ui.le_perlin_octaves->setText(QString::fromStdString(std::to_string(sp.perlin_octaves)));
    ui.le_font_size              ->setText(QString::fromStdString(std::to_string(font_size)));

//    ui.rb_partial_multi_thread_mode->hide();
    ui.rb_multi_thread_mode->hide();
    ui.rb_cuda_mode->hide();

    ui.table_organism_block_parameters->horizontalHeader()->setVisible(true);
    ui.table_organism_block_parameters->verticalHeader()->setVisible(true);

    ui.le_update_info_every_n_milliseconds ->setText(QString::fromStdString(std::to_string(update_info_every_n_milliseconds)));
    ui.cb_synchronise_info_with_window->setChecked(synchronise_info_update_with_window_update);
    auto state = disable_warnings;
    disable_warnings = true;
    ui.cb_use_nvidia_for_image_generation->setChecked(use_cuda);
    disable_warnings = state;
    ui.le_menu_height->setText(QString::fromStdString(std::to_string(ui.menu_frame->frameSize().height())));
    ui.cb_really_stop_render->setChecked(really_stop_render);
    ui.cb_show_extended_statistics->setChecked(false);
    ui.cb_load_evolution_controls_from_state->setChecked(save_simulation_settings);
#ifndef __CUDA_USED__
    ui.cb_use_nvidia_for_image_generation->hide();
#endif

    //So that when user clicks on rbs in organism editors, rbs in main window would be unchecked and vice versa
    ui.rb_null_button->hide();
    ee.ui.rb_null_button->hide();

    //TODO
    ui.rb_single_thread_mode->hide();
    ui.rb_partial_multi_thread_mode->hide();
    ui.le_num_threads->hide();
    ui.lb_set_num_threads->hide();
    st.ui.lb_organisms_memory_consumption->hide();

    ee.occ_mode(sp.use_occ);

    ui.le_set_ups->setText(QString::fromStdString(std::to_string(max_ups)));

    #ifdef __NO_RECORDER__
    ui.cb_recorder_window_always_on_top->hide();
    ui.tb_open_recorder_window->hide();
    #endif

    ee.update_brain_edit_visibility(sp.use_weighted_brain);

    disable_warnings = temp;
}

void MainWindow::get_current_font_size() {
    //font size could be set either by pixel_size or point_size. If it is set by one, the other will give -1
    if (font().pixelSize() < 0) {
        font_size = font().pointSize();
        uses_point_size = true;
    } else {
        font_size = font().pixelSize();
        uses_point_size = false;
    }
}

void MainWindow::update_world_event_values_ui() {
    ui.le_food_production_probability       ->setText(QString::fromStdString(to_str(sp.food_production_probability, 4)));
    ui.le_global_anatomy_mutation_rate      ->setText(QString::fromStdString(to_str(sp.global_anatomy_mutation_rate, 2)));
    ui.le_global_brain_mutation_rate        ->setText(QString::fromStdString(to_str(sp.global_brain_mutation_rate, 2)));
    ui.le_anatomy_mutation_rate_delimiter   ->setText(QString::fromStdString(to_str(sp.anatomy_mutation_rate_delimiter, 2)));
    ui.le_brain_mutation_rate_delimiter     ->setText(QString::fromStdString(to_str(sp.brain_mutation_rate_delimiter, 2)));
    ui.le_lifespan_multiplier               ->setText(QString::fromStdString(to_str(sp.lifespan_multiplier, 3)));
    ui.le_extra_mover_reproduction_cost     ->setText(QString::fromStdString(to_str(sp.extra_mover_reproductive_cost, 0)));
    ui.le_extra_reproduction_cost           ->setText(QString::fromStdString(to_str(sp.extra_reproduction_cost, 0)));
    ui.le_produce_food_every_n_tick         ->setText(QString::fromStdString(std::to_string(sp.produce_food_every_n_life_ticks)));
    ui.le_auto_produce_n_food               ->setText(QString::fromStdString(std::to_string(sp.auto_produce_n_food)));
    ui.le_auto_produce_food_every_n_tick    ->setText(QString::fromStdString(std::to_string(sp.auto_produce_food_every_n_ticks)));
    ui.le_add                               ->setText(QString::fromStdString(std::to_string(sp.add_cell)));
    ui.le_change                            ->setText(QString::fromStdString(std::to_string(sp.change_cell)));
    ui.le_remove                            ->setText(QString::fromStdString(std::to_string(sp.remove_cell)));

    update_table_values();
}

void MainWindow::update_simulation_size_label() {
  st.ui.lb_simulation_size->setText(QString::fromStdString("Simulation size: " + std::to_string(edc.simulation_width) + "x" + std::to_string(edc.simulation_height)));
}

Vector2<int> MainWindow::calculate_cursor_pos_on_grid(int x, int y) {
    auto c_pos = Vector2<int>{};
    c_pos.x = static_cast<int>((x - float(ui.simulation_graphicsView->viewport()->width() ) / 2) * scaling_zoom + center_x);
    c_pos.y = static_cast<int>((y - float(ui.simulation_graphicsView->viewport()->height()) / 2) * scaling_zoom + center_y);
    return c_pos;
}

void MainWindow::change_main_grid_left_click() {
    ecp.do_not_use_user_actions_ui = true;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    while (ecp.do_not_use_user_actions_engine) {}

    if (update_last_cursor_pos) {
        last_last_cursor_x_pos = last_mouse_x_pos;
        last_last_cursor_y_pos = last_mouse_y_pos;

        update_last_cursor_pos = false;
    }

    //cursor Vector2 on grid
    auto cpg = calculate_cursor_pos_on_grid(last_mouse_x_pos, last_mouse_y_pos);
    auto cpg2 = calculate_cursor_pos_on_grid(last_last_cursor_x_pos, last_last_cursor_y_pos);

    std::vector<Vector2<int>> points;

    if (cursor_mode == CursorMode::ModifyFood || cursor_mode == CursorMode::ModifyWall || cursor_mode == CursorMode::KillOrganism) {
        points = iterate_between_two_points(cpg, cpg2);
    } else {
        points.emplace_back(cpg);
    }

    for (auto & pt: points) {
        for (int x = -brush_size / 2; x < float(brush_size) / 2; x++) {
            for (int y = -brush_size / 2; y < float(brush_size) / 2; y++) {
                switch (cursor_mode) {
                    case CursorMode::ModifyFood:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TryAddFood, pt.x + x, pt.y + y);
                        break;
                    case CursorMode::ModifyWall:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TryAddWall, pt.x + x, pt.y + y);
                        break;
                    case CursorMode::KillOrganism:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TryKillOrganism, pt.x + x, pt.y + y);
                        break;
                    case CursorMode::ChooseOrganism:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TrySelectOrganism, pt.x + x, pt.y + y);
//                        goto endfor;
                        break;
                    case CursorMode::PlaceOrganism:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TryAddOrganism, pt.x, pt.y);
                        goto endfor;
                    case CursorMode::DebugDisplayInfo:
                        edc.ui_user_actions_pool.emplace_back(ActionType::DebugDisplayInfo, pt.x, pt.y);
                    default:
                        break;
                }
            }
        }
    }
    endfor:
    std::atomic_thread_fence(std::memory_order_seq_cst);
    ecp.do_not_use_user_actions_ui = false;

    last_last_cursor_x_pos = last_mouse_x_pos;
    last_last_cursor_y_pos = last_mouse_y_pos;
}

void MainWindow::change_main_grid_right_click() {
    ecp.do_not_use_user_actions_ui = true;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    while (ecp.do_not_use_user_actions_engine) {}

    if (update_last_cursor_pos) {
        last_last_cursor_x_pos = last_mouse_x_pos;
        last_last_cursor_y_pos = last_mouse_y_pos;

        update_last_cursor_pos = false;
    }

    auto cpg = calculate_cursor_pos_on_grid(last_mouse_x_pos, last_mouse_y_pos);
    auto cpg2 = calculate_cursor_pos_on_grid(last_last_cursor_x_pos, last_last_cursor_y_pos);

    std::vector<Vector2<int>> points;

    points = iterate_between_two_points(cpg, cpg2);

    for (auto & pt: points) {
        for (int x = -brush_size / 2; x < float(brush_size) / 2; x++) {
            for (int y = -brush_size / 2; y < float(brush_size) / 2; y++) {
                switch (cursor_mode) {
                    case CursorMode::ModifyFood:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TryRemoveFood, pt.x + x, pt.y + y);
                        break;
                    case CursorMode::ModifyWall:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TryRemoveWall, pt.x + x, pt.y + y);
                        break;
                    case CursorMode::KillOrganism:
                        edc.ui_user_actions_pool.emplace_back(ActionType::TryKillOrganism, pt.x + x, pt.y + y);
                        break;
                    case CursorMode::ChooseOrganism:
                    case CursorMode::PlaceOrganism:
                    default:
                        break;
                }
            }
        }
    }
    ecp.do_not_use_user_actions_ui = false;

    last_last_cursor_x_pos = last_mouse_x_pos;
    last_last_cursor_y_pos = last_mouse_y_pos;
}

void MainWindow::change_editing_grid_left_click() {
    if (ee.change_disabled) { return;}

    auto cpg = ee.calculate_cursor_pos_on_grid(last_mouse_x_pos, last_mouse_y_pos);
    if (cpg.x < 0 || cpg.y < 0 || cpg.x >= ee.editor_width || cpg.y >= ee.editor_height) { return;}

    //relative position
    auto r_pos = Vector2<int>{cpg.x - ee.editor_organism.x, cpg.y - ee.editor_organism.y};
    ee.editor_organism.anatomy.set_block(ee.chosen_block_type, ee.chosen_block_rotation, r_pos.x, r_pos.y);
    ee.create_image();
}

void MainWindow::change_editing_grid_right_click() {
    if (ee.change_disabled) { return;}

    auto cpg = ee.calculate_cursor_pos_on_grid(last_mouse_x_pos, last_mouse_y_pos);
    if (cpg.x < 0 || cpg.y < 0 || cpg.x >= ee.editor_width || cpg.y >= ee.editor_height) { return;}
    if (ee.editor_organism.anatomy.organism_blocks.size() == 1) { return;}

    //relative position
    auto r_pos = Vector2<int>{cpg.x - ee.editor_organism.x, cpg.y - ee.editor_organism.y};
    ee.editor_organism.anatomy.set_block(BlockTypes::EmptyBlock, Rotation::UP, r_pos.x, r_pos.y);
    ee.create_image();
}

void MainWindow::load_textures_from_disk() {
    QImage image;
    auto executable_path = QCoreApplication::applicationDirPath().toStdString();

    std::array<std::string, 5> file_extensions{".png", ".jpg", ".jpeg", ".bmp", ".gif"};

    for (int i = 0; i < BLOCK_NAMES.size(); i++) {
        std::string filename;
        filename.append(executable_path).append("/textures/").append(
                [](std::string data){
                    std::transform(data.begin(), data.end(), data.begin(),
                                   [](unsigned char c){ return std::tolower(c); });
                    return data;
                }(BLOCK_NAMES[i])
                );

        bool exists = false;
        for (auto & extension: file_extensions) {
            if (std::filesystem::exists(filename + extension)) {
                filename.append(extension);
                exists = true;
                break;
            }
        }

        if (exists) {
            image.load(QString::fromStdString(filename));

            int width = image.width();
            int height = image.height();
            int total = width * height;

            textures.textures[i].width  = width;
            textures.textures[i].height = height;

            textures.textures[i].texture.resize(total);

            for (int y = 0; y < height; y++) {
                for (int x = 0; x < width; x++) {
                    textures.textures[i].texture[x + y * width].r = qRed(image.pixel(x, y));
                    textures.textures[i].texture[x + y * width].g = qGreen(image.pixel(x, y));
                    textures.textures[i].texture[x + y * width].b = qBlue(image.pixel(x, y));
                }
            }
        } else {
            textures.textures[i] = Textures::default_holders[i];
        }
    }

    // Loading replaces the wall texture (and at start-up the colours were just reset), so put the
    // black background back if it is switched on.
    if (cb_black_background && cb_black_background->isChecked()) { set_black_background(true); }

#ifdef __CUDA_USED__
    if (cuda_is_available_var && use_cuda) {
        cuda_creator.copy_textures(textures);
        ee.cuda_image_creator.copy_textures(textures);
    }
#endif
}

void MainWindow::flip_fullscreen() {
    if (!is_fullscreen) {
        parentWidget()->showFullScreen();
        parentWidget()->show();
        is_fullscreen = true;
    } else {
        parentWidget()->showNormal();
        parentWidget()->show();
        is_fullscreen = false;
    }
    set_child_windows_always_on_top(is_fullscreen);
}

void MainWindow::setup_fullscreen_display_controls() {
    b_fullscreen_display = new QPushButton("Fullscreen display", ui.frame_2);
    b_fullscreen_display->setToolTip("Show only the simulation view in fullscreen. Press Esc to close it.");

    cb_display_second_monitor = new QCheckBox("Use second monitor", ui.frame_2);
    cb_display_second_monitor->setToolTip("Open the fullscreen display on another monitor, "
                                          "so this window stays usable on this one.");

    ui.gridLayout->addWidget(b_fullscreen_display,      2, 0, 1, 2);
    ui.gridLayout->addWidget(cb_display_second_monitor, 2, 2, 1, 2);

    // The checkbox only makes sense when more than one monitor is connected.
    auto update_second_monitor_option = [this] {
        bool has_second = QGuiApplication::screens().size() > 1;
        cb_display_second_monitor->setEnabled(has_second);
        if (!has_second) { cb_display_second_monitor->setChecked(false); }
    };
    update_second_monitor_option();
    connect(qApp, &QGuiApplication::screenAdded,   this, update_second_monitor_option);
    connect(qApp, &QGuiApplication::screenRemoved, this, update_second_monitor_option);

    connect(b_fullscreen_display, &QPushButton::clicked, this, [this] {
        if (display_window) { close_fullscreen_display(); } else { open_fullscreen_display(); }
    });
}

// The view gets resized several times while a window goes fullscreen (or back), so keep
// re-fitting for a short moment instead of once, then leave the user's zoom alone again.
// Builds the "Installation" tab (first tab) with three groups; the controls are added by
// setup_silhouette_controls() and setup_sound_controls().
void MainWindow::setup_installation_tab() {
    auto * content = new QWidget;
    auto * row = new QHBoxLayout(content);
    row->setContentsMargins(6, 6, 6, 6);

    // Left column: Display above Sound. Right: Body outline.
    auto * left_column = new QVBoxLayout;
    row->addLayout(left_column, 2);

    auto make_group = [&](const QString & title, QBoxLayout * into, int stretch) {
        auto * box = new QGroupBox(title, content);
        auto * grid = new QGridLayout(box);
        into->addWidget(box, stretch, Qt::AlignTop);
        return grid;
    };
    install_display_layout = make_group("Display", left_column, 0);
    install_sound_layout   = make_group("Sound", left_column, 0);
    left_column->addStretch();
    install_outline_layout = make_group("Body outline (Kinect)", row, 3);

    // Scrolls if the window is small instead of squashing the controls.
    auto * scroll = new QScrollArea;
    scroll->setWidget(content);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    ui.Tabs->insertTab(0, scroll, "Installation");
    ui.Tabs->setCurrentIndex(0);
}

// Combo box entries, in order.
enum SilhouetteSourceIndex { SilhouetteOff = 0, SilhouetteTestFigure = 1, SilhouetteKinect = 2, SilhouetteKinect2 = 3 };

void MainWindow::setup_silhouette_controls() {
    auto * label = new QLabel("Source:", ui.frame_2);

    cmb_silhouette_source = new QComboBox(ui.frame_2);
    cmb_silhouette_source->addItem("Off");
    cmb_silhouette_source->addItem("Test figure");
    cmb_silhouette_source->addItem("Kinect 360 (v1)");
    cmb_silhouette_source->addItem("Kinect v2 (Xbox One)");
    cmb_silhouette_source->setToolTip("Keep the world only inside the outline of a person. "
                                      "Everything outside the outline becomes wall.");
#ifndef __KINECT__
    // Built without the Kinect SDK: show the option, but greyed out.
    if (auto * model = qobject_cast<QStandardItemModel*>(cmb_silhouette_source->model())) {
        model->item(SilhouetteKinect)->setEnabled(false);
    }
    cmb_silhouette_source->setItemText(SilhouetteKinect, "Kinect 360 (not built in)");
#endif

    cb_silhouette_mirror = new QCheckBox("Mirror", ui.frame_2);
    cb_silhouette_mirror->setChecked(true);
    cb_silhouette_mirror->setToolTip("Flip the outline left-right, like a mirror.");

    lb_silhouette_status = new QLabel("", ui.frame_2);

    install_outline_layout->addWidget(label,                 0, 0, 1, 1);
    install_outline_layout->addWidget(cmb_silhouette_source, 0, 1, 1, 2);
    install_outline_layout->addWidget(cb_silhouette_mirror,  0, 3, 1, 1);
    install_outline_layout->addWidget(lb_silhouette_status,  1, 0, 1, 4);

    // Spawning creatures when new body area appears (e.g. someone new walks in).
    cb_silhouette_spawn = new QCheckBox("Spawn in new body area", ui.frame_2);
    cb_silhouette_spawn->setChecked(silhouette_feed.spawn_in_new_area);
    cb_silhouette_spawn->setToolTip("When a new person (or a big new part of the outline) appears, "
                                    "fill that space with creatures from the organism editor.");

    sb_silhouette_spawn_threshold = new QSpinBox(ui.frame_2);
    sb_silhouette_spawn_threshold->setRange(1, 50);
    sb_silhouette_spawn_threshold->setValue(silhouette_feed.spawn_threshold_percent);
    sb_silhouette_spawn_threshold->setPrefix("at ");
    sb_silhouette_spawn_threshold->setSuffix("% new");
    sb_silhouette_spawn_threshold->setToolTip("Spawn tolerance: only spawn once the new body area is at least "
                                              "this % of the world, so small movements at the edges don't spawn.");

    sb_silhouette_spawn_density = new QSpinBox(ui.frame_2);
    sb_silhouette_spawn_density->setRange(5, 5000);
    sb_silhouette_spawn_density->setValue(silhouette_feed.spawn_cells_per_creature);
    sb_silhouette_spawn_density->setPrefix("1 per ");
    sb_silhouette_spawn_density->setSuffix(" cells");
    sb_silhouette_spawn_density->setToolTip("How densely the new area is filled: one creature per this many cells.");

    install_outline_layout->addWidget(cb_silhouette_spawn,           2, 0, 1, 2);
    install_outline_layout->addWidget(sb_silhouette_spawn_threshold, 2, 2, 1, 1);
    install_outline_layout->addWidget(sb_silhouette_spawn_density,   2, 3, 1, 1);

    connect(cb_silhouette_spawn, &QCheckBox::toggled, this, [this](bool state) {
        silhouette_feed.spawn_in_new_area = state;
        sb_silhouette_spawn_threshold->setEnabled(state);
        sb_silhouette_spawn_density->setEnabled(state);
    });
    connect(sb_silhouette_spawn_threshold, &QSpinBox::valueChanged, this, [this](int value) {
        silhouette_feed.spawn_threshold_percent = value;
    });
    connect(sb_silhouette_spawn_density, &QSpinBox::valueChanged, this, [this](int value) {
        silhouette_feed.spawn_cells_per_creature = value;
    });

    // Gentle edges: delay before outline edges turn into wall, pushing, and what to do when stuck.
    auto * edges_label = new QLabel("Edges:", ui.frame_2);

    sb_silhouette_edge_delay = new QSpinBox(ui.frame_2);
    sb_silhouette_edge_delay->setRange(0, 5000);
    sb_silhouette_edge_delay->setSingleStep(50);
    sb_silhouette_edge_delay->setValue(silhouette_feed.edge_delay_ms);
    sb_silhouette_edge_delay->setPrefix("delay ");
    sb_silhouette_edge_delay->setSuffix(" ms");
    sb_silhouette_edge_delay->setToolTip("Edge delay: a spot must stay outside the outline this long before it "
                                         "becomes wall. Hides outline flicker and small movements.");

    sb_silhouette_push_distance = new QSpinBox(ui.frame_2);
    sb_silhouette_push_distance->setRange(0, 50);
    sb_silhouette_push_distance->setValue(silhouette_feed.push_distance);
    sb_silhouette_push_distance->setPrefix("push ");
    sb_silhouette_push_distance->setSuffix(" cells");
    sb_silhouette_push_distance->setToolTip("Creatures in the way of a new wall are pushed up to this many cells "
                                            "to a free spot inside the outline. 0 = no pushing.");

    cmb_silhouette_stuck = new QComboBox(ui.frame_2);
    cmb_silhouette_stuck->addItem("No room: die");
    cmb_silhouette_stuck->addItem("No room: relocate");
    cmb_silhouette_stuck->setCurrentIndex(silhouette_feed.relocate_when_stuck ? 1 : 0);
    cmb_silhouette_stuck->setToolTip("When a creature can't be pushed (e.g. a fast arm movement): "
                                     "it dies and becomes food, or jumps to a random free spot in the body.");

    install_outline_layout->addWidget(edges_label,                 3, 0, 1, 1);
    install_outline_layout->addWidget(sb_silhouette_edge_delay,    3, 1, 1, 1);
    install_outline_layout->addWidget(sb_silhouette_push_distance, 3, 2, 1, 1);
    install_outline_layout->addWidget(cmb_silhouette_stuck,        3, 3, 1, 1);

    // How the camera image is fitted onto the world when their shapes differ.
    auto * fit_label = new QLabel("Shape:", ui.frame_2);
    cmb_silhouette_fit = new QComboBox(ui.frame_2);
    cmb_silhouette_fit->addItem("Fit (whole image)");    // order matches SilhouetteFeed::FitMode
    cmb_silhouette_fit->addItem("Fill (crop to world)");
    cmb_silhouette_fit->addItem("Stretch");
    cmb_silhouette_fit->setCurrentIndex(silhouette_feed.fit_mode);
    cmb_silhouette_fit->setToolTip("The camera image is narrower than a wide world.\n"
                                   "Fit: the whole image, but strips at the sides stay wall.\n"
                                   "Fill: reaches the side edges; the top and bottom of the image are cropped.\n"
                                   "Stretch: reaches every edge; people look wider.");
    install_outline_layout->addWidget(fit_label,          4, 0, 1, 1);
    install_outline_layout->addWidget(cmb_silhouette_fit, 4, 1, 1, 2);
    connect(cmb_silhouette_fit, &QComboBox::currentIndexChanged, this, [this](int index) {
        silhouette_feed.fit_mode = index;
    });

    cb_black_background = new QCheckBox("Black background", ui.frame_2);
    cb_black_background->setToolTip("Draw walls and the area around the world black, so only the "
                                    "living world inside the outline stands out.");
    install_display_layout->addWidget(cb_black_background, 0, 0, 1, 2);
    connect(cb_black_background, &QCheckBox::toggled, this, [this](bool state) { set_black_background(state); });
    cb_black_background->setChecked(true);

    // Display effects for the fullscreen display.
    cb_shaders = new QCheckBox("Shaders", ui.frame_2);
    cb_shaders->setToolTip("Glow, trails and other effects in the fullscreen display. Press G there to toggle.");
    b_effects = new QPushButton("Effects...", ui.frame_2);
    b_effects->setToolTip("Choose and tune the fullscreen display effects.");
    install_display_layout->addWidget(cb_shaders, 1, 0, 1, 1);
    install_display_layout->addWidget(b_effects,  1, 1, 1, 1);
    auto * display_hint = new QLabel("G toggles effects in fullscreen.", ui.frame_2);
    display_hint->setEnabled(false);   // greyed-out hint text
    install_display_layout->addWidget(display_hint, 2, 0, 1, 2);
    connect(cb_shaders, &QCheckBox::toggled, this, [this](bool state) { set_shaders_enabled(state); });
    cb_shaders->setChecked(effects_settings.enabled);
    connect(b_effects, &QPushButton::clicked, this, [this] {
        if (!effects_window) { effects_window = new EffectsWindow(effects_settings, this); }
        effects_window->show();
        effects_window->raise();
        effects_window->activateWindow();
    });

    connect(sb_silhouette_edge_delay, &QSpinBox::valueChanged, this, [this](int value) {
        silhouette_feed.edge_delay_ms = value;
    });
    connect(sb_silhouette_push_distance, &QSpinBox::valueChanged, this, [this](int value) {
        silhouette_feed.push_distance = value;
    });
    connect(cmb_silhouette_stuck, &QComboBox::currentIndexChanged, this, [this](int index) {
        silhouette_feed.relocate_when_stuck = index == 1;
    });

    connect(cmb_silhouette_source, &QComboBox::currentIndexChanged, this, [this](int index) {
        set_silhouette_source(index);
    });
    connect(cb_silhouette_mirror, &QCheckBox::toggled, this, [this](bool state) {
        if (silhouette_source) { silhouette_source->mirror = state; }
    });

    silhouette_status_timer = new QTimer(this);
    connect(silhouette_status_timer, &QTimer::timeout, this, [this] {
        lb_silhouette_status->setText(silhouette_source ? QString::fromStdString(silhouette_source->status()) : "");
    });
    silhouette_status_timer->start(500);
}

// Soundscape tracks, in order: 0 = drizzle ambience, 1 = flute drone.
void MainWindow::setup_sound_controls() {
    cb_sound = new QCheckBox("Sound", ui.frame_2);
    cb_sound->setChecked(true);
    cb_sound->setToolTip("Drizzle ambience fades in when one person is in view, and the flute drone "
                         "as well when two or more are. Both fade out when people leave.");

    sb_sound_volume = new QSpinBox(ui.frame_2);
    sb_sound_volume->setRange(0, 100);
    sb_sound_volume->setValue(80);
    sb_sound_volume->setPrefix("vol ");
    sb_sound_volume->setSuffix("%");

    sb_sound_fade = new QDoubleSpinBox(ui.frame_2);
    sb_sound_fade->setRange(0.5, 20);
    sb_sound_fade->setSingleStep(0.5);
    sb_sound_fade->setDecimals(1);
    sb_sound_fade->setValue(4.0);
    sb_sound_fade->setPrefix("fade ");
    sb_sound_fade->setSuffix(" s");
    sb_sound_fade->setToolTip("How long sounds take to fade in or out.");

    lb_sound_status = new QLabel("", ui.frame_2);

    install_sound_layout->addWidget(cb_sound,        0, 0, 1, 1);
    install_sound_layout->addWidget(sb_sound_volume, 1, 0, 1, 1);
    install_sound_layout->addWidget(sb_sound_fade,   1, 1, 1, 1);
    install_sound_layout->addWidget(lb_sound_status, 0, 1, 1, 1);

    connect(sb_sound_volume, &QSpinBox::valueChanged, this, [this](int v) { soundscape.master_volume = v / 100.f; });
    connect(sb_sound_fade, &QDoubleSpinBox::valueChanged, this, [this](double v) { soundscape.fade_seconds = float(v); });
    soundscape.master_volume = sb_sound_volume->value() / 100.f;
    soundscape.fade_seconds = float(sb_sound_fade->value());

    // Look for the "sound" folder next to the program, or one level up (the project folder).
    const QString app_dir = QCoreApplication::applicationDirPath();
    QString drizzle, flute;
    for (const QString & dir_path: {app_dir + "/sound", app_dir + "/../sound"}) {
        QDir dir(dir_path);
        for (const QString & name: dir.entryList({"*.wav"}, QDir::Files)) {
            if (drizzle.isEmpty() && name.contains("drizzle", Qt::CaseInsensitive)) { drizzle = dir.absoluteFilePath(name); }
            if (flute.isEmpty()   && name.contains("flute",   Qt::CaseInsensitive)) { flute   = dir.absoluteFilePath(name); }
        }
    }
    if (drizzle.isEmpty() || flute.isEmpty()) {
        lb_sound_status->setText("Sound files not found");
        lb_sound_status->setToolTip("Put the drizzle and flute WAV files in a \"sound\" folder next to the program "
                                    "or in the project folder.");
    } else {
        soundscape.start({drizzle, flute});
        soundscape_ready = true;
    }

    sound_clock.start();
    sound_timer = new QTimer(this);
    connect(sound_timer, &QTimer::timeout, this, [this] { update_soundscape(); });
    sound_timer->start(50);
}

void MainWindow::update_soundscape() {
    if (!soundscape_ready) { return; }

    // People in view (0 when sound or the body outline is off).
    const bool active = cb_sound->isChecked() && silhouette_source && silhouette_feed.enabled;
    const int people = active ? silhouette_feed.people.load() : 0;

    // More people: follow straight away. Fewer: wait a moment first, so the Kinect briefly
    // losing someone doesn't make the sound dip.
    const qint64 now = sound_clock.elapsed();
    if (people >= sound_people_level) {
        sound_people_level = people;
        sound_lower_since_ms = -1;
    } else {
        if (sound_lower_since_ms < 0) { sound_lower_since_ms = now; }
        if (now - sound_lower_since_ms >= 1000) {
            sound_people_level = people;
            sound_lower_since_ms = -1;
        }
    }

    soundscape.set_target(0, sound_people_level >= 1 ? 1.f : 0.f);   // drizzle
    soundscape.set_target(1, sound_people_level >= 2 ? 1.f : 0.f);   // flute drone

    const QString status = soundscape.status();
    if (status != "Sound ready") {
        lb_sound_status->setText(status);
    } else if (!active) {
        lb_sound_status->setText(cb_sound->isChecked() ? "waiting for outline" : "");
    } else {
        lb_sound_status->setText(QString("%1 %2").arg(sound_people_level).arg(sound_people_level == 1 ? "person" : "people"));
    }
}

void MainWindow::set_shaders_enabled(bool state) {
    effects_settings.enabled = state;
    if (cb_shaders->isChecked() != state) { cb_shaders->setChecked(state); }
    if (shader_display) { shader_display->setVisible(state); }
}

void MainWindow::set_black_background(bool state) {
    auto & wall = textures.textures[static_cast<int>(BlockTypes::WallBlock)].texture;
    // Colours are changed in place (no reallocation), because the image thread reads them while drawing.
    if (state) {
        saved_wall_texture = wall;
        saved_background_color = cc.simulation_background_color;
        for (auto & pixel: wall) { pixel = Textures::color{0, 0, 0}; }
        cc.simulation_background_color = Textures::color{0, 0, 0};
    } else {
        if (saved_wall_texture.size() == wall.size()) {
            std::copy(saved_wall_texture.begin(), saved_wall_texture.end(), wall.begin());
        }
        cc.simulation_background_color = saved_background_color;
    }
}

void MainWindow::set_silhouette_source(int index) {
    // Stop the old source first (joins its thread), then tell the engine what to do.
    silhouette_source.reset();
    silhouette_feed.clear();
    silhouette_feed.enabled = index != SilhouetteOff;

    if (index == SilhouetteTestFigure) {
        silhouette_source = std::make_unique<FakeSilhouetteSource>(silhouette_feed);
    }
#ifdef __KINECT__
    if (index == SilhouetteKinect) {
        silhouette_source = std::make_unique<KinectSilhouetteSource>(silhouette_feed);
    }
#endif
#ifdef _WIN32
    if (index == SilhouetteKinect2) {
        silhouette_source = std::make_unique<Kinect2SilhouetteSource>(silhouette_feed);
    }
#endif

    if (silhouette_source) {
        silhouette_source->mirror = cb_silhouette_mirror->isChecked();
        silhouette_source->start();
    }
    lb_silhouette_status->setText(silhouette_source ? QString::fromStdString(silhouette_source->status()) : "");
}

void MainWindow::request_fit_view_after_move() {
    fit_view_on_resize = true;
    QTimer::singleShot(1000, this, [this] {
        fit_view_on_resize = false;
        reset_scale_view();
    });
}

void MainWindow::open_fullscreen_display() {
    if (display_window) { return; }

    QScreen * this_screen = window()->screen();
    QScreen * target = this_screen;
    if (cb_display_second_monitor->isChecked()) {
        for (auto * screen: QGuiApplication::screens()) {
            if (screen != this_screen) { target = screen; break; }
        }
    }

    display_window = new QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint);
    display_window->setObjectName("fullscreen_display");
    display_window->setWindowTitle("LifeEngineExtended - Display");
    display_window->setStyleSheet("background-color: black;");
    auto * layout = new QGridLayout(display_window);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Move the simulation view out of the main window into the fullscreen window.
    ui.verticalLayout_2->removeWidget(ui.simulation_graphicsView);
    layout->addWidget(ui.simulation_graphicsView, 0, 0);

    // Effects layer on top of the view (same grid cell). Clicks pass through to the view.
    shader_display = new ShaderDisplay(effects_settings, display_window);
    layout->addWidget(shader_display, 0, 0);
    shader_display->raise();
    shader_display->setVisible(effects_settings.enabled);
    connect(shader_display, &ShaderDisplay::failed, this, [this](const QString & reason) {
        set_shaders_enabled(false);
        QMessageBox::warning(this, "Shaders unavailable", "The display effects could not start:\n\n" + reason);
    });

    // Placeholder so the main window layout keeps its shape.
    auto * placeholder = new QLabel("Simulation is shown in fullscreen display.\nPress Esc there (or the button below) to bring it back.", this);
    placeholder->setObjectName("fullscreen_display_placeholder");
    placeholder->setAlignment(Qt::AlignCenter);
    ui.verticalLayout_2->insertWidget(0, placeholder, 3);

    request_fit_view_after_move();
    display_window->setScreen(target);
    display_window->setGeometry(target->geometry());
    display_window->showFullScreen();
    display_window->raise();
    display_window->activateWindow();
    display_window->setFocus();

    b_fullscreen_display->setText("Close fullscreen display");
}

void MainWindow::close_fullscreen_display() {
    if (!display_window) { return; }

    auto * placeholder = findChild<QLabel*>("fullscreen_display_placeholder");
    if (placeholder) {
        ui.verticalLayout_2->removeWidget(placeholder);
        placeholder->deleteLater();
    }

    display_window->layout()->removeWidget(ui.simulation_graphicsView);
    ui.simulation_graphicsView->setParent(this);
    request_fit_view_after_move();
    ui.verticalLayout_2->insertWidget(0, ui.simulation_graphicsView, 3);
    ui.simulation_graphicsView->show();

    auto * old_window = display_window;
    display_window = nullptr;
    shader_display = nullptr;   // deleted together with the window
    old_window->hide();
    old_window->deleteLater();

    b_fullscreen_display->setText("Fullscreen display");
    window()->activateWindow();
    setFocus();
}

void MainWindow::set_child_windows_always_on_top(bool state) {
    ui.cb_statistics_always_on_top     ->setChecked(false);
    ui.cb_editor_always_on_top         ->setChecked(false);
    ui.cb_info_window_always_on_top    ->setChecked(false);
    ui.cb_recorder_window_always_on_top->setChecked(false);
    ui.cb_world_events_always_on_top   ->setChecked(false);
    ui.cb_benchmarks_always_on_top     ->setChecked(false);
    ui.cb_occp_always_on_top           ->setChecked(false);

    st.setWindowFlag(Qt::WindowStaysOnTopHint, state);
    ee.setWindowFlag(Qt::WindowStaysOnTopHint, state);
    iw.setWindowFlag(Qt::WindowStaysOnTopHint, state);
    #ifndef __NO_RECORDER__
    rc.setWindowFlag(Qt::WindowStaysOnTopHint, state);
    #endif
    we.setWindowFlag(Qt::WindowStaysOnTopHint, state);
    bs.setWindowFlag(Qt::WindowStaysOnTopHint, state);
    occpw.setWindowFlag(Qt::WindowStaysOnTopHint, state);
}

void MainWindow::apply_font_to_windows(const QFont &_font) {
    setFont(_font);
    ee.setFont(_font);
    st.setFont(_font);
    iw.setFont(_font);
    #ifndef __NO_RECORDER__
    rc.setFont(_font);
    #endif
    we.setFont(_font);
    bs.setFont(_font);
    occpw.setFont(_font);
}

void MainWindow::save_state() {
    auto json_state_path = QCoreApplication::applicationDirPath().toStdString() + "/settings.json";
    DataSavingFunctions::write_json_state(json_state_path,
                                          DataSavingFunctions::ProgramState{
                                                  scaling_coefficient, keyboard_movement_amount,
                                                  SHIFT_keyboard_movement_multiplier,
                                                  font_size, float_precision, brush_size,
                                                  update_info_every_n_milliseconds,
                                                  use_cuda, disable_warnings,
                                                  really_stop_render, save_simulation_settings, uses_point_size
                                          }, sp, occp);
}

void MainWindow::load_state() {
    auto json_state_path = QCoreApplication::applicationDirPath().toStdString() + "/settings.json";
    DataSavingFunctions::read_json_state(json_state_path,
                                         DataSavingFunctions::ProgramState{
                                                 scaling_coefficient, keyboard_movement_amount,
                                                 SHIFT_keyboard_movement_multiplier,
                                                 font_size, float_precision, brush_size,
                                                 update_info_every_n_milliseconds,
                                                 use_cuda, disable_warnings,
                                                 really_stop_render, save_simulation_settings, uses_point_size
                                         }, sp, occp);
    auto temp = disable_warnings;
    disable_warnings = true;
    initialize_gui();
    //This is kinda stupid fix
    cb_use_occ_slot(!sp.use_occ);
    cb_use_occ_slot(!sp.use_occ);
    disable_warnings = temp;
    ui.cb_disable_warnings->setChecked(disable_warnings);

    occpw.reinit_gui(true);

    apply_font_size();
}

void MainWindow::apply_font_size() {
    auto _font = font();

    if (uses_point_size) {
        _font.setPointSize(font_size);
    } else {
        _font.setPixelSize(font_size);
    }

    apply_font_to_windows(_font);
}