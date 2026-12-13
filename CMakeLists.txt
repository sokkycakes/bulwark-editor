cmake_minimum_required(VERSION 3.20)
project(bulwark-editor C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(WIN32)
	add_compile_definitions(BW_NO_DLOPEN=1 _CRT_SECURE_NO_WARNINGS)
	add_compile_options("SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/bw_win32_compat.h")
endif()

find_package(Threads REQUIRED)

set(BW_ENGINE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/bulwark-engine")
set(BW_GODOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/godot")

# Standalone headless subset of Bulwark Engine common + scene libraries
set(BW_COMMON_SOURCES
	"${BW_ENGINE_DIR}/src/common/common.c"
	"${BW_ENGINE_DIR}/src/common/animgraph.c"
	"${BW_ENGINE_DIR}/src/common/bsptool.c"
	"${BW_ENGINE_DIR}/src/common/cmd.c"
	"${BW_ENGINE_DIR}/src/common/cmd_compat.c"
	"${BW_ENGINE_DIR}/src/common/cmd_extra.c"
	"${BW_ENGINE_DIR}/src/common/cvar.c"
	"${BW_ENGINE_DIR}/src/common/digest.c"
	"${BW_ENGINE_DIR}/src/common/fs.c"
	"${BW_ENGINE_DIR}/src/common/ftew.c"
	"${BW_ENGINE_DIR}/src/common/infoblob.c"
	"${BW_ENGINE_DIR}/src/common/json.c"
	"${BW_ENGINE_DIR}/src/common/keyvalues.c"
	"${BW_ENGINE_DIR}/src/common/manifest.c"
	"${BW_ENGINE_DIR}/src/common/plugin.c"
	"${BW_ENGINE_DIR}/src/common/pmove.c"
	"${BW_ENGINE_DIR}/src/common/skel.c"
	"${BW_ENGINE_DIR}/src/common/studio.c"
	"${BW_ENGINE_DIR}/src/common/stb_image_impl.c"
	"${BW_ENGINE_DIR}/src/common/terrain.c"
	"${BW_ENGINE_DIR}/src/common/vbsp.c"
	"${BW_ENGINE_DIR}/src/common/voxel.c"
	"${BW_ENGINE_DIR}/src/common/worker.c"
)

set(BW_SCENE_SOURCES
	"${BW_ENGINE_DIR}/src/scene/scene.c"
	"${BW_ENGINE_DIR}/src/scene/scene_ents.c"
	"${BW_ENGINE_DIR}/src/scene/scene_prefab.c"
)

add_library(bwcommon_min STATIC ${BW_COMMON_SOURCES})
target_include_directories(bwcommon_min PUBLIC
	"${BW_ENGINE_DIR}/src"
	"${BW_ENGINE_DIR}/src/common"
)
target_compile_definitions(bwcommon_min PUBLIC
	BW_SOURCE_DATADIR="${BW_ENGINE_DIR}/data"
	BW_HEADLESS=1
)
if(WIN32)
	target_link_libraries(bwcommon_min PUBLIC m Threads::Threads)
else()
	target_link_libraries(bwcommon_min PUBLIC m Threads::Threads ${CMAKE_DL_LIBS})
endif()

add_library(bwscene_min STATIC ${BW_SCENE_SOURCES})
target_include_directories(bwscene_min PUBLIC
	"${BW_ENGINE_DIR}/src"
	"${BW_ENGINE_DIR}/src/common"
	"${BW_ENGINE_DIR}/src/scene"
)
target_link_libraries(bwscene_min PUBLIC bwcommon_min)

# Bulwark Editor core native library
add_library(bweditor_core STATIC
	src/bw_bmap.c
	src/bw_bake.c
	src/bw_animgraph.c
	src/bw_particle.c
	src/bw_vfs_model.c
	src/bw_rpc.c
)
target_include_directories(bweditor_core PUBLIC
	"${CMAKE_CURRENT_SOURCE_DIR}/src"
	"${BW_ENGINE_DIR}/src"
	"${BW_ENGINE_DIR}/src/common"
	"${BW_ENGINE_DIR}/src/scene"
)
target_link_libraries(bweditor_core PUBLIC bwscene_min bwcommon_min m Threads::Threads)
if(WIN32)
	target_link_libraries(bweditor_core PUBLIC ws2_32)
endif()

# Godot 4.5 C GDExtension shared library (libbweditor.so / libbweditor.dll)
add_library(bweditor SHARED
	src/gdext_bw_native.c
)
set_target_properties(bweditor PROPERTIES
	PREFIX "lib"
	OUTPUT_NAME "bweditor"
)
target_include_directories(bweditor PRIVATE
	"${BW_GODOT_DIR}"
	"${CMAKE_CURRENT_SOURCE_DIR}/src"
	"${BW_ENGINE_DIR}/src"
)
target_link_libraries(bweditor PRIVATE bweditor_core m Threads::Threads)

# Headless world compiler CLI
add_executable(bwbake
	src/bwbake_main.c
)
target_link_libraries(bwbake PRIVATE bweditor_core m Threads::Threads)

# Standalone Bulwark Editor SDK launcher + CLI
add_executable(bulwark-editor
	src/editor_main.c
)
target_link_libraries(bulwark-editor PRIVATE bweditor_core m Threads::Threads)

# Stage 1 C unit & integration tests
enable_testing()

add_executable(test_stage1
	tests/test_stage1.c
)
target_link_libraries(test_stage1 PRIVATE bweditor_core m Threads::Threads)

if(MINGW)
	foreach(tgt IN ITEMS bweditor bwbake bulwark-editor test_stage1)
		target_link_options(${tgt} PRIVATE -static-libgcc -static -lpthread)
	endforeach()
endif()

add_test(NAME stage1_c_unit COMMAND test_stage1)
add_test(NAME stage1_cli_help COMMAND bulwark-editor --help)
add_test(NAME stage1_list_games
	COMMAND bulwark-editor --list-games -basedir "${BW_ENGINE_DIR}/tests/scene/data")
