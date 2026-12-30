cmake_minimum_required(VERSION 3.21)

project(DigimonVoiceStutterFix)

set(CMAKE_CXX_STANDARD 20)

include(cmake/CPM.cmake)

CPMAddPackage(
  NAME DSCSModLoader
  GITHUB_REPOSITORY "SydMontague/DSCSModLoader"
  GIT_TAG "33f18ca2e3112648ffa31633517c5b1da4d8501c"
  DOWNLOAD_ONLY YES
)

add_library(DigimonVoiceStutterFix SHARED
  "${CMAKE_CURRENT_LIST_DIR}/DigimonVoiceStutterFix.cpp"
)

target_include_directories(DigimonVoiceStutterFix PRIVATE "${DSCSModLoader_SOURCE_DIR}/include")