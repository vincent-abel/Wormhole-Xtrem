cmake_minimum_required(VERSION 3.20)
project(WormholeXtrem LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(WX_BUILD_GAME "Build the game executable (needs GLFW and libepoxy)" ON)
option(WX_BUILD_SERVER "Build the dedicated server executable (needs sqlite3)" ON)
option(WX_SMOKE_TESTS "Also test the game itself in short hidden, muted runs (needs a display and OpenGL 4.5)" OFF)

add_compile_options(-Wall -Wextra -Wpedantic)
# Never -ffast-math: the universe, the cities and the models placed in them are computed from seeds and
# must come out the same on every machine, which needs IEEE arithmetic exactly as written.
if(MINGW)
  # The C++ runtime goes inside the programs, so they need no compiler DLLs beside them.
  add_link_options(-static-libgcc -static-libstdc++)
endif()
find_package(Threads REQUIRED)

# The construction pieces are data (data/prefabs/build.wxprefab), embedded at build time.
file(READ ${CMAKE_SOURCE_DIR}/data/prefabs/build.wxprefab WX_BUILD_PREFABS)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/data/prefabs/build.wxprefab)
configure_file(src/model/build_catalog_data.cpp.in ${CMAKE_BINARY_DIR}/generated/build_catalog_data.cpp @ONLY)

# Procedural generation: no graphics dependency, so it can be tested anywhere.
add_library(wx_core STATIC
  src/galaxy/galaxy.cpp
  src/galaxy/universe.cpp
  src/galaxy/system.cpp
  src/galaxy/spin.cpp
  src/game/world_clock.cpp
  src/game/planet_carry.cpp
  src/game/wading.cpp
  src/game/ship_rest.cpp
  src/game/called_flight.cpp
  src/galaxy/real_stars.cpp
  src/galaxy/rings.cpp
  src/galaxy/path_stars.cpp
  src/planet/terrain.cpp
  src/planet/drawn_ground.cpp
  src/planet/rivers.cpp
  src/planet/wild_cover.cpp
  src/planet/flora.cpp
  src/planet/fauna.cpp
  src/planet/sward.cpp
  src/core/noise_table.cpp
  src/render/wild_life_meshes.cpp
  src/planet/site.cpp
  src/planet/settlements.cpp
  src/planet/settlement_roads.cpp
  src/planet/bridges.cpp
  src/planet/village_layout.cpp
  src/planet/collision.cpp
  src/planet/civilization.cpp
  src/planet/peoples.cpp
  src/planet/alien_parts.cpp
  src/planet/site_obstacles.cpp
  src/world/address.cpp
  src/world/gate_state.cpp
  src/world/resources.cpp
  src/world/contracts.cpp
  src/world/trade.cpp
  src/world/quest.cpp
  src/world/probe_scan.cpp
  src/world/wormholes.cpp
  src/game/progress.cpp
  src/game/world_naming.cpp
  src/game/training.cpp
  src/scan/probes.cpp
  src/world/arch_mesh.cpp
  src/planet/city_parts.cpp
  src/build/prefabs.cpp
  src/build/parcel.cpp
  src/build/placement.cpp
  src/game/savegame.cpp
  src/game/save_state.cpp
  src/game/settings.cpp
  src/game/bookmarks.cpp
  src/game/scanner.cpp
  src/game/gate_ring.cpp
  src/game/gate_tunnel.cpp
  src/game/builder.cpp
  src/game/gathering.cpp
  src/game/black_hole_fall.cpp
  src/game/menu.cpp
  src/game/hyperdrive.cpp
  src/core/paths.cpp
  src/core/thread_priority.cpp
  src/core/disk_cache.cpp
  src/core/json.cpp
  src/model/names.cpp
  src/model/gltf.cpp
  src/model/tangents.cpp
  src/model/prefab_text.cpp
  src/model/auto_colliders.cpp
  src/model/model_catalog.cpp
  src/model/coarser.cpp
  src/model/choose.cpp
  src/model/compose.cpp
  src/model/site_dressing.cpp
  src/model/build_catalog.cpp
  src/model/build_dress.cpp
  src/model/draw_list.cpp
  ${CMAKE_BINARY_DIR}/generated/build_catalog_data.cpp
  src/game/model_preview.cpp
  src/render/ship_mesh.cpp
  src/render/alien_meshes.cpp
  src/render/alien_folk.cpp
  src/render/ship_modern.cpp
  src/render/ship_classic.cpp
  src/render/ship_runic.cpp
  src/audio/synth.cpp
  src/net/protocol.cpp
  src/net/interpolator.cpp)
target_include_directories(wx_core PUBLIC src)
if(WIN32)
  # CommandLineToArgvW, for the arguments in UTF-8 (core/paths.h).
  target_link_libraries(wx_core PUBLIC shell32)
endif()

# Decoding of the models' pictures: PNG always, JPEG when libjpeg is there. No graphics dependency, but
# kept out of wx_core so that the server needs neither library.
find_package(PkgConfig REQUIRED)
pkg_check_modules(PNG IMPORTED_TARGET libpng)
pkg_check_modules(JPEG IMPORTED_TARGET libjpeg)
if(PNG_FOUND)
  add_library(wx_image STATIC src/image/image_decode.cpp)
  target_include_directories(wx_image PUBLIC src)
  target_link_libraries(wx_image PUBLIC PkgConfig::PNG)
  if(JPEG_FOUND)
    target_link_libraries(wx_image PUBLIC PkgConfig::JPEG)
    target_compile_definitions(wx_image PUBLIC WX_HAVE_JPEG=1)
  else()
    message(STATUS "libjpeg not found: JPEG textures disabled")
  endif()

  # The model checker: reads a model file or a folder as the game does and says what it found.
  add_executable(wx_model_check tools/model_check.cpp)
  target_link_libraries(wx_model_check PRIVATE wx_core wx_image)
elseif(WX_BUILD_GAME)
  message(FATAL_ERROR "The game needs libpng (Debian, Ubuntu: libpng-dev)")
else()
  message(STATUS "libpng not found: the model checker and the picture tests are left out")
endif()

add_library(wx_net STATIC
  src/net/socket_os.cpp
  src/net/transport.cpp
  src/net/client.cpp
  src/game/net_session.cpp)
target_link_libraries(wx_net PUBLIC wx_core Threads::Threads)
if(WIN32)
  target_link_libraries(wx_net PUBLIC ws2_32)
endif()

if(WX_BUILD_GAME)
  pkg_check_modules(GLFW REQUIRED IMPORTED_TARGET glfw3)
  pkg_check_modules(EPOXY REQUIRED IMPORTED_TARGET epoxy)
  add_executable(wormhole
    src/render/gl_util.cpp
    src/render/text.cpp
    src/ui/hud_style.cpp
    src/render/starfield.cpp
    src/render/planet_renderer.cpp
    src/render/far_galaxies.cpp
    src/render/nebula_renderer.cpp
    src/render/black_hole.cpp
    src/render/ship_renderer.cpp
    src/render/cockpit_renderer.cpp
    src/render/cockpit_mesh.cpp
    src/render/cockpit_runic.cpp
    src/render/ground_textures.cpp
    src/render/texture_synth.cpp
    src/render/site_renderer.cpp
    src/render/settlement_renderer.cpp
    src/render/bridge_mesh.cpp
    src/render/bridge_renderer.cpp
    src/render/water_lights.cpp
    src/render/gate_renderer.cpp
    src/render/gate_textures.cpp
    src/render/crowd_renderer.cpp
    src/render/figure_mesh.cpp
    src/render/figure_assets.cpp
    src/render/figure_pose.cpp
    src/render/traffic_renderer.cpp
    src/render/alien_renderer.cpp
    src/render/plaza_life_renderer.cpp
    src/render/tree_impostors.cpp
    src/render/wild_life_renderer.cpp
    src/render/prop_models.cpp
    src/render/effects_renderer.cpp
    src/render/ripple_renderer.cpp
    src/render/scan_renderer.cpp
    src/render/arch_meshes.cpp
    src/render/build_renderer.cpp
    src/render/resource_renderer.cpp
    src/render/shadow_map.cpp
    src/render/post_effects.cpp
    src/render/environment.cpp
    src/render/model_gpu.cpp
    src/render/model_renderer.cpp
    src/audio/output.cpp
    src/game/app.cpp
    src/game/game_blackhole.cpp
    src/game/game_bookmarks.cpp
    src/game/game_build.cpp
    src/game/game_contracts.cpp
    src/game/game_trade.cpp
    src/game/game_drive.cpp
    src/game/game_flight.cpp
    src/game/game_foot.cpp
    src/game/game_gate.cpp
    src/game/game_gather.cpp
    src/game/game_hud.cpp
    src/game/game_input.cpp
    src/game/game_menu.cpp
    src/game/game_naming.cpp
    src/game/game_training.cpp
    src/game/game_wild.cpp
    src/game/game_water.cpp
  src/game/game_afloat.cpp
    src/game/game_settlements.cpp
    src/game/game_bridges.cpp
    src/game/game_net.cpp
    src/game/game_progress.cpp
    src/game/game_probes.cpp
    src/game/game_render.cpp
    src/game/game_save.cpp
    src/game/game_scan.cpp
    src/game/game_scenes.cpp
    src/game/game_world.cpp
    src/game/post_shaders.cpp
    src/game/bookmarks_view.cpp
    src/game/scanner_view.cpp
    src/game/menu_view.cpp
    src/game/net_session_view.cpp
    src/game/world_naming_view.cpp
    src/game/training_view.cpp
    src/game/main.cpp)
  target_link_libraries(wormhole PRIVATE wx_net wx_image PkgConfig::GLFW PkgConfig::EPOXY Threads::Threads ${CMAKE_DL_LIBS})
  if(WIN32)
    target_link_libraries(wormhole PRIVATE winmm)
  endif()
