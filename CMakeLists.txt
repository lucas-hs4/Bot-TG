cmake_minimum_required(VERSION 3.21)

project(tgbot VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc imgcodecs highgui)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Tesseract CONFIG REQUIRED)

add_executable(tgbot
    src/main.cpp
    src/core/Logger.cpp
    src/core/Randomizer.cpp
    src/core/AdbController.cpp
    src/core/ConfigLoader.cpp
    src/core/CliOptions.cpp
    src/core/StatusTracker.cpp
    src/core/RunAudit.cpp
    src/vision/ScreenDetector.cpp
    src/vision/TesseractOcrEngine.cpp
    src/vision/ImageUtils.cpp
    src/vision/BattlePerception.cpp
    src/vision/BattleInspector.cpp
    src/vision/ScreenReader.cpp
    src/fsm/RoutineDef.cpp
    src/fsm/StateMachine.cpp
    src/fsm/AutoCombatHandler.cpp
    src/fsm/TacticalCombatHandler.cpp
    src/tactical/KnowledgeBase.cpp
    src/tactical/GameState.cpp
    src/tactical/BattleSimulator.cpp
    src/tactical/CombatPlanner.cpp
    src/tactical/CombatRecorder.cpp
    src/tactical/TeamOptimizer.cpp
    src/tactical/TacticalGeometry.cpp
)

target_include_directories(tgbot PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(tgbot PRIVATE
    opencv_core
    opencv_imgproc
    opencv_imgcodecs
    opencv_highgui
    nlohmann_json::nlohmann_json
    Tesseract::libtesseract
    winhttp
)

if(MSVC)
    target_compile_options(tgbot PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(tgbot PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()


add_executable(tgbot_gui WIN32
    src/gui/main_gui.cpp
    src/gui/ProcessRunner.cpp
    src/gui/app.rc
)

target_include_directories(tgbot_gui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(tgbot_gui PRIVATE
    user32
    gdi32
    dwmapi
    shell32
    uxtheme
)

if(MSVC)
    target_compile_options(tgbot_gui PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(tgbot_gui PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
endif()

add_executable(tgbot_tests
    tests/test_main.cpp
    tests/test_run_audit.cpp
    tests/test_battle_simulator.cpp
    tests/test_combat_planner.cpp
    tests/test_combat_recorder.cpp
    tests/test_team_optimizer.cpp
    tests/test_tactical_combat_handler.cpp
    src/core/RunAudit.cpp
    src/core/Logger.cpp
    src/core/ConfigLoader.cpp
    src/tactical/KnowledgeBase.cpp
    src/tactical/GameState.cpp
    src/tactical/BattleSimulator.cpp
    src/tactical/CombatPlanner.cpp
    src/tactical/CombatRecorder.cpp
    src/tactical/TeamOptimizer.cpp
    src/tactical/TacticalGeometry.cpp
)

target_include_directories(tgbot_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(tgbot_tests PRIVATE
    opencv_core
    opencv_imgcodecs
    nlohmann_json::nlohmann_json
)

if(MSVC)
    target_compile_options(tgbot_tests PRIVATE /W4 /permissive- /utf-8)
    target_compile_definitions(tgbot_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()