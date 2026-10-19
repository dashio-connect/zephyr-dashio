# SPDX-License-Identifier: Apache-2.0
#
# Copyright (c) 2025, DashIO Connect Ltd

if(CONFIG_DASHIO)
    # Create a Zephyr library for DashIO module
    zephyr_library_named(dashio)

    # Make include directory available to applications
    zephyr_include_directories(../include)

    # Add Nordic SoftDevice Controller includes
    if(CONFIG_BT_LL_SOFTDEVICE)
        zephyr_include_directories(${ZEPHYR_BASE}/../nrfxlib/softdevice_controller/include)
    endif()

    # Include directories
    zephyr_library_include_directories(../include)

    # Find gperf executable
    find_program(GPERF_EXECUTABLE gperf)
    if(NOT GPERF_EXECUTABLE)
        message(FATAL_ERROR "gperf not found. Please install gperf.")
    endif()

    # Generate DashIO controls perfect hash lookup table
    set(DASHIO_GPERF_INPUT ${CMAKE_CURRENT_SOURCE_DIR}/../src/dashio_controls.gperf)
    set(DASHIO_GPERF_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dashio_controls_lookup.c)
    add_custom_command(
        OUTPUT ${DASHIO_GPERF_OUTPUT}
        COMMAND ${GPERF_EXECUTABLE} -t --output-file=${DASHIO_GPERF_OUTPUT} ${DASHIO_GPERF_INPUT}
        DEPENDS ${DASHIO_GPERF_INPUT}
        COMMENT "Generating DashIO command lookup table"
        VERBATIM
    )

    # Generate AT response perfect hash lookup table
    set(AT_RESPONSE_GPERF_INPUT ${CMAKE_CURRENT_SOURCE_DIR}/../src/at_responses.gperf)
    set(AT_RESPONSE_GPERF_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/at_responses_lookup.h)
    add_custom_command(
        OUTPUT ${AT_RESPONSE_GPERF_OUTPUT}
        COMMAND ${GPERF_EXECUTABLE} --output-file=${AT_RESPONSE_GPERF_OUTPUT} ${AT_RESPONSE_GPERF_INPUT}
        DEPENDS ${AT_RESPONSE_GPERF_INPUT}
        COMMENT "Generating AT response lookup table"
        VERBATIM
    )

    # Generate the table of controls in each Menu and ButtonGroup from the application's layouts,
    # the same config_N.c64 files dashio_tx_msg_manager.c includes
    set(DASHIO_LAYOUTS)
    set(DASHIO_LAYOUT_REVISIONS)
    foreach(column 1 2 3)
        if(CONFIG_DASHIO_CFG_FILE_COLUMN_${column} AND EXISTS ${APPLICATION_SOURCE_DIR}/config_${column}.c64)
            list(APPEND DASHIO_LAYOUTS ${APPLICATION_SOURCE_DIR}/config_${column}.c64)
            list(APPEND DASHIO_LAYOUT_REVISIONS
                --kconfig-revision ${column}=${CONFIG_DASHIO_CFG_COLUMN_${column}_LAYOUT_REVISION})
        endif()
    endforeach()
    set(DASHIO_LAYOUT_GEN ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_layout_gen.py)
    set(DASHIO_LAYOUT_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dashio_layout.h)
    add_custom_command(
        OUTPUT ${DASHIO_LAYOUT_OUTPUT}
        COMMAND ${PYTHON_EXECUTABLE} -B ${DASHIO_LAYOUT_GEN} ${DASHIO_LAYOUT_OUTPUT} ${DASHIO_LAYOUTS}
                ${DASHIO_LAYOUT_REVISIONS}
        DEPENDS ${DASHIO_LAYOUT_GEN} ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_config_parser.py
                ${DASHIO_LAYOUTS}
        COMMENT "Generating DashIO layout table"
        VERBATIM
    )

    # Add generated files as custom targets
    add_custom_target(generate_dashio_layout DEPENDS ${DASHIO_LAYOUT_OUTPUT})
    add_custom_target(generate_dashio_lookup DEPENDS ${DASHIO_GPERF_OUTPUT})
    add_custom_target(generate_at_response_lookup DEPENDS ${AT_RESPONSE_GPERF_OUTPUT})

    # Create a combined target for all generated files
    add_custom_target(generate_all_lookups DEPENDS generate_dashio_lookup generate_at_response_lookup
                      generate_dashio_layout)

    # Make sure the generated files are built before the library
    add_dependencies(dashio generate_all_lookups)

    # Always add application src to include path
    target_include_directories(${ZEPHYR_CURRENT_LIBRARY} PRIVATE
        ${APPLICATION_SOURCE_DIR}
    )

    zephyr_library_sources_ifdef(CONFIG_DASHIO_LEDS ../src/dashio_led.c)
    zephyr_library_sources_ifdef(CONFIG_DASHIO_BUTTON ../src/dashio_button.c)

    # Source files
    zephyr_library_sources(
        ../src/dashio_utils.c
        ../src/dashio_app_events.c
        ../src/dashio_settings.c
        ../src/dashio_prov.c
        ../src/dashio_rx_msg_parser.c
        ../src/dashio_tx_msg_manager.c
        ../src/dashio_msg_formatters.c
        ../src/dashio_controls.c
        ../src/dashio_connection.c
        ../src/dashio_connection_manager.c
        ../src/data_control/dashio_data.c
        # ../src/dash_lte_7672/dashio_simcom_7672.c
        # ../src/dash_lte_7672/lte_uart.c
        # ../src/dash_lte_7672/lte_io.c
        # ../src/dash_lte_7672/gnss_parser.c
    )
    if(CONFIG_DASHIO_STORAGE_MANAGER)
        zephyr_library_sources(
            ../src/dsm/rtc_utils.c
            ../src/dsm/dashio_storage_manager.c
            ../src/dsm/dashio_dsm_port.c
            ../src/dsm/zcbor/dash_cbors_decode.c
            ../src/dsm/zcbor/dash_cbors_encode.c
        )
    endif()
    if(CONFIG_DASHIO_BLE)
        zephyr_library_sources(
            ../src/ble/dashio_ble_peripheral.c
            ../src/ble/ble_power.c
        )
        zephyr_library_sources_ifdef(CONFIG_DASHIO_BLE_SECURITY
            ../src/ble/dashio_ble_security.c
            ../src/ble/dashio_ble_secure_link.c
        )
        zephyr_library_sources_ifdef(CONFIG_DASHIO_BLE_SECURITY_S2 ../src/ble/dashio_ble_keys.c)
    endif()
    if(CONFIG_DASHIO_CHART)
        zephyr_library_sources(
            ../src/chart_control/dashio_chart.c
        )
    endif()
    if(CONFIG_DASHIO_TABLE)
        zephyr_library_sources(
            ../src/table_control/dashio_table.c
        )
    endif()
    if(CONFIG_DASHIO_DATA_OTA)
        zephyr_library_sources(
            ../src/data_control/ota/dashio_ota_flash_manager.c
        )
    endif()
    if(CONFIG_DASHIO_NETWORKING)
        zephyr_library_sources(
            ../src/dashio_network.c
        )

        if(CONFIG_DASHIO_ETHERNET)
            zephyr_library_sources(
                ../src/eth/dashio_ethernet.c
            )
        endif()

        if(CONFIG_DASHIO_TCP)
            zephyr_library_sources(
                ../src/tcp/dashio_tcp_conn.c
            )
        endif()

        if(CONFIG_DASHIO_MQTT)
            zephyr_library_sources(
                ../src/mqtt/dashio_mqtt_conn.c
            )
        endif()
    endif()

    # Include the build directory for generated headers
    zephyr_library_include_directories(${CMAKE_CURRENT_BINARY_DIR})

    # Compiler options
    zephyr_library_compile_options(-Wall -Wextra)
endif()