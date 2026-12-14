# lmsim: scenario runner for the simulation profile (see README.md here).
# Built only with LORAMESHER_SIM, next to the tests, because it reuses the
# multi-node test fixture and GoogleTest.

add_executable(lmsim
    main.cpp
    runner.cpp
    scenario.cpp
)

target_include_directories(lmsim PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/test
)

target_link_libraries(lmsim PRIVATE
    loramesher_lib
    gtest
    gmock
)
