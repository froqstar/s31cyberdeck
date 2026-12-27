cmake_minimum_required(VERSION 3.14)
project(cyberdeck_sim C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

get_filename_component(SIM_DIR ${CMAKE_CURRENT_LIST_DIR} ABSOLUTE)
get_filename_component(PROJ_DIR ${SIM_DIR}/.. ABSOLUTE)
set(FW_DIR ${PROJ_DIR}/firmware)
set(MAIN_DIR ${FW_DIR}/main)
set(LVGL_DIR ${FW_DIR}/managed_components/lvgl__lvgl)
set(LIBSSH_MIRROR ${FW_DIR}/managed_components/david-cermak__libssh/libssh-mirror)
set(LIBSSH_BUILD ${SIM_DIR}/libssh-build)
set(LIBSSH_LIB ${LIBSSH_BUILD}/src/libssh.a)

if(NOT EXISTS ${LIBSSH_LIB})
    message(FATAL_ERROR
        "libssh.a not found at ${LIBSSH_LIB}.\n"
        "Build it first (see build.sh / README.md):\n"
        "  cmake -S ${LIBSSH_MIRROR} -B ${LIBSSH_BUILD} -DCMAKE_BUILD_TYPE=Release "
        "-DBUILD_SHARED_LIBS=OFF -DWITH_TESTS=OFF -DWITH_EXAMPLES=OFF\n"
        "  cmake --build ${LIBSSH_BUILD}")
endif()

# ---------- LVGL (native build via its own CMake) ----------
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
set(LV_USE_FIND_PACKAGE OFF CACHE BOOL "" FORCE)
set(LV_USE_PKG_CONFIG OFF CACHE BOOL "" FORCE)
set(LV_FETCH_DEPENDENCIES OFF CACHE BOOL "" FORCE)
set(LV_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
set(LV_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(LV_BUILD_CONF_PATH ${SIM_DIR}/lv_conf.h CACHE STRING "" FORCE)
add_subdirectory(${LVGL_DIR} ${CMAKE_CURRENT_BINARY_DIR}/lvgl)

# ---------- SDL2 (only the interactive cyberdeck_sim needs it; the headless
# cyberdeck_sim_ui renders to PPM without it) ----------
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 sdl2)

# ---------- compile-time host config (localhost) ----------
# The firmware discovers hosts at runtime from tailnet peers; the sim has no
# tailnet, so main_sim.c registers this one host via sshm_set_hosts(). SIM_KEY
# is the test key the uistub sshkey shim imports for in-memory pubkey auth.
set(SIM_HOST_NAME "localhost" CACHE STRING "sim: host display name")
set(SIM_HOST_ADDR "127.0.0.1" CACHE STRING "sim: host address")
set(SIM_HOST_PORT 22 CACHE STRING "sim: host port")
set(SIM_HOST_USER "froqstar" CACHE STRING "sim: ssh user")
set(SIM_KEY "$ENV{HOME}/.ssh/cyberdeck_sim_test" CACHE STRING "sim: test key for in-memory pubkey auth")
configure_file(${SIM_DIR}/sim_config.h.in ${CMAKE_BINARY_DIR}/sim_config.h @ONLY)

# Headless SSH-terminal sim: compiles the real sshmgr.c, which now needs the
# sshkey stub + esp_err.h, so it pulls in the uistub stub layer as well.
# SDL2 is optional: it only drives the interactive window; --selftest is
# headless, so the target builds without it (SIM_NO_SDL guards main_sim.c).
add_executable(cyberdeck_sim
    ${MAIN_DIR}/sshmgr.c
    ${MAIN_DIR}/perf.c
    ${MAIN_DIR}/term.c
    ${MAIN_DIR}/fonts/spleen12.c
    ${MAIN_DIR}/fonts/spleen14.c
    ${MAIN_DIR}/fonts/spleen16.c
    ${MAIN_DIR}/fonts/spleen18.c
    ${MAIN_DIR}/fonts/spleen20.c
    ${SIM_DIR}/shim/shim.c
    ${SIM_DIR}/uistub/stub.c
    ${SIM_DIR}/main_sim.c
)

target_include_directories(cyberdeck_sim PRIVATE
    ${SIM_DIR}/shim
    ${SIM_DIR}/uistub
    ${SIM_DIR}
    ${MAIN_DIR}
    ${LIBSSH_MIRROR}/include
    ${LIBSSH_BUILD}/include
)

target_compile_definitions(cyberdeck_sim PRIVATE
    LV_CONF_INCLUDE_SIMPLE
)
if(NOT SDL2_FOUND)
    target_compile_definitions(cyberdeck_sim PRIVATE SIM_NO_SDL)
endif()

# Force-include the generated host config into every translation unit.
target_compile_options(cyberdeck_sim PRIVATE -include ${CMAKE_BINARY_DIR}/sim_config.h)

target_link_libraries(cyberdeck_sim PRIVATE
    lvgl
    ${LIBSSH_LIB}
    ${SDL2_LIBRARIES}
    crypto ssl z pthread m
)

# ---------- headless UI render harness (real ui.c, stubbed peripherals) ----------
add_executable(cyberdeck_sim_ui
    ${MAIN_DIR}/ui.c
    ${MAIN_DIR}/sshmgr.c
    ${MAIN_DIR}/perf.c
    ${MAIN_DIR}/term.c
    ${MAIN_DIR}/fonts/spleen12.c
    ${MAIN_DIR}/fonts/spleen14.c
    ${MAIN_DIR}/fonts/spleen16.c
    ${MAIN_DIR}/fonts/spleen18.c
    ${MAIN_DIR}/fonts/spleen20.c
    ${MAIN_DIR}/fonts/mdi.c
    ${MAIN_DIR}/fonts/mdi_big.c
    ${SIM_DIR}/shim/shim.c
    ${SIM_DIR}/uistub/stub.c
    ${SIM_DIR}/main_ui_sim.c
)

target_include_directories(cyberdeck_sim_ui PRIVATE
    ${SIM_DIR}/uistub
    ${SIM_DIR}/shim
    ${SIM_DIR}
    ${MAIN_DIR}
    ${LIBSSH_MIRROR}/include
    ${LIBSSH_BUILD}/include
)

target_compile_definitions(cyberdeck_sim_ui PRIVATE
    LV_CONF_INCLUDE_SIMPLE
)

target_compile_options(cyberdeck_sim_ui PRIVATE -include ${CMAKE_BINARY_DIR}/sim_config.h)

target_link_libraries(cyberdeck_sim_ui PRIVATE
    lvgl
    ${LIBSSH_LIB}
    crypto ssl z pthread m
)