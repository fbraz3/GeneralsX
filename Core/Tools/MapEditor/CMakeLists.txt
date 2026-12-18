# GeneralsX @feature fbraz 12/08/2026 Qt 6 WorldBuilder (MapEditor) ported from gzhneo/Game.
# MapEditorModel, MapEditorCore, MapTool and MapEditorTests are game-engine-free (except core_compression).
# MapEditor (Qt 6 Widgets + Svg) loads libMapEditorEngine at runtime via QLibrary.

add_library(MapEditorModel STATIC
	Model/ByteIO.cpp
	Model/ByteIO.h
	Model/Chunk.cpp
	Model/Chunk.h
	Model/CompressionCodec.cpp
	Model/CompressionCodec.h
	Model/Map.h
	Model/MapDump.cpp
	Model/MapDump.h
	Model/MapFile.cpp
	Model/MapFile.h
	Model/MapIO.cpp
	Model/MapIO.h
)
target_include_directories(MapEditorModel PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(MapEditorModel PRIVATE
	${CMAKE_SOURCE_DIR}/Core/Libraries/Source/Lib/Include
	${CMAKE_SOURCE_DIR}/Core/Libraries/Source/Compression
)
target_link_libraries(MapEditorModel PRIVATE core_compression deps_utility)
set_target_properties(MapEditorModel PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_compile_options(MapEditorModel PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>)

add_library(MapEditorCore STATIC
	Core/AreaCommands.cpp
	Core/AreaCommands.h
	Core/BuildListCommands.cpp
	Core/BuildListCommands.h
	Core/CliffTexture.cpp
	Core/CliffTexture.h
	Core/Contours.cpp
	Core/Contours.h
	Core/Fairness.cpp
	Core/Fairness.h
	Core/GameLaunch.cpp
	Core/GameLaunch.h
	Core/GraphicsLevels.cpp
	Core/GraphicsLevels.h
	Core/HeightImage.cpp
	Core/HeightImage.h
	Core/HeightShapes.cpp
	Core/HeightShapes.h
	Core/History.cpp
	Core/History.h
	Core/LayerCommands.cpp
	Core/LayerCommands.h
	Core/MapCheck.cpp
	Core/MapCheck.h
	Core/MapCompare.cpp
	Core/MapCompare.h
	Core/MapPreview.cpp
	Core/MapPreview.h
	Core/MapSettingsCommands.cpp
	Core/MapSettingsCommands.h
	Core/MapSize.cpp
	Core/MapSize.h
	Core/ObjectCommands.cpp
	Core/ObjectCommands.h
	Core/ParticleIni.cpp
	Core/ParticleIni.h
	Core/PlacementCommands.cpp
	Core/PlacementCommands.h
	Core/RoadCommands.cpp
	Core/RoadCommands.h
	Core/ScriptCommands.cpp
	Core/ScriptCommands.h
	Core/ScriptExchange.cpp
	Core/ScriptExchange.h
	Core/SelectionTools.cpp
	Core/SelectionTools.h
	Core/SidesCommands.cpp
	Core/SidesCommands.h
	Core/References.cpp
	Core/References.h
	Core/Slope.cpp
	Core/Symmetry.cpp
	Core/Symmetry.h
	Core/Slope.h
	Core/TerrainCommands.cpp
	Core/TerrainCommands.h
	Core/TextureBlend.cpp
	Core/TextureBlend.h
	Core/TextureCommands.cpp
	Core/TextureCommands.h
	Core/WaypointCommands.cpp
	Core/WaypointCommands.h
	Core/WaterLook.cpp
	Core/WaterLook.h
)
target_link_libraries(MapEditorCore PUBLIC MapEditorModel)
set_target_properties(MapEditorCore PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_compile_options(MapEditorCore PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4> $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra>)

add_executable(MapTool Cli/MapTool.cpp)
target_link_libraries(MapTool PRIVATE MapEditorModel)
set_target_properties(MapTool PROPERTIES
	CXX_STANDARD 20
	CXX_STANDARD_REQUIRED ON
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Core"
)

add_executable(MapEditorTests Tests/MapEditorTests.cpp)
target_link_libraries(MapEditorTests PRIVATE MapEditorCore)
set_target_properties(MapEditorTests PROPERTIES
	CXX_STANDARD 20
	CXX_STANDARD_REQUIRED ON
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Core"
)

option(RTS_BUILD_MAPEDITOR_APP "Build the Qt 6 MapEditor GUI application" ON)
if(RTS_BUILD_MAPEDITOR_APP)
	if(APPLE)
		list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew" "/usr/local")
	endif()
	find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)

	set(EDITORCOMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../EditorCommon")
	add_library(EditorCommon STATIC
		${EDITORCOMMON_DIR}/Icons.cpp
		${EDITORCOMMON_DIR}/Icons.h
		${EDITORCOMMON_DIR}/Language.cpp
		${EDITORCOMMON_DIR}/Language.h
		${EDITORCOMMON_DIR}/SelfTest.h
		${EDITORCOMMON_DIR}/Theme.cpp
		${EDITORCOMMON_DIR}/Theme.h
		${EDITORCOMMON_DIR}/Widgets.cpp
		${EDITORCOMMON_DIR}/Widgets.h
	)
	target_include_directories(EditorCommon PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/..")
	target_link_libraries(EditorCommon PUBLIC Qt6::Widgets Qt6::Svg)
	set_target_properties(EditorCommon PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
	target_compile_options(EditorCommon PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

	add_executable(MapEditor WIN32
		App/AppState.cpp
		App/AppState.h
		App/DemoMap.cpp
		App/DemoMap.h
		App/EngineClient.cpp
		App/EngineClient.h
		App/Icons.h
		App/Language.h
		App/main.cpp
		App/MainWindow.cpp
		App/MainWindowCommandNames.cpp
		App/MainWindowFiles.cpp
		App/MainWindowMenus.cpp
		App/MainWindowPreferences.cpp
		App/MainWindowStart.cpp
		App/MainWindowView3D.cpp
		App/MainWindowViewer.cpp
		App/MainWindow.h
		App/MainWindowParts.h
		App/ParticleCurves.h
		App/SunDial.h
		App/MainWindowAreas.cpp
		App/MainWindowBuildList.cpp
		App/MainWindowCamera.cpp
		App/MainWindowCatalog.cpp
		App/MainWindowCompare.cpp
		App/MainWindowDisplay.cpp
		App/MainWindowEdit.cpp
		App/MainWindowProps.cpp
		App/MainWindowLayers.cpp
		App/MainWindowMapSize.cpp
		App/MainWindowPalette.cpp
		App/MainWindowParticles.cpp
		App/MainWindowPlacement.cpp
		App/MainWindowPoster.cpp
		App/MainWindowHistory.cpp
		App/MainWindowSearch.cpp
		App/MainWindowFairness.cpp
		App/MainWindowHelp.cpp
		App/MainWindowSymmetry.cpp
		App/MainWindowPrefabs.cpp
		App/MainWindowProblems.cpp
		App/MainWindowRoads.cpp
		App/MainWindowScripts.cpp
		App/MainWindowSession.cpp
		App/MainWindowSettings.cpp
		App/MainWindowShortcuts.cpp
		App/MainWindowSides.cpp
		App/MainWindowSound.cpp
		App/MainWindowTerrain.cpp
		App/MainWindowTextures.cpp
		App/MainWindowPathing.cpp
		App/MainWindowShapes.cpp
		App/MainWindowTools.cpp
		App/MainWindowWater.cpp
		App/MainWindowWaypoints.cpp
		App/MapImage.cpp
		App/MapImage.h
		App/MapOverview.cpp
		App/MapOverview.h
		App/MiniMap.cpp
		App/MiniMap.h
		App/Overlay3D.cpp
		App/Overlay3D.h
		App/Theme.h
		App/ToolEvent.h
		App/Viewport3D.cpp
		App/Viewport3D.h
		App/Common.cpp
		App/Common.h
		App/EditorContext.h
		App/ScriptCatalog.cpp
		App/ScriptCatalog.h
		App/SelfTest.h
		App/Windows/FairnessWindow.cpp
		App/Windows/FairnessWindow.h
		App/Windows/HelpWindow.cpp
		App/Windows/HelpWindow.h
		App/Windows/HistoryWindow.cpp
		App/Windows/HistoryWindow.h
		App/Windows/MapSettingsWindow.cpp
		App/Windows/MapSettingsWindow.h
		App/Windows/ParticlesWindow.cpp
		App/Windows/ParticlesWindow.h
		App/Windows/ScriptsWindow.cpp
		App/Windows/ScriptsWindow.h
		App/Windows/SearchWindow.cpp
		App/Windows/SearchWindow.h
		App/Windows/SidesWindow.cpp
		App/Windows/SidesWindow.h
		App/Windows/SymmetryDialog.cpp
		App/Windows/SymmetryDialog.h
		App/Windows/TextListModel.h
		App/SelfTests/AreasTests.cpp
		App/SelfTests/BuildListTests.cpp
		App/SelfTests/CameraTests.cpp
		App/SelfTests/CatalogTests.cpp
		App/SelfTests/CompareTests.cpp
		App/SelfTests/DisplayTests.cpp
		App/SelfTests/EditTests.cpp
		App/SelfTests/FairnessTests.cpp
		App/SelfTests/HelpTests.cpp
		App/SelfTests/HistoryTests.cpp
		App/SelfTests/LayersTests.cpp
		App/SelfTests/MapSizeTests.cpp
		App/SelfTests/ParticlesTests.cpp
		App/SelfTests/PlacementTests.cpp
		App/SelfTests/PosterTests.cpp
		App/SelfTests/PrefabsTests.cpp
		App/SelfTests/ProblemsTests.cpp
		App/SelfTests/RoadsTests.cpp
		App/SelfTests/ScriptsTests.cpp
		App/SelfTests/SearchTests.cpp
		App/SelfTests/SessionTests.cpp
		App/SelfTests/SettingsTests.cpp
		App/SelfTests/ShortcutsTests.cpp
		App/SelfTests/SidesTests.cpp
		App/SelfTests/SoundTests.cpp
		App/SelfTests/SymmetryTests.cpp
		App/SelfTests/TerrainTests.cpp
		App/SelfTests/ToolsTests.cpp
		App/SelfTests/WaterTests.cpp
		App/SelfTests/WaypointsTests.cpp
		App/Widgets.h
		App/Resources/MapEditor.qrc
	)
	set_target_properties(MapEditor PROPERTIES
		OUTPUT_NAME "WorldBuilderX"
		AUTORCC ON
		AUTOMOC ON
		AUTOMOC_PATH_PREFIX ON
		CXX_STANDARD 20
		CXX_STANDARD_REQUIRED ON
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Core"
	)
	if(UNIX AND NOT APPLE)
		# GeneralsX @build Mr. Meeseeks 18/12/2026 Resolve colocated shared libraries via $ORIGIN on Linux even when built inside Docker (/work).
		set_target_properties(MapEditor PROPERTIES
			BUILD_RPATH "$ORIGIN"
			INSTALL_RPATH "$ORIGIN"
		)
	endif()
	target_link_libraries(MapEditor PRIVATE MapEditorCore EditorCommon Qt6::Widgets Qt6::Svg $<$<PLATFORM_ID:Windows>:dwmapi>)
	target_compile_options(MapEditor PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

	if(WIN32)
		set(_mapeditor_plugins
			Qt6::QWindowsIntegrationPlugin platforms
			Qt6::QModernWindowsStylePlugin styles
			Qt6::QWindowsVistaStylePlugin styles
			Qt6::QSvgPlugin imageformats
			Qt6::QSvgIconPlugin iconengines)
		while(_mapeditor_plugins)
			list(POP_FRONT _mapeditor_plugins _plugin _folder)
			if(TARGET ${_plugin})
				add_custom_command(TARGET MapEditor POST_BUILD
					COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:MapEditor>/${_folder}"
					COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${_plugin}>" "$<TARGET_FILE_DIR:MapEditor>/${_folder}/"
					VERBATIM)
			endif()
		endwhile()
	endif()
endif()

option(RTS_BUILD_MAPEDITOR_ENGINE "Build MapEditorEngine 3D shared library" ON)
if(RTS_BUILD_MAPEDITOR_ENGINE AND TARGET z_gameenginedevice)
	# GeneralsX @build Mr. Meeseeks 18/12/2026 Use the shared stb target from cmake/stb.cmake (vcpkg or FetchContent) for Flatpak compatibility.
	add_library(MapEditorEngine SHARED
		Engine/EditorAudio.h
		Engine/EngineApi.h
		Engine/EngineCatalog.cpp
		Engine/EngineInternal.h
		Engine/EngineMolds.cpp
		Engine/EngineScripts.cpp
		Engine/EngineObjects.cpp
		Engine/EngineOverlay.cpp
		Engine/EngineParticles.cpp
		Engine/EnginePreview.cpp
		Engine/EngineTerrain.cpp
		Engine/EngineStart.cpp
		Engine/EngineTextures.cpp
		Engine/EngineView.cpp
		Engine/EngineWindows.cpp
		Engine/MemoryStream.h
		${CMAKE_SOURCE_DIR}/Core/GameEngine/Source/Common/System/GameMemory.cpp
	)
	target_compile_definitions(MapEditorEngine PRIVATE MAPEDITOR_ENGINE_BUILD GAMEMEMORY_SYSTEM_NEW_OPERATORS)
	target_include_directories(MapEditorEngine PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_SOURCE_DIR}/GeneralsMD/Code/Libraries/Source/WWVegas/WW3D2
		${CMAKE_SOURCE_DIR}/GeneralsMD/Code/Libraries/Source/WWVegas/WWMath
		${CMAKE_SOURCE_DIR}/GeneralsMD/Code/Libraries/Source/WWVegas/WWLib
		${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas
		${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WW3D2
		${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WWMath
		${CMAKE_SOURCE_DIR}/Core/Libraries/Source/WWVegas/WWLib
		${CMAKE_SOURCE_DIR}/Core/GameEngine/Include/Precompiled
	)
	set_target_properties(MapEditorEngine PROPERTIES
		CXX_STANDARD 20
		CXX_STANDARD_REQUIRED ON
		LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Core"
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Core"
	)
	if(UNIX AND NOT APPLE)
		# GeneralsX @build Mr. Meeseeks 18/12/2026 Allow libMapEditorEngine.so to locate SDL3/DXVK/GameSpy dependencies relative to $ORIGIN, bind internal static library symbols symbolically (-Bsymbolic), and hide static symbols from Qt 6 runtime libs.
		set_target_properties(MapEditorEngine PROPERTIES
			BUILD_RPATH "$ORIGIN:$ORIGIN/..:$ORIGIN/../_deps/sdl3-build:$ORIGIN/../_deps/sdl3_image-build:$ORIGIN/../_deps/dxvk-src/lib"
			INSTALL_RPATH "$ORIGIN"
		)
		target_link_options(MapEditorEngine PRIVATE -Wl,-Bsymbolic -Wl,--exclude-libs,ALL)
	endif()
	target_link_libraries(MapEditorEngine PRIVATE
		core_profile_legacy
		d3dx8
		z_gameengine
		z_gameenginedevice
		zi_always
		stb
	)
	if(SAGE_USE_SDL3)
		target_link_libraries(MapEditorEngine PRIVATE sdl3lib)
	endif()
	if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
		target_link_libraries(MapEditorEngine PRIVATE gx_d3d8to9)
		target_compile_definitions(MapEditorEngine PRIVATE GX_COMPAT_D3D9=1)
	endif()
	if(WIN32)
		target_link_libraries(MapEditorEngine PRIVATE winmm imm32 dxguid)
	endif()
	if(TARGET MapEditor)
		add_dependencies(MapEditor MapEditorEngine)
	endif()
endif()
