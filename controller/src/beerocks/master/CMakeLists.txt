project(beerocks_controller VERSION ${prplmesh_VERSION})
message("${BoldWhite}Preparing ${BoldGreen}${PROJECT_NAME}${BoldWhite} for the ${BoldGreen}${TARGET_PLATFORM}${BoldWhite} platform${ColourReset}")

# Set the base path for the current module
set(MODULE_PATH ${CMAKE_CURRENT_LIST_DIR})
set(ACTION_PATH ${MODULE_PATH}/../../../nbapi)
set(WHM_PATH ${MODULE_PATH}/../../../whm)
set(VBSS_PATH ${MODULE_PATH}/../../../vbss)

file(GLOB controller_sources ${MODULE_PATH}/*.cpp)
file(GLOB controller_tasks_sources ${MODULE_PATH}/tasks/*.cpp)
file(GLOB controller_operations_sources ${MODULE_PATH}/periodic/*.cpp)
file(GLOB controller_db_sources ${MODULE_PATH}/db/*.cpp)
file(GLOB controller_dpp_sources ${MODULE_PATH}/dpp/*.cpp)

file(GLOB controller_vbss ${VBSS_PATH}/*.cpp)

if (ENABLE_NBAPI)
    file(GLOB controller_actions ${ACTION_PATH}/*.cpp)
endif()

if (USE_PRPLMESH_WHM)
    file(GLOB controller_whm ${WHM_PATH}/*.cpp)
endif()

if (ENABLE_VBSS)
    file(GLOB controller_vbss ${VBSS_PATH}/*.cpp)
endif()


#FEATURE_PRE_ASSOCIATION_STEERING
list(FIND FEATURES "FEATURE_PRE_ASSOCIATION_STEERING" _feature_pre_association_steering_index)
if(${_feature_pre_association_steering_index} GREATER -1)
    file(GLOB RDKB_SOURCES ${MODULE_PATH}/tasks/pre_association_steering/*.cpp)
    list(APPEND controller_tasks_sources  ${RDKB_SOURCES})
endif()

add_executable(${PROJECT_NAME} ${controller_sources} ${controller_tasks_sources}
${controller_operations_sources} ${controller_db_sources} ${controller_dpp_sources} ${controller_actions} ${controller_whm} ${controller_vbss}) 

set_target_properties(${PROJECT_NAME} PROPERTIES LINK_FLAGS "-Wl,-z,defs")

list(APPEND LINKED_LIBS bpl bcl btl tlvf elpp btlvf nbapi ieee1905_transport_lib multi_vendor mapfcommon json-c ${OPENSSL_LIBRARIES})
if (ENABLE_NBAPI)
    # Include AMBIORIX in the build
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DENABLE_NBAPI ${UBUS_SOCK}")
endif()

if (ENABLE_NBAPI OR USE_PRPLMESH_WHM)
    find_package(amxc REQUIRED)
    find_package(amxd REQUIRED)
    find_package(amxo REQUIRED)
    find_package(amxp REQUIRED)
    find_package(libamxrt REQUIRED)
    list(APPEND LINKED_LIBS amxc amxd amxo amxp libamxrt)
endif()

if (USE_PRPLMESH_WHM)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DUSE_PRPLMESH_WHM ${WBAPI_SOCK}")

    list(APPEND LINKED_LIBS wbapi)
endif()

if (ENABLE_VBSS)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DENABLE_VBSS")
endif()

if (TARGET_PLATFORM STREQUAL "rdkb")
    list(APPEND LINKED_LIBS breakpadwrapper)
endif()

target_link_libraries(${PROJECT_NAME} ${LINKED_LIBS})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
    ${OPENSSL_INCLUDE_DIR}
    ${MODULE_PATH}/../bml
    if (ENABLE_NBAPI)
        ${ACTION_PATH}
    endif()
    if (USE_PRPLMESH_WHM)
        ${WHM_PATH}
    endif()
    if (ENABLE_VBSS)
        ${VBSS_PATH}
    endif()
)

# Install
install(TARGETS ${PROJECT_NAME} DESTINATION ${CMAKE_INSTALL_BINDIR})

if (BUILD_TESTS)
    # Controller-level tests: real Controller, database and tasks; only the process entry
    # point is left out and the transport/timer/event-loop interfaces are mocked in the test.
    set(controller_dpp_test_sources
        ${controller_sources} ${controller_tasks_sources} ${controller_operations_sources}
        ${controller_db_sources} ${controller_dpp_sources} ${controller_actions}
        ${controller_whm} ${controller_vbss})
    list(REMOVE_ITEM controller_dpp_test_sources ${MODULE_PATH}/beerocks_master_main.cpp)
    add_executable(controller_dpp_test
        ${controller_dpp_test_sources}
        ${MODULE_PATH}/tasks/unit_tests/controller_dpp_test.cpp
        ${MODULE_PATH}/tasks/unit_tests/controller_messages_dropped_test.cpp
    )
    if (COVERAGE)
        set_target_properties(controller_dpp_test PROPERTIES COMPILE_FLAGS "--coverage -fPIC -O0")
        set_target_properties(controller_dpp_test PROPERTIES LINK_FLAGS "--coverage")
    endif()
    target_link_libraries(controller_dpp_test ${LINKED_LIBS} gtest_main gmock)
    target_include_directories(controller_dpp_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../..
        ${OPENSSL_INCLUDE_DIR}
        ${MODULE_PATH}/../bml
        ${ACTION_PATH}
        ${WHM_PATH}
        ${VBSS_PATH}
    )
    install(TARGETS controller_dpp_test DESTINATION tests)
    add_test(NAME controller_dpp_test COMMAND $<TARGET_FILE:controller_dpp_test>)
endif()

add_subdirectory("db/unit_tests")
add_subdirectory("tasks/unit_tests")
add_subdirectory("unit_tests")
add_subdirectory("dpp/unit_tests")
