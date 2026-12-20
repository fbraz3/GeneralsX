# Core GameEngine code needs a game to compile, so g_googletest and z_googletest compile these sources.
set(COREI_GOOGLETEST_SRC
    GoogleTestMain.cpp
    Drivers/D3D8FormatUtilsTest.cpp
    Drivers/D3D8FrontendTest.cpp
    Drivers/D3D8ShaderIRTest.cpp
    Drivers/D3D8VertexLayoutTest.cpp
    Drivers/D3D11DriverTest.cpp
    Drivers/GpuSelectionTest.cpp
    Drivers/GraphicsDriverFactoryTest.cpp
    Drivers/MetalDriverTest.cpp
    Drivers/OpenGLDriverTest.cpp
    Drivers/VulkanDriverTest.cpp
    GameEngine/Common/AsciiStringTest.cpp
    GameEngine/Common/BIGFileSystemTest.cpp
    GameEngine/Common/FileSystemTest.cpp
    GameEngine/Common/FileSystemTestFixture.h
    GameEngine/Common/AuthoredGameplayTimingTest.cpp
    GameEngine/Common/FixedSimulationProfileTest.cpp
    GameEngine/Common/FrameRateLimitTest.cpp
    GameEngine/Common/INITest.cpp
    GameEngine/Common/ReplayChecksumTimingTest.cpp
    GameEngine/Common/SimulationTimingTest.cpp
    GameEngine/Common/VisualTimingTest.cpp
    GameEngine/Common/XferUnicodeStringTest.cpp
    GameEngine/GameClient/DisplayStringDummyTest.cpp
    GameEngine/GameNetwork/ConnectionTest.cpp
    GameEngine/GameNetwork/LANDiscoveryPeersTest.cpp
    GameEngineDevice/StdDevice/Common/StdLocalFileSystemTest.cpp
    Libraries/Compression/CompressionManagerTest.cpp
    Libraries/WWVegas/WW3D2/TextureAtlasTest.cpp
    Libraries/WWVegas/WW3D2/hlod_test.cpp
    Libraries/WWVegas/WW3D2/soundrobj_test.cpp
    Libraries/WWVegas/WWMath/WWMathCalls.h
    Libraries/WWVegas/WWMath/WWMathDumps.h
    Libraries/WWVegas/WWMath/WWMathKeys.h
    Libraries/WWVegas/WWMath/WWMathTest.cpp
    Libraries/WWVegas/WWMath/WWMathTestCase.h
)

add_library(corei_googletest INTERFACE)

target_sources(corei_googletest INTERFACE ${COREI_GOOGLETEST_SRC})
if(SAGE_USE_MINIAUDIO AND RTS_BUILD_OPTION_FFMPEG AND NOT EMSCRIPTEN)
    target_sources(corei_googletest INTERFACE GameEngineDevice/MiniAudioMusicStreamTest.cpp)
    target_include_directories(corei_googletest INTERFACE
        ${CMAKE_SOURCE_DIR}/Core/Drivers/Audio/Miniaudio/Include
    )
    target_link_libraries(corei_googletest INTERFACE
        miniaudio_lib
    )
endif()

if(SAGE_GFX_D3D11)
    target_include_directories(corei_googletest INTERFACE
        ${CMAKE_SOURCE_DIR}/Core/Drivers/Graphics/D3D11/Include
    )
endif()

if(SAGE_GFX_METAL)
    target_include_directories(corei_googletest INTERFACE
        ${CMAKE_SOURCE_DIR}/Core/Drivers/Graphics/Metal/Include
    )
endif()

if(SAGE_GFX_OPENGL)
    target_include_directories(corei_googletest INTERFACE
        ${CMAKE_SOURCE_DIR}/Core/Drivers/Graphics/OpenGL/Include
    )
endif()

if(SAGE_GFX_VULKAN)
    target_include_directories(corei_googletest INTERFACE
        ${CMAKE_SOURCE_DIR}/Core/Drivers/Graphics/Vulkan/Include
    )
endif()

target_link_libraries(corei_googletest INTERFACE
    comctl32
    core_gfx_d3d8_frontend
    d3d8_headers
    depsi_googletest
    GTest::gtest
    imm32
    vfw32
    winmm
)
