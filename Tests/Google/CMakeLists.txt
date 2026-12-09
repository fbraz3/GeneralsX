add_subdirectory(Dependencies)
add_subdirectory(Core)

if(RTS_BUILD_ZEROHOUR)
    add_executable(z_googletest)
    target_link_libraries(z_googletest PRIVATE
        corei_googletest
        z_gameenginedevice
        z_wwaudio
        zi_always
    )
    add_test(NAME z_googletest COMMAND z_googletest)
endif()

if(RTS_BUILD_GENERALS)
    add_executable(g_googletest)
    target_link_libraries(g_googletest PRIVATE
        corei_googletest
        g_gameenginedevice
        g_wwaudio
        gi_always
    )
    add_test(NAME g_googletest COMMAND g_googletest)
endif()

# Standalone cross-platform graphics driver factory test (free of Windows-only WWAudio)
add_executable(graphics_driver_test
    Core/Drivers/GraphicsDriverFactoryTest.cpp
)
target_link_libraries(graphics_driver_test PRIVATE
    core_config
    corei_graphics_driver_public
    GTest::gtest
    GTest::gtest_main
)
add_test(NAME graphics_driver_test COMMAND graphics_driver_test)