endif()

enable_testing()
add_executable(test_black_hole tests/test_black_hole.cpp)
target_link_libraries(test_black_hole PRIVATE wx_core)
add_test(NAME black_hole COMMAND test_black_hole)
add_executable(test_black_hole_fall tests/test_black_hole_fall.cpp)
target_link_libraries(test_black_hole_fall PRIVATE wx_core)
add_test(NAME black_hole_fall COMMAND test_black_hole_fall)
add_executable(test_generation tests/test_generation.cpp)
target_link_libraries(test_generation PRIVATE wx_core)
add_test(NAME generation COMMAND test_generation)
add_executable(test_wading tests/test_wading.cpp)
target_link_libraries(test_wading PRIVATE wx_core)
add_test(NAME wading COMMAND test_wading)
add_executable(test_ship_rest tests/test_ship_rest.cpp)
target_link_libraries(test_ship_rest PRIVATE wx_core)
add_test(NAME ship_rest COMMAND test_ship_rest)
add_executable(test_called_flight tests/test_called_flight.cpp)
target_link_libraries(test_called_flight PRIVATE wx_core)
add_test(NAME called_flight COMMAND test_called_flight)

add_executable(test_audio tests/test_audio.cpp)
target_link_libraries(test_audio PRIVATE wx_core)
add_test(NAME audio COMMAND test_audio)
add_executable(test_collision tests/test_collision.cpp)
target_link_libraries(test_collision PRIVATE wx_core)
add_test(NAME collision COMMAND test_collision)
add_executable(test_savegame tests/test_savegame.cpp)
target_link_libraries(test_savegame PRIVATE wx_core)
add_test(NAME savegame COMMAND test_savegame)
add_executable(test_save_state tests/test_save_state.cpp)
target_link_libraries(test_save_state PRIVATE wx_core)
add_test(NAME save_state COMMAND test_save_state)
add_executable(test_disk_cache tests/test_disk_cache.cpp)
target_link_libraries(test_disk_cache PRIVATE wx_core Threads::Threads)
add_test(NAME disk_cache COMMAND test_disk_cache)
add_executable(test_settings tests/test_settings.cpp)
target_link_libraries(test_settings PRIVATE wx_core)
add_test(NAME settings COMMAND test_settings)
add_executable(test_ship_design tests/test_ship_design.cpp)
target_link_libraries(test_ship_design PRIVATE wx_core)
add_test(NAME ship_design COMMAND test_ship_design)
add_executable(test_figure tests/test_figure.cpp src/render/figure_mesh.cpp src/render/figure_pose.cpp src/render/figure_assets.cpp)
target_include_directories(test_figure PRIVATE src)
target_compile_definitions(test_figure PRIVATE WX_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(test_figure PRIVATE wx_core)
add_test(NAME figure COMMAND test_figure)
add_executable(test_props tests/test_props.cpp src/render/prop_models.cpp src/render/figure_assets.cpp)
target_include_directories(test_props PRIVATE src)
target_compile_definitions(test_props PRIVATE WX_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
target_link_libraries(test_props PRIVATE wx_core)
add_test(NAME props COMMAND test_props)

add_executable(test_address tests/test_address.cpp)
target_link_libraries(test_address PRIVATE wx_core)
add_test(NAME address COMMAND test_address)

add_executable(test_probes tests/test_probes.cpp)
target_link_libraries(test_probes PRIVATE wx_core)
add_test(NAME probes COMMAND test_probes)
add_executable(test_scanner tests/test_scanner.cpp)
target_link_libraries(test_scanner PRIVATE wx_core)
add_test(NAME scanner COMMAND test_scanner)
add_executable(test_gate tests/test_gate.cpp)
target_link_libraries(test_gate PRIVATE wx_core)
add_test(NAME gate COMMAND test_gate)
add_executable(test_menu tests/test_menu.cpp)
target_link_libraries(test_menu PRIVATE wx_core)
add_test(NAME menu COMMAND test_menu)
add_executable(test_hyperdrive tests/test_hyperdrive.cpp)
target_link_libraries(test_hyperdrive PRIVATE wx_core)
add_test(NAME hyperdrive COMMAND test_hyperdrive)

add_executable(test_resources tests/test_resources.cpp)
target_link_libraries(test_resources PRIVATE wx_core)
add_test(NAME resources COMMAND test_resources)

add_executable(test_coarser tests/test_coarser.cpp)
target_link_libraries(test_coarser PRIVATE wx_core)
add_test(NAME coarser COMMAND test_coarser)

add_executable(test_wild_cover tests/test_wild_cover.cpp)
target_link_libraries(test_wild_cover PRIVATE wx_core)
add_test(NAME wild_cover COMMAND test_wild_cover)
add_executable(test_flora_fauna tests/test_flora_fauna.cpp)
target_link_libraries(test_flora_fauna PRIVATE wx_core)
add_test(NAME flora_fauna COMMAND test_flora_fauna)

add_executable(test_gathering tests/test_gathering.cpp)
target_link_libraries(test_gathering PRIVATE wx_core)
add_test(NAME gathering COMMAND test_gathering)

add_executable(test_build tests/test_build.cpp)
target_link_libraries(test_build PRIVATE wx_core)
add_test(NAME build COMMAND test_build)
add_executable(test_builder tests/test_builder.cpp)
target_link_libraries(test_builder PRIVATE wx_core)
add_test(NAME builder COMMAND test_builder)

add_executable(test_real_stars tests/test_real_stars.cpp)
target_link_libraries(test_real_stars PRIVATE wx_core)
add_test(NAME real_stars COMMAND test_real_stars)
add_executable(test_path_stars tests/test_path_stars.cpp)
target_link_libraries(test_path_stars PRIVATE wx_core)
add_test(NAME path_stars COMMAND test_path_stars)

add_executable(test_spin tests/test_spin.cpp)
target_link_libraries(test_spin PRIVATE wx_core)
add_test(NAME spin COMMAND test_spin)
add_executable(test_world_clock tests/test_world_clock.cpp)
target_link_libraries(test_world_clock PRIVATE wx_core)
add_test(NAME world_clock COMMAND test_world_clock)

add_executable(test_bookmarks tests/test_bookmarks.cpp)
target_link_libraries(test_bookmarks PRIVATE wx_core)
add_test(NAME bookmarks COMMAND test_bookmarks)

add_executable(test_world_naming tests/test_world_naming.cpp)
target_link_libraries(test_world_naming PRIVATE wx_core)
add_test(NAME world_naming COMMAND test_world_naming)

add_executable(test_training tests/test_training.cpp)
target_link_libraries(test_training PRIVATE wx_core)
add_test(NAME training COMMAND test_training)

add_executable(test_input_focus tests/test_input_focus.cpp)
target_link_libraries(test_input_focus PRIVATE wx_core)
add_test(NAME input_focus COMMAND test_input_focus)

add_executable(test_frame_pacer tests/test_frame_pacer.cpp)
target_link_libraries(test_frame_pacer PRIVATE wx_core)
add_test(NAME frame_pacer COMMAND test_frame_pacer)

add_executable(test_json tests/test_json.cpp)
target_link_libraries(test_json PRIVATE wx_core)
add_test(NAME json COMMAND test_json)
if(PNG_FOUND)
  add_executable(test_image tests/test_image.cpp)
  target_link_libraries(test_image PRIVATE wx_image PkgConfig::PNG)
  add_test(NAME image COMMAND test_image)
  add_executable(test_gltf tests/test_gltf.cpp)
  target_compile_definitions(test_gltf PRIVATE WX_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures/models" WX_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
  target_link_libraries(test_gltf PRIVATE wx_core wx_image PkgConfig::PNG)
  add_test(NAME gltf COMMAND test_gltf)
  add_executable(test_model_catalog tests/test_model_catalog.cpp)
  target_compile_definitions(test_model_catalog PRIVATE WX_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures/models" WX_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets")
  target_link_libraries(test_model_catalog PRIVATE wx_core wx_image)
  add_test(NAME model_catalog COMMAND test_model_catalog)
endif()
add_executable(test_model_choice tests/test_model_choice.cpp)
target_link_libraries(test_model_choice PRIVATE wx_core)
add_test(NAME model_choice COMMAND test_model_choice)
add_executable(test_site_dressing tests/test_site_dressing.cpp)
target_link_libraries(test_site_dressing PRIVATE wx_core)
add_test(NAME site_dressing COMMAND test_site_dressing)
add_executable(test_model_preview tests/test_model_preview.cpp)
target_link_libraries(test_model_preview PRIVATE wx_core)
add_test(NAME model_preview COMMAND test_model_preview)
add_executable(test_draw_list tests/test_draw_list.cpp)
target_link_libraries(test_draw_list PRIVATE wx_core)
add_test(NAME draw_list COMMAND test_draw_list)

add_executable(test_era_cities tests/test_era_cities.cpp)
target_link_libraries(test_era_cities PRIVATE wx_core)
add_test(NAME era_cities COMMAND test_era_cities)
add_executable(test_peoples tests/test_peoples.cpp)
target_link_libraries(test_peoples PRIVATE wx_core)
add_test(NAME peoples COMMAND test_peoples)
add_executable(test_settlements tests/test_settlements.cpp)
target_link_libraries(test_settlements PRIVATE wx_core)
add_test(NAME settlements COMMAND test_settlements)
add_executable(test_contracts tests/test_contracts.cpp)
target_link_libraries(test_contracts PRIVATE wx_core)
add_test(NAME contracts COMMAND test_contracts)
add_executable(test_trade tests/test_trade.cpp)
target_link_libraries(test_trade PRIVATE wx_core)
add_test(NAME trade COMMAND test_trade)
add_executable(test_quest tests/test_quest.cpp)
target_link_libraries(test_quest PRIVATE wx_core)
add_test(NAME quest COMMAND test_quest)

if(WX_BUILD_SERVER)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)
  add_library(wx_server STATIC
    src/server/world_store.cpp
    src/server/server.cpp)
  target_link_libraries(wx_server PUBLIC wx_net PkgConfig::SQLITE3)

  add_executable(wormhole-server src/server/main.cpp)
  target_link_libraries(wormhole-server PRIVATE wx_server)

  add_executable(test_net tests/test_net.cpp)
  target_link_libraries(test_net PRIVATE wx_server)
  add_test(NAME net COMMAND test_net)
  add_executable(test_net_session tests/test_net_session.cpp)
  target_link_libraries(test_net_session PRIVATE wx_server)
  add_test(NAME net_session COMMAND test_net_session)
endif()

# The game itself, run hidden and muted for a moment from the title menu and in a few scenes, quitting
# while the world is still being made in the background: each run must end cleanly, its threads, its
# background work and what it put on the graphics card all put away.
if(WX_BUILD_GAME AND WX_SMOKE_TESTS)
  foreach(scene title city settlement lake)
    set(smoke_args --hidden --mute --screenshot-at 1 --screenshot ${CMAKE_CURRENT_BINARY_DIR}/smoke_${scene}.ppm)
    if(NOT scene STREQUAL "title")
      list(APPEND smoke_args --scene ${scene})
    endif()
    add_test(NAME smoke_exit_${scene} COMMAND wormhole ${smoke_args})
    set_tests_properties(smoke_exit_${scene} PROPERTIES RUN_SERIAL TRUE TIMEOUT 300)
  endforeach()
endif()
