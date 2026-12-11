if(BUILD_TESTS)

	# Encryption Tests
	set(TEST_NAME mapf_common_encryption_tests)
    add_executable(${TEST_NAME}
        encryption_test.cpp
    )

    if(COVERAGE)
        set_target_properties(${TEST_NAME} PROPERTIES COMPILE_FLAGS "--coverage -fPIC -O0")
        set_target_properties(${TEST_NAME} PROPERTIES LINK_FLAGS "--coverage")
    endif()

    target_include_directories(${TEST_NAME}
        PRIVATE
        ${PLATFORM_INCLUDE_DIR}
        ${OPENSSL_INCLUDE_DIR}
        PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/../include>
    )
    target_link_libraries(${TEST_NAME} mapfcommon elpp)

    install(TARGETS ${TEST_NAME} DESTINATION tests)
    add_test(NAME ${TEST_NAME} COMMAND $<TARGET_FILE:${TEST_NAME}>)

    # DPP helper tests (EcKey, base64url, BootstrapUri)
    set(TEST_NAME mapf_common_dpp_tests)
    add_executable(${TEST_NAME}
        dpp_helpers_test.cpp
    )

    if(COVERAGE)
        set_target_properties(${TEST_NAME} PROPERTIES COMPILE_FLAGS "--coverage -fPIC -O0")
        set_target_properties(${TEST_NAME} PROPERTIES LINK_FLAGS "--coverage")
    endif()

    target_include_directories(${TEST_NAME}
        PRIVATE
        ${PLATFORM_INCLUDE_DIR}
        ${OPENSSL_INCLUDE_DIR}
        PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
    )
    target_link_libraries(${TEST_NAME} mapfcommon gtest_main)

    install(TARGETS ${TEST_NAME} DESTINATION tests)
    add_test(NAME ${TEST_NAME} COMMAND $<TARGET_FILE:${TEST_NAME}>)
endif()
