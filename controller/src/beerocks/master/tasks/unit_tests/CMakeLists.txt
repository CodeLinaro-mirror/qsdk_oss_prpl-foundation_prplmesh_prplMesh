# SPDX-License-Identifier: BSD-2-Clause-Patent
#
# SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
#
# This code is subject to the terms of the BSD+Patent license.
# See LICENSE file for more details.

if (BUILD_TESTS AND ENABLE_NBAPI)
    project(ieee1905_task_test VERSION ${prplmesh_VERSION})

    set(unit_tests_sources
        ${CMAKE_CURRENT_LIST_DIR}/ieee1905_task_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../../db/db.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../task.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../ieee1905_task.cpp
        ${CMAKE_SOURCE_DIR}/controller/nbapi/on_action.cpp
    )

    add_executable(${PROJECT_NAME}
        ${unit_tests_sources}
    )
    if (COVERAGE)
        set_target_properties(${PROJECT_NAME}
            PROPERTIES COMPILE_FLAGS "--coverage -fPIC -O0")
        set_target_properties(${PROJECT_NAME}
            PROPERTIES LINK_FLAGS "--coverage")
    endif()

    configure_file(
        ${CMAKE_CURRENT_LIST_DIR}/dataelements_network_device_test.odl.in
        ${CMAKE_CURRENT_BINARY_DIR}/dataelements_network_device_test.odl
        @ONLY
    )

    target_compile_definitions(${PROJECT_NAME}
        PRIVATE
            IEEE1905_ODL_PATH="${CMAKE_BINARY_DIR}/controller/nbapi/controller/odl/ieee1905.odl"
            DATAELEMENTS_NETWORK_DEVICE_TEST_ODL_PATH="${CMAKE_CURRENT_BINARY_DIR}/dataelements_network_device_test.odl"
    )

    target_link_libraries(${PROJECT_NAME}
        mapfcommon bpl bcl btl btlvf nbapi amxc amxd amxp libamxrt gtest_main gmock)
    target_link_options(${PROJECT_NAME}
        PRIVATE
            -Wl,--unresolved-symbols=ignore-all
    )
    target_include_directories(${PROJECT_NAME}
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/common/beerocks/btl/include
            ${CMAKE_SOURCE_DIR}/controller/nbapi
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master/db
    )

    install(TARGETS ${PROJECT_NAME} DESTINATION tests)
    add_test(NAME ${PROJECT_NAME} COMMAND $<TARGET_FILE:${PROJECT_NAME}>)

    add_executable(traffic_separation_event_test
        ${CMAKE_CURRENT_LIST_DIR}/traffic_separation_event_test.cpp
    )
    target_compile_definitions(traffic_separation_event_test
        PRIVATE
            CONTROLLER_ODL_PATH="${CMAKE_BINARY_DIR}/controller/nbapi/controller/odl/controller.odl"
    )
    target_link_libraries(traffic_separation_event_test
        mapfcommon bcl nbapi amxc amxd amxp libamxrt gtest_main)
    target_include_directories(traffic_separation_event_test
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
    )

    install(TARGETS traffic_separation_event_test DESTINATION tests)
    add_test(NAME traffic_separation_event_test
        COMMAND $<TARGET_FILE:traffic_separation_event_test>)

    # VAL-04 (STEP-06): Controller desired CCE state.
    add_executable(dpp_onboarding_task_test
        ${CMAKE_CURRENT_LIST_DIR}/dpp_onboarding_task_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../../db/db.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../task.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../dpp_onboarding_task.cpp
    )
    if (COVERAGE)
    target_compile_options(dpp_onboarding_task_test
        PRIVATE --coverage -fPIC -O0 -g)
    target_link_options(dpp_onboarding_task_test
        PRIVATE --coverage)
    endif()
    target_compile_definitions(dpp_onboarding_task_test
        PRIVATE
            IEEE1905_ODL_PATH="${CMAKE_BINARY_DIR}/controller/nbapi/controller/odl/ieee1905.odl"
    )
    target_link_libraries(dpp_onboarding_task_test
        mapfcommon bpl bcl btl btlvf nbapi amxc amxd amxp libamxrt gtest_main gmock)
    target_link_options(dpp_onboarding_task_test
        PRIVATE
            -Wl,--unresolved-symbols=ignore-all
    )
    target_include_directories(dpp_onboarding_task_test
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/common/beerocks/btl/include
            ${CMAKE_SOURCE_DIR}/controller/nbapi
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master/db
    )
    install(TARGETS dpp_onboarding_task_test DESTINATION tests)
    add_test(NAME dpp_onboarding_task_test COMMAND $<TARGET_FILE:dpp_onboarding_task_test>)

    # ProvisionedDPP URI import from the controller data model.
    add_executable(provisioned_dpp_event_test
        ${CMAKE_CURRENT_LIST_DIR}/provisioned_dpp_event_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../../db/db.cpp
        ${CMAKE_SOURCE_DIR}/controller/nbapi/on_action.cpp
    )
    target_compile_definitions(provisioned_dpp_event_test
        PRIVATE
            CONTROLLER_ODL_PATH="${CMAKE_BINARY_DIR}/controller/nbapi/controller/odl/controller.odl"
    )
    target_link_libraries(provisioned_dpp_event_test
        mapfcommon bpl bcl btl btlvf nbapi amxc amxd amxp libamxrt gtest_main gmock)
    # Like ieee1905_task_test: db.cpp's controller/son symbols stay unresolved; tests avoid them.
    target_link_options(provisioned_dpp_event_test
        PRIVATE
            -Wl,--unresolved-symbols=ignore-all
    )
    target_include_directories(provisioned_dpp_event_test
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/common/beerocks/btl/include
            ${CMAKE_SOURCE_DIR}/controller/nbapi
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master/db
    )
    install(TARGETS provisioned_dpp_event_test DESTINATION tests)
    add_test(NAME provisioned_dpp_event_test COMMAND $<TARGET_FILE:provisioned_dpp_event_test>)
    set(controller_task_unit_test_sources
        ${CMAKE_CURRENT_LIST_DIR}/controller_task_son_actions_stub.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../../db/db.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../../db/station.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../task.cpp
    )

    add_executable(layer3_path_setup_task_test
        ${controller_task_unit_test_sources}
        ${CMAKE_CURRENT_LIST_DIR}/layer3_path_setup_task_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../layer3_path_setup_task.cpp
    )
    target_compile_definitions(layer3_path_setup_task_test PRIVATE ENABLE_NBAPI)
    target_link_libraries(layer3_path_setup_task_test
        mapfcommon bpl bcl btl btlvf nbapi amxc amxd amxp libamxrt gtest_main gmock)
    target_link_options(layer3_path_setup_task_test
        PRIVATE
            -Wl,--unresolved-symbols=ignore-all
    )
    target_include_directories(layer3_path_setup_task_test
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/common/beerocks/btl/include
            ${CMAKE_SOURCE_DIR}/common/beerocks/bwl/include
            ${CMAKE_SOURCE_DIR}/controller/nbapi
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master/db
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master/tasks
            ${CMAKE_CURRENT_LIST_DIR}
    )
    install(TARGETS layer3_path_setup_task_test DESTINATION tests)
    add_test(NAME layer3_path_setup_task_test
        COMMAND $<TARGET_FILE:layer3_path_setup_task_test>)

    add_executable(sensing_exchange_task_test
        ${controller_task_unit_test_sources}
        ${CMAKE_CURRENT_LIST_DIR}/sensing_exchange_task_test.cpp
        ${CMAKE_CURRENT_LIST_DIR}/../sensing_exchange_task.cpp
    )
    target_compile_definitions(sensing_exchange_task_test PRIVATE ENABLE_NBAPI)
    target_link_libraries(sensing_exchange_task_test
        mapfcommon bpl bcl btl btlvf nbapi amxc amxd amxp libamxrt gtest_main gmock)
    target_link_options(sensing_exchange_task_test
        PRIVATE
            -Wl,--unresolved-symbols=ignore-all
    )
    target_include_directories(sensing_exchange_task_test
        PRIVATE
            ${PLATFORM_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/common/beerocks/btl/include
            ${CMAKE_SOURCE_DIR}/common/beerocks/bwl/include
            ${CMAKE_SOURCE_DIR}/controller/nbapi
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master/db
            ${CMAKE_SOURCE_DIR}/controller/src/beerocks/master/tasks
            ${CMAKE_CURRENT_LIST_DIR}
    )
    install(TARGETS sensing_exchange_task_test DESTINATION tests)
    add_test(NAME sensing_exchange_task_test
        COMMAND $<TARGET_FILE:sensing_exchange_task_test>)
endif()
