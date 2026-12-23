project(beerocks_agent VERSION ${prplmesh_VERSION})
message("${BoldWhite}Preparing ${BoldGreen}${PROJECT_NAME}${BoldWhite} for the ${BoldGreen}${TARGET_PLATFORM}${BoldWhite} platform${ColourReset}")

# Set the base path for the current module
set(MODULE_PATH ${CMAKE_CURRENT_LIST_DIR})

file(GLOB beerocks_agent_sources
    ${MODULE_PATH}/backhaul_manager/*.c*
    # This code should be moved to BPL
    # [TASK] Move link metric related classes to BPL #910
    ${MODULE_PATH}/link_metrics/*.c*
    ${MODULE_PATH}/platform_manager/*.c*
    ${MODULE_PATH}/helpers/*.c*
    ${MODULE_PATH}/helpers/link_metrics/*.c*
    ${MODULE_PATH}/tasks/*.c*
    ${MODULE_PATH}/traffic_separation/*.c*
    ${MODULE_PATH}/gate/*.c*
    ${MODULE_PATH}/nbapi/*.c*
    ${MODULE_PATH}/*.c*
    ${MODULE_PATH}/dpp/dpp_relay_client.cpp
)

if (ENABLE_NBAPI)
    add_subdirectory("nbapi")
endif()

if (USE_PRPLMESH_WHM)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DUSE_PRPLMESH_WHM ${WBAPI_SOCK}")
    list(APPEND LIBS wbapi)
    list(APPEND beerocks_agent_sources ${MODULE_PATH}/dpp/dpp_relay_bus_whm.cpp)
endif()

# UGW
if (TARGET_PLATFORM STREQUAL "ugw")

    # UGW ugwhelper library
    add_library(ugwhelper SHARED IMPORTED)
    set_target_properties(ugwhelper PROPERTIES
        IMPORTED_LOCATION "${PLATFORM_STAGING_DIR}/usr/lib/libugwhelper.so"
    )

    # Platform specific libraries
    list(APPEND LIBS ugwhelper)

endif()

add_executable(${PROJECT_NAME} ${beerocks_agent_sources})
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(${PROJECT_NAME} PROPERTIES LINK_FLAGS "-Wl,-z,defs")
target_link_libraries(${PROJECT_NAME} rt dl bcl btl tlvf elpp btlvf bwl bpl nbapi multi_vendor mapfcommon ${LIBS})

if (ENABLE_NBAPI)
    # Include AMBIORIX in the build
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DENABLE_NBAPI ${UBUS_SOCK}")
    find_package(amxc REQUIRED)
    find_package(amxd REQUIRED)
    find_package(amxp REQUIRED)
    find_package(libamxrt REQUIRED)
    target_link_libraries(${PROJECT_NAME} amxc amxd amxp libamxrt)
endif()

# Install
install(TARGETS ${PROJECT_NAME} DESTINATION ${CMAKE_INSTALL_BINDIR})

# Tests
if (BUILD_TESTS)
    set(TEST_PROJECT_NAME ${PROJECT_NAME}_unit_tests)
    set(unit_tests_sources
        unit_tests/agent_dm_test.cpp
        unit_tests/agent_info_publisher_test.cpp
        ${MODULE_PATH}/agent_dm.cpp
        ${MODULE_PATH}/agent_info_publisher.cpp
        helpers/unit_tests/fronthaul_bss_teardown_test.cpp
        gate/unit_tests/gate_test.cpp
        unit_tests/ap_mld_configuration_test.cpp
        tasks/unit_tests/mld_unit_utils_test.cpp
        tasks/unit_tests/bsta_bssid_utils_test.cpp
        traffic_separation/unit_tests/traffic_separation_utils_test.cpp
        backhaul_manager/unit_tests/dpp_enrollee_keystore_test.cpp
        ${MODULE_PATH}/backhaul_manager/dpp_enrollee_keystore.cpp
        # Built in so that the fchmod/fsync wrappers below also reach SecureFile.
        ${CMAKE_SOURCE_DIR}/common/beerocks/bcl/source/beerocks_secure_file.cpp
        backhaul_manager/unit_tests/dpp_enrollee_channel_pair_test.cpp
        ${MODULE_PATH}/backhaul_manager/dpp_enrollee_channel_pair.cpp
        backhaul_manager/unit_tests/dpp_cce_targets_test.cpp
        ${MODULE_PATH}/backhaul_manager/dpp_cce_targets.cpp
        backhaul_manager/unit_tests/dpp_enrollee_chirp_campaign_test.cpp
        ${MODULE_PATH}/backhaul_manager/dpp_enrollee_chirp_campaign.cpp
        tasks/unit_tests/dpp_relay_frames_test.cpp
        ${MODULE_PATH}/tasks/dpp_relay_frames.cpp
        tasks/unit_tests/dpp_agent_task_test.cpp
        ${MODULE_PATH}/tasks/dpp_agent_task.cpp
        tasks/unit_tests/dpp_cce_forward_test.cpp
        dpp/unit_tests/dpp_relay_client_test.cpp
        ${MODULE_PATH}/dpp/dpp_relay_client.cpp
        ${MODULE_PATH}/gate/1905_beacon_query_to_vs.cpp
        ${MODULE_PATH}/gate/vs_beacon_response_to_1905.cpp
    )
    add_executable(${TEST_PROJECT_NAME}
        ${unit_tests_sources}
    )
    if (COVERAGE)
        set_target_properties(${TEST_PROJECT_NAME} PROPERTIES COMPILE_FLAGS "--coverage -fPIC -O0")
        set_target_properties(${TEST_PROJECT_NAME} PROPERTIES LINK_FLAGS "--coverage")
    endif()
    target_include_directories(${TEST_PROJECT_NAME}
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/gate
            ${CMAKE_SOURCE_DIR}/common/beerocks/bwl/include
            ${CMAKE_SOURCE_DIR}/framework/platform/nbapi/include
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    )
    target_link_libraries(${TEST_PROJECT_NAME} bcl btlvf tlvf mapfcommon bwl bpl nbapi)
    # Deterministic key-store I/O faults, including when tests run as root.
    # Keep wrappers in the test executable only; preserve coverage LINK_FLAGS.
    set_property(TARGET ${TEST_PROJECT_NAME} APPEND_STRING PROPERTY LINK_FLAGS
        " -Wl,--wrap=fchmod -Wl,--wrap=fsync")
    target_link_libraries(${TEST_PROJECT_NAME} gtest_main)
    install(TARGETS ${TEST_PROJECT_NAME} DESTINATION tests)
    add_test(NAME ${TEST_PROJECT_NAME} COMMAND $<TARGET_FILE:${TEST_PROJECT_NAME}>)

    # --- AFC agent channel preference / static non-operable channel logic ---
    set(afc_agent_test_name afc_channel_preference_unit_tests)
    add_executable(${afc_agent_test_name}
        ${MODULE_PATH}/unit_tests/afc_channel_preference_test.cpp
        ${MODULE_PATH}/afc_channel_preference.cpp
        ${MODULE_PATH}/tlvf_utils.cpp
        ${MODULE_PATH}/agent_db.cpp
    )
    if (COVERAGE)
        set_target_properties(${afc_agent_test_name} PROPERTIES COMPILE_FLAGS "--coverage -fPIC -O0")
        set_target_properties(${afc_agent_test_name} PROPERTIES LINK_FLAGS "--coverage")
    endif()
    target_include_directories(${afc_agent_test_name}
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_SOURCE_DIR}/common/beerocks/bwl/include
    )
    target_link_libraries(${afc_agent_test_name} bcl btlvf tlvf bpl elpp gtest_main)
    install(TARGETS ${afc_agent_test_name} DESTINATION tests)
    add_test(NAME ${afc_agent_test_name} COMMAND $<TARGET_FILE:${afc_agent_test_name}>)
endif()

add_subdirectory("tasks/unit_tests")
