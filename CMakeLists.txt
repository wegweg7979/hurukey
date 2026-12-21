cmake_minimum_required(VERSION 3.21)
# The DSP core and CLI build with the Makefile; this project is the window:
# a Qt6/QML app in src/gui over the same C core and the shared mmap file.
project(hurukey-gui VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(HURUVERB_GLUE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../huruverb/glue")
if(DEFINED ENV{HURUVERB_GLUE_DIR})
  set(HURUVERB_GLUE_DIR "$ENV{HURUVERB_GLUE_DIR}")
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)
include(GNUInstallDirs)
option(HURUKEY_BUILD_TESTS "Build the Qt test suites" ON)
if(HURUKEY_BUILD_TESTS)
  find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

add_library(hurukey_gui_core STATIC
  src/hurukey_dsp.c
  src/hurukey_shared.c
  ${HURUVERB_GLUE_DIR}/glue_shared.c
  ${HURUVERB_GLUE_DIR}/glue_spectrum.c
  src/gui/synthmodel.cpp src/gui/synthmodel.h
  src/gui/midiinput.cpp src/gui/midiinput.h
  src/gui/theme.cpp src/gui/theme.h)
target_include_directories(hurukey_gui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/gui ${CMAKE_CURRENT_SOURCE_DIR}/src ${HURUVERB_GLUE_DIR})
target_link_libraries(hurukey_gui_core PUBLIC Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 m)
target_compile_options(hurukey_gui_core PUBLIC -Wall -Wextra)
target_compile_definitions(hurukey_gui_core PUBLIC HURUKEY_SOURCE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\")

qt_add_executable(hurukey-gui src/gui/main.cpp)
target_link_libraries(hurukey-gui PRIVATE hurukey_gui_core)
target_compile_definitions(hurukey-gui PRIVATE HURUKEY_GUI_VERSION=\"${PROJECT_VERSION}\")

set(qml_files Main.qml Knob.qml)
set(qml_sources "")
foreach(qml IN LISTS qml_files)
  set_source_files_properties(src/gui/${qml} PROPERTIES QT_RESOURCE_ALIAS ${qml})
  list(APPEND qml_sources src/gui/${qml})
endforeach()
qt_add_qml_module(hurukey-gui
  URI HuruKey
  VERSION 1.0
  RESOURCE_PREFIX /qt/qml
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/HuruKey
  QML_FILES ${qml_sources})

install(TARGETS hurukey-gui RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES pkgbuild/hurukey-gui.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES pkgbuild/hurukey-gui.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)

if(HURUKEY_BUILD_TESTS)
enable_testing()
add_executable(hurukey_gui_tests tests/gui_tests.cpp)
target_link_libraries(hurukey_gui_tests PRIVATE hurukey_gui_core Qt6::Test)
add_test(NAME hurukey_gui_tests COMMAND hurukey_gui_tests)
set_tests_properties(hurukey_gui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(hurukey_qml_wiring_tests tests/qml_wiring_tests.cpp)
target_link_libraries(hurukey_qml_wiring_tests PRIVATE hurukey_gui_core Qt6::Test Qt6::Quick)
target_compile_definitions(hurukey_qml_wiring_tests PRIVATE HURUKEY_SOURCE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\")
add_test(NAME hurukey_qml_wiring_tests COMMAND hurukey_qml_wiring_tests)
set_tests_properties(hurukey_qml_wiring_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Real ALSA sequencer round trip (self-skips when /dev/snd/seq is absent).
add_executable(hurukey_midi_tests tests/midi_tests.cpp)
target_link_libraries(hurukey_midi_tests PRIVATE hurukey_gui_core Qt6::Test)
add_test(NAME hurukey_midi_tests COMMAND hurukey_midi_tests)
set_tests_properties(hurukey_midi_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
