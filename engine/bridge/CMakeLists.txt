# Python extension module "_openttd": the OpenTTD engine, driven from Python. Built by OpenTTD's CMake with OPTION_PYTHON_MODULE=ON (see engine/patches), from this directory next to the prepared OpenTTD tree
if(NOT CMAKE_POSITION_INDEPENDENT_CODE)
    message(FATAL_ERROR "OPTION_PYTHON_MODULE needs -DCMAKE_POSITION_INDEPENDENT_CODE=ON: OpenTTD is linked into a shared module")
endif()
find_package(Python 3.12 COMPONENTS Interpreter Development.Module Development.SABIModule REQUIRED)
execute_process(
    COMMAND "${Python_EXECUTABLE}" -m nanobind --cmake_dir
    OUTPUT_STRIP_TRAILING_WHITESPACE
    OUTPUT_VARIABLE nanobind_ROOT
)
find_package(nanobind CONFIG REQUIRED)

# bindings for the whole AI API, generated from the Squirrel glue that OpenTTD generates
set(AI_API_DIR ${CMAKE_BINARY_DIR}/generated/script/api/ai)
set(API_GENERATED ${CMAKE_CURRENT_BINARY_DIR}/api_generated.cpp)
add_custom_command(OUTPUT ${API_GENERATED}
    COMMAND "${Python_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/gen_bindings.py ${AI_API_DIR} ${API_GENERATED}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/gen_bindings.py ${AI_API_DIR}/ai_includes.hpp
    COMMENT "Generating Python bindings for the AI API"
)

# MSVC: use OpenTTD's C runtime (static /MT with a -static vcpkg triplet) for our module and nanobind's library too, or they don't link together
get_target_property(PYTTD_MSVC_RUNTIME openttd_lib MSVC_RUNTIME_LIBRARY)
if(PYTTD_MSVC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${PYTTD_MSVC_RUNTIME}")
endif()

# one stable-ABI (abi3) module serves every Python version from 3.12 on
nanobind_add_module(_openttd NB_STATIC STABLE_ABI
    agent.cpp
    api_bind.cpp
    ${API_GENERATED}
    engine.cpp
    module.cpp
    obs.cpp
    recorder.cpp
    commands.cpp
)
target_include_directories(_openttd PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(_openttd PRIVATE openttd_lib)
# also the data files the normal openttd target copies next to the binary (AI/GS API compat scripts, languages, base set)
add_dependencies(_openttd find_version script_ai_includes ai_compat_files gs_compat_files language_files baseset_files)

# the stub AI that agent companies run; the AI scanner finds it next to the binary
file(COPY ${CMAKE_CURRENT_SOURCE_DIR}/ai/PyAgent DESTINATION ${CMAKE_BINARY_DIR}/ai)

# wheel layout (component pyttd_engine): the module, and next to it data/ laid out as OpenTTD expects next to its binary. The engine runs with data/openttd as argv[0]
install(TARGETS _openttd DESTINATION pyttd_engine COMPONENT pyttd_engine)
install(DIRECTORY ${CMAKE_BINARY_DIR}/ai/ DESTINATION pyttd_engine/data/ai COMPONENT pyttd_engine
    FILES_MATCHING PATTERN "compat_*.nut" PATTERN "PyAgent/*"
    PATTERN "regression" EXCLUDE PATTERN "stationlist" EXCLUDE)
install(DIRECTORY ${CMAKE_BINARY_DIR}/game/ DESTINATION pyttd_engine/data/game COMPONENT pyttd_engine
    FILES_MATCHING PATTERN "compat_*.nut")
# English only: OpenTTD falls back to it whatever the system locale
install(FILES ${CMAKE_BINARY_DIR}/lang/english.lng DESTINATION pyttd_engine/data/lang COMPONENT pyttd_engine)
install(DIRECTORY ${CMAKE_BINARY_DIR}/baseset/ DESTINATION pyttd_engine/data/baseset COMPONENT pyttd_engine
    FILES_MATCHING PATTERN "*.grf" PATTERN "*.obm" PATTERN "*.obs")
# OpenGFX, the free base graphics, which tools/prepare.py puts into the source tree
file(GLOB OPENGFX ${CMAKE_SOURCE_DIR}/media/baseset/opengfx-*.tar)
if(NOT OPENGFX)
    message(FATAL_ERROR "OpenGFX is missing from media/baseset: run engine/tools/prepare.py")
endif()
install(FILES ${OPENGFX} DESTINATION pyttd_engine/data/baseset COMPONENT pyttd_engine)
