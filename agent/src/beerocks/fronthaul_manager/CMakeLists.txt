project(beerocks_fronthaul VERSION ${prplmesh_VERSION})
message("${BoldWhite}Preparing ${BoldGreen}${PROJECT_NAME}${BoldWhite} for the ${BoldGreen}${TARGET_PLATFORM}${BoldWhite} platform${ColourReset}")

# Set the base path for the current module
set(MODULE_PATH ${CMAKE_CURRENT_LIST_DIR})

file(GLOB fronthaul_manager_sources 
    ${MODULE_PATH}/monitor/*.c*
    ${MODULE_PATH}/ap_manager/*.c*
    ${MODULE_PATH}/*.c*
)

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

if (USE_PRPLMESH_WHM)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DUSE_PRPLMESH_WHM")
    list(APPEND LIBS wbapi)
endif()

#FEATURE_PRE_ASSOCIATION_STEERING
list(FIND FEATURES "FEATURE_PRE_ASSOCIATION_STEERING" _feature_pre_association_steering_index)
if(${_feature_pre_association_steering_index} GREATER -1)
    file(GLOB RDKB_SOURCES ${MODULE_PATH}/monitor/pre_association_steering/*.c*)
    list(APPEND fronthaul_manager_sources  ${RDKB_SOURCES})
endif()

add_executable(${PROJECT_NAME} ${fronthaul_manager_sources})
set_target_properties(${PROJECT_NAME} PROPERTIES LINK_FLAGS "-Wl,-z,defs")
target_link_libraries(${PROJECT_NAME} bcl btlvf rt dl tlvf elpp bwl mapfcommon ${LIBS})

# Install
install(TARGETS ${PROJECT_NAME} DESTINATION ${CMAKE_INSTALL_BINDIR})

add_subdirectory("monitor/unit_tests")

if (BUILD_TESTS)
    # BWL_TYPE can retain a cached value after a platform override in the BWL directory.
    # Inspect the built target's sources so this hardware-free suite never opens a WHM bus.
    get_target_property(dpp_bwl_sources bwl SOURCES)
    set(dpp_dummy_ap_source
        "${CMAKE_SOURCE_DIR}/common/beerocks/bwl/dummy/ap_wlan_hal_dummy.cpp")
    if (NOT USE_PRPLMESH_WHM AND dpp_dummy_ap_source IN_LIST dpp_bwl_sources)
        add_executable(ap_manager_dpp_test
            ${MODULE_PATH}/ap_manager/unit_tests/test_ap_manager_dpp.cpp
            ${MODULE_PATH}/ap_manager/ap_manager.cpp
        )
        target_include_directories(ap_manager_dpp_test PRIVATE
            ${MODULE_PATH}/ap_manager
            ${CMAKE_SOURCE_DIR}/common/beerocks/bwl/dummy
            ${PLATFORM_INCLUDE_DIR}
        )
        target_compile_definitions(ap_manager_dpp_test PRIVATE BEEROCKS_TMP_PATH="${TMP_PATH}")
        get_target_property(ap_manager_dpp_libraries beerocks_fronthaul LINK_LIBRARIES)
        target_link_libraries(ap_manager_dpp_test ${ap_manager_dpp_libraries} gtest_main)
        if (COVERAGE)
            set_target_properties(ap_manager_dpp_test PROPERTIES
                COMPILE_FLAGS "--coverage -fPIC -O0"
                LINK_FLAGS "--coverage")
        endif()
        install(TARGETS ap_manager_dpp_test DESTINATION tests)
        add_test(NAME ap_manager_dpp_test COMMAND $<TARGET_FILE:ap_manager_dpp_test>)
    else()
        message(STATUS "ap_manager_dpp_test requires the DUMMY backend and USE_PRPLMESH_WHM=OFF")
    endif()
endif()
