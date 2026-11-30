# MkKit: the shared tool kit of the MealKit suite (look, widgets, language, window shell). Tools and the editor copy a tag into
# third_party/mkkit (tools/vendor.ps1) and add it with add_subdirectory.
cmake_minimum_required(VERSION 3.25)
project(mkkit VERSION 0.1.0 LANGUAGES CXX)

add_library(mkkit INTERFACE)
target_include_directories(mkkit INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(mkkit INTERFACE cxx_std_20)
