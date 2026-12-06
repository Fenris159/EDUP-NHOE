cmake_minimum_required(VERSION 3.20)
if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.3" CACHE STRING "Minimum macOS deployment target")
endif()
project(edup_nhoe_mac VERSION 0.14.0 LANGUAGES CXX OBJCXX)
if(NOT APPLE)
  message(FATAL_ERROR "Build the native companion with Xcode on macOS.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
add_executable(ed_macos_haptics MACOSX_BUNDLE main.mm)
target_include_directories(ed_macos_haptics PRIVATE ../include)
target_compile_options(ed_macos_haptics PRIVATE -Wall -Wextra -Wpedantic -Werror -fobjc-arc
  "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/..=.")
target_link_libraries(ed_macos_haptics PRIVATE "-framework AppKit" "-framework Foundation"
  "-framework GameController" "-framework CoreHaptics")
set_target_properties(ed_macos_haptics PROPERTIES OUTPUT_NAME ed-macos-haptics
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist")
get_filename_component(ED_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
add_custom_command(TARGET ed_macos_haptics POST_BUILD
  COMMAND ${CMAKE_COMMAND}
    "-DSOURCE_DIR=${ED_ROOT}"
    "-DBINARY_FILE=$<TARGET_FILE:ed_macos_haptics>"
    "-DOUTPUT_FILE=${CMAKE_BINARY_DIR}/ed-macos-haptics.provenance.json"
    -P "${ED_ROOT}/cmake/write_provenance.cmake"
  COMMENT "Recording link provenance for ed_macos_haptics")
enable_testing()
add_test(NAME mac_companion_selftest COMMAND "$<TARGET_FILE:ed_macos_haptics>" --self-test)
add_executable(mac_controller_check_verification ../verification/mac_controller_check.cpp)
target_include_directories(mac_controller_check_verification PRIVATE ../include)
target_compile_options(mac_controller_check_verification PRIVATE -Wall -Wextra -Wpedantic -Werror)
add_test(NAME mac_controller_check COMMAND mac_controller_check_verification)
