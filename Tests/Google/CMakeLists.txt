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
    Core/GeneralsX/Drivers/D3D8FormatUtilsTest.cpp
    Core/GeneralsX/Drivers/D3D8FrontendTest.cpp
    Core/GeneralsX/Drivers/D3D8ShaderIRTest.cpp
    Core/GeneralsX/Drivers/D3D8VertexLayoutTest.cpp
    Core/GeneralsX/Drivers/D3D11DriverTest.cpp
    Core/GeneralsX/Drivers/DynamicResolutionControllerTest.cpp
    Core/GeneralsX/Drivers/GpuSelectionTest.cpp
    Core/GeneralsX/Drivers/GraphicsDriverFactoryTest.cpp
    Core/GeneralsX/Drivers/MetalDriverTest.cpp
    Core/GeneralsX/Drivers/OpenGLDriverTest.cpp
    Core/GeneralsX/Drivers/VulkanDriverTest.cpp
    Core/GeneralsX/Drivers/WebGLDriverTest.cpp
    $<$<NOT:$<BOOL:${SAGE_GFX_WEBGL2}>>:${CMAKE_SOURCE_DIR}/Core/GeneralsX/Drivers/Graphics/WebGL/Source/WebGLShaders.cpp>
)
set_property(TARGET graphics_driver_test PROPERTY CXX_STANDARD 20)
target_include_directories(graphics_driver_test PRIVATE
    ${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WWLib
    $<$<BOOL:${SAGE_GFX_D3D11}>:${CMAKE_SOURCE_DIR}/Core/GeneralsX/Drivers/Graphics/D3D11/Include>
    $<$<BOOL:${SAGE_GFX_METAL}>:${CMAKE_SOURCE_DIR}/Core/GeneralsX/Drivers/Graphics/Metal/Include>
    $<$<BOOL:${SAGE_GFX_OPENGL}>:${CMAKE_SOURCE_DIR}/Core/GeneralsX/Drivers/Graphics/OpenGL/Include>
    $<$<BOOL:${SAGE_GFX_VULKAN}>:${CMAKE_SOURCE_DIR}/Core/GeneralsX/Drivers/Graphics/Vulkan/Include>
    ${CMAKE_SOURCE_DIR}/Core/GeneralsX/Drivers/Graphics/WebGL/Include
)
target_link_libraries(graphics_driver_test PRIVATE
    core_config
    corei_graphics_driver_public
    core_gfx_d3d8_frontend
    d3d8_headers
    GTest::gtest
    GTest::gtest_main
)
add_test(NAME graphics_driver_test COMMAND graphics_driver_test)
