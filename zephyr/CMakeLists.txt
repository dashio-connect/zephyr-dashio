# SPDX-License-Identifier: Apache-2.0
#
# Copyright (c) 2025, DashIO Connect Ltd

if(CONFIG_DASHIO)
    # Create a Zephyr library for DashIO module
    zephyr_library_named(dashio)

    # Make include directory available to applications
    zephyr_include_directories(../include)

    # The handlers' iterable sections
    zephyr_linker_sources(SECTIONS dashio_sections.ld)

    # Add Nordic SoftDevice Controller includes
    if(CONFIG_BT_LL_SOFTDEVICE)
        zephyr_include_directories(${ZEPHYR_BASE}/../nrfxlib/softdevice_controller/include)
    endif()

    # Include directories
    zephyr_library_include_directories(../include)

    # The library's version, from ../VERSION, as dashio_version.h
    set(DASHIO_VERSION_FILE ${CMAKE_CURRENT_SOURCE_DIR}/../VERSION)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${DASHIO_VERSION_FILE})
    file(STRINGS ${DASHIO_VERSION_FILE} dashio_version_lines)
    foreach(field VERSION_MAJOR VERSION_MINOR PATCHLEVEL EXTRAVERSION)
        set(DASHIO_${field} "")
        foreach(line ${dashio_version_lines})
            if(line MATCHES "^${field}[ \t]*=[ \t]*(.*)$")
                string(STRIP "${CMAKE_MATCH_1}" DASHIO_${field})
            endif()
        endforeach()
    endforeach()
    set(DASHIO_VERSION_STRING "${DASHIO_VERSION_MAJOR}.${DASHIO_VERSION_MINOR}.${DASHIO_PATCHLEVEL}")
    if(NOT DASHIO_EXTRAVERSION STREQUAL "")
        string(APPEND DASHIO_VERSION_STRING "-${DASHIO_EXTRAVERSION}")
    endif()
    math(EXPR DASHIO_VERSION_NUMBER
         "(${DASHIO_VERSION_MAJOR} << 16) | (${DASHIO_VERSION_MINOR} << 8) | ${DASHIO_PATCHLEVEL}"
         OUTPUT_FORMAT HEXADECIMAL)
    configure_file(dashio_version.h.in ${CMAKE_CURRENT_BINARY_DIR}/include/dashio_version.h)
    zephyr_include_directories(${CMAKE_CURRENT_BINARY_DIR}/include)

    # An update is for the devices of one manufacturer and model: a build that leaves either out
    # would take any other such build's. Both go in the update's file name (dashio_ota_image.py)
    if(CONFIG_DASHIO_DATA_OTA)
        foreach(id MANUFACTURER_ID MODEL_ID)
            if(CONFIG_DASHIO_OTA_${id} STREQUAL "")
                message(FATAL_ERROR "CONFIG_DASHIO_OTA_${id} isn't set. Firmware updates need it, "
                                    "so that a device only takes firmware made for it: see docs/ota.md")
            elseif(CONFIG_DASHIO_OTA_${id} MATCHES "[,/]")
                message(FATAL_ERROR "CONFIG_DASHIO_OTA_${id} is \"${CONFIG_DASHIO_OTA_${id}}\": it goes "
                                    "in the update's file name, so it can't have a comma or a slash")
            endif()
        endforeach()
    endif()

    # WHO's device setup is the product type's letters, then a number
    if(NOT CONFIG_DASHIO_SETUP_PRODUCT_TYPE MATCHES "^[A-Z]*$")
        message(FATAL_ERROR "CONFIG_DASHIO_SETUP_PRODUCT_TYPE: capital letters only (A-Z), not "
                            "\"${CONFIG_DASHIO_SETUP_PRODUCT_TYPE}\"")
    endif()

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

    # Generate the table of controls in each Menu and ButtonGroup from the application's layouts,
    # the same config_N.c64 files dashio_tx_msg_manager.c includes
    set(DASHIO_LAYOUT_DIR ${APPLICATION_SOURCE_DIR})
    if(NOT CONFIG_DASHIO_LAYOUT_DIR STREQUAL "")
        get_filename_component(DASHIO_LAYOUT_DIR ${CONFIG_DASHIO_LAYOUT_DIR} ABSOLUTE
                               BASE_DIR ${APPLICATION_SOURCE_DIR})
        if(NOT IS_DIRECTORY ${DASHIO_LAYOUT_DIR})
            message(FATAL_ERROR "CONFIG_DASHIO_LAYOUT_DIR: no directory ${DASHIO_LAYOUT_DIR}")
        endif()
    endif()
    set(DASHIO_LAYOUTS)
    foreach(column 1 2 3)
        if(CONFIG_DASHIO_CFG_FILE_COLUMN_${column} AND EXISTS ${DASHIO_LAYOUT_DIR}/config_${column}.c64)
            list(APPEND DASHIO_LAYOUTS ${DASHIO_LAYOUT_DIR}/config_${column}.c64)
        endif()
    endforeach()
    set(DASHIO_LAYOUT_GEN ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_layout_gen.py)
    set(DASHIO_LAYOUT_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dashio_layout.h)
    add_custom_command(
        OUTPUT ${DASHIO_LAYOUT_OUTPUT}
        COMMAND ${PYTHON_EXECUTABLE} -B ${DASHIO_LAYOUT_GEN} ${DASHIO_LAYOUT_OUTPUT} ${DASHIO_LAYOUTS}
                --dotconfig ${DOTCONFIG}
        DEPENDS ${DASHIO_LAYOUT_GEN} ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_config_parser.py
                ${DASHIO_LAYOUTS} ${DOTCONFIG}
        COMMENT "Generating DashIO layout table"
        VERBATIM
    )

    # Add generated files as custom targets
    add_custom_target(generate_dashio_layout DEPENDS ${DASHIO_LAYOUT_OUTPUT})
    add_custom_target(generate_dashio_lookup DEPENDS ${DASHIO_GPERF_OUTPUT})

    # Create a combined target for all generated files
    add_custom_target(generate_all_lookups DEPENDS generate_dashio_lookup generate_dashio_layout)

    # Make sure the generated files are built before the library
    add_dependencies(dashio generate_all_lookups)

    # Always add application src to include path, after the layouts' directory so its
    # config_N.c64 are the ones included
    target_include_directories(${ZEPHYR_CURRENT_LIBRARY} PRIVATE
        ${DASHIO_LAYOUT_DIR}
        ${APPLICATION_SOURCE_DIR}
    )

    zephyr_library_sources_ifdef(CONFIG_DASHIO_LEDS ../src/dashio_led.c)
    zephyr_library_sources_ifdef(CONFIG_DASHIO_BUTTON ../src/dashio_button.c)

    # Source files
    zephyr_library_sources(
        ../src/dashio_utils.c
        ../src/dashio_app_events.c
        ../src/dashio_clock.c
        ../src/dashio_device_setup.c
        ../src/dashio_settings.c
        ../src/dashio_prov.c
        ../src/dashio_rx_msg_parser.c
        ../src/dashio_tx_msg_manager.c
        ../src/dashio_msg_formatters.c
        ../src/dashio_controls.c
        ../src/dashio_connection.c
        ../src/dashio_connection_manager.c
        ../src/dashio_bus.c
        ../src/data_control/dashio_data.c
    )
    zephyr_library_sources_ifdef(CONFIG_DASHIO_DASH_SERVER ../src/dashio_server.c)
    zephyr_library_sources_ifdef(CONFIG_DASHIO_TASKS ../src/tasks/dashio_task_engine.c
                                 ../src/tasks/dashio_tasks.c)
    zephyr_library_sources_ifdef(CONFIG_DASHIO_TASK_CLOCK ../src/tasks/dashio_task_clock.c
                                 ../src/tasks/dashio_tasks_clock.c)
    if(CONFIG_DASHIO_CERT)
        zephyr_library_sources(../src/cert/dashio_cert.c ../src/cert/dashio_crt_msg.c
                               ../src/cert/dashio_cert_login.c)
        zephyr_library_sources_ifdef(CONFIG_DASHIO_INSTALLATION
                                     ../src/installation/dashio_installation.c
                                     ../src/installation/dashio_ins_msg.c)
        # Zephyr main's TLS sockets can sign with a PSA key (TLS_CREDENTIAL_PRIVATE_KEY_PSA),
        # so the key needn't be exportable; NCS 3.4's can't yet
        file(STRINGS ${ZEPHYR_BASE}/include/zephyr/net/tls_credentials.h dashio_tls_psa_key
             REGEX "TLS_CREDENTIAL_PRIVATE_KEY_PSA")
        if(dashio_tls_psa_key)
            zephyr_library_compile_definitions(DASHIO_TLS_PSA_KEY)
        endif()
    endif()
    # The LTE connection. The modem drivers are the zephyr-dashio-modem module (CONFIG_DASHIO_MODEM)
    if(CONFIG_DASHIO_LTE)
        if(NOT CONFIG_DASHIO_MODEM)
            message(FATAL_ERROR "CONFIG_DASHIO_LTE needs the zephyr-dashio-modem module, from "
                                "DashIO, in the west manifest")
        endif()
        zephyr_library_sources(../src/lte/dashio_lte_conn.c)
    endif()
    if(CONFIG_DASHIO_STORAGE_MANAGER)
        zephyr_library_sources(
            ../src/dsm/dashio_storage_manager.c
            ../src/dsm/dashio_dsm_port.c
            ../src/dsm/dashio_dsm_log.c
        )
    endif()
    if(CONFIG_DASHIO_BLE)
        zephyr_library_sources(
            ../src/ble/dashio_ble_peripheral.c
        )
        zephyr_library_sources_ifdef(CONFIG_DASHIO_BLE_SECURITY
            ../src/ble/dashio_ble_secure_link.c
        )
    endif()
    if(CONFIG_DASHIO_SECURITY)
        zephyr_library_sources(
            ../src/security/dashio_security.c
            ../src/security/dashio_secure_link.c
            ../src/security/dashio_sec_join.c
        )
        zephyr_library_sources_ifdef(CONFIG_DASHIO_SECURITY_S2 ../src/security/dashio_sec_keys.c)
    endif()

    # The NFC tag: nRF Connect SDK's Type 2 Tag library (CONFIG_NFC_T2T_NRFXLIB)
    if(CONFIG_DASHIO_NFC)
        if(NOT CONFIG_NFC_T2T_NRFXLIB)
            message(FATAL_ERROR "CONFIG_DASHIO_NFC needs nRF Connect SDK's NFC libraries")
        endif()
        zephyr_library_sources(../src/nfc/dashio_nfc.c)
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
        if(CONFIG_DASHIO_OTA_DELTA)
            set(DASHIO_DETOOLS ../src/data_control/ota/detools)
            zephyr_library_sources(
                ../src/data_control/ota/dashio_ota_delta.c
                ${DASHIO_DETOOLS}/detools.c
                ${DASHIO_DETOOLS}/heatshrink/heatshrink_decoder.c
            )
            zephyr_library_include_directories(${DASHIO_DETOOLS} ${DASHIO_DETOOLS}/heatshrink)
            # Only heatshrink: no files, no heap
            zephyr_library_compile_definitions(
                DETOOLS_CONFIG_FILE_IO=0
                DETOOLS_CONFIG_COMPRESSION_NONE=0
                DETOOLS_CONFIG_COMPRESSION_LZMA=0
                DETOOLS_CONFIG_COMPRESSION_CRLE=0
            )
        endif()
    endif()
    if(CONFIG_DASHIO_SERIAL)
        zephyr_library_sources(
            ../src/serial/dashio_serial_conn.c
        )
    endif()
    if(CONFIG_DASHIO_DISPLAY)
        # The screen's layout tables, from config_display.c64 or a config_N.c64
        set(DASHIO_DISPLAY_LAYOUTS)
        foreach(name config_1 config_2 config_3 config_display)
            if(EXISTS ${DASHIO_LAYOUT_DIR}/${name}.c64)
                list(APPEND DASHIO_DISPLAY_LAYOUTS ${DASHIO_LAYOUT_DIR}/${name}.c64)
            endif()
        endforeach()
        set(DASHIO_DISPLAY_GEN ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_display_gen.py)
        set(DASHIO_DISPLAY_OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/dashio_display_layout_data.c)
        # The screen's size, for the icons' sizes
        set(DASHIO_DISPLAY_ARGS)
        dt_chosen(DASHIO_DISPLAY_NODE PROPERTY "zephyr,display")
        if(DASHIO_DISPLAY_NODE)
            dt_prop(DASHIO_DISPLAY_W PATH ${DASHIO_DISPLAY_NODE} PROPERTY "width")
            dt_prop(DASHIO_DISPLAY_H PATH ${DASHIO_DISPLAY_NODE} PROPERTY "height")
            if(DASHIO_DISPLAY_W AND DASHIO_DISPLAY_H)
                list(APPEND DASHIO_DISPLAY_ARGS --screen ${DASHIO_DISPLAY_W}x${DASHIO_DISPLAY_H})
            endif()
        endif()
        # How it's mounted and its pixels' shape, and how many views go across
        list(APPEND DASHIO_DISPLAY_ARGS
            --rotation ${CONFIG_DASHIO_DISPLAY_ROTATION}
            --pixel-aspect ${CONFIG_DASHIO_DISPLAY_PIXEL_ASPECT}
            --views-across ${CONFIG_DASHIO_DISPLAY_VIEWS_ACROSS})
        if(CONFIG_DASHIO_DISPLAY_ICONS_ALL)
            list(APPEND DASHIO_DISPLAY_ARGS --all-icons)
        endif()
        if(CONFIG_DASHIO_DISPLAY_MINI)
            list(APPEND DASHIO_DISPLAY_ARGS --mini)
        endif()
        # The control types it draws, each in a file of its own: the generator refuses the others
        set(DASHIO_DISPLAY_CONTROLS)
        foreach(control
                DIAL:DIAL:dial KNOB:KNOB:knob SLIDER:SLDR:slider BUTTON:BTTN:button
                MENU:MENU:container BUTTON_GROUP:BTGP:container TEXT_BOX:TEXT:textbox
                SELECTOR:SLCTR:selector LABEL:LBL:label DIRECTION:DIR:direction
                CHART:CHRT:chart TIME_GRAPH:TGRPH:time_graph
                EVENT_LOG:LOG:event_log TABLE:TBL:table
                COLOR_PICKER:CLR:color)
            string(REPLACE ":" ";" parts ${control})
            list(GET parts 0 option)
            list(GET parts 1 type)
            list(GET parts 2 file)
            if(CONFIG_DASHIO_DISPLAY_${option})
                list(APPEND DASHIO_DISPLAY_CONTROLS ${type})
                zephyr_library_sources(../src/dash_display/dashio_display_${file}.c)
            endif()
        endforeach()
        if(CONFIG_DASHIO_DISPLAY_BUTTON OR CONFIG_DASHIO_DISPLAY_MENU)
            zephyr_library_sources(../src/dash_display/dashio_display_tap.c)
        endif()
        if(CONFIG_DASHIO_DISPLAY_CHART OR CONFIG_DASHIO_DISPLAY_TIME_GRAPH)
            zephyr_library_sources(../src/dash_display/dashio_display_graph.c)
        endif()
        string(REPLACE ";" "," DASHIO_DISPLAY_CONTROLS "${DASHIO_DISPLAY_CONTROLS}")
        list(APPEND DASHIO_DISPLAY_ARGS "--controls=${DASHIO_DISPLAY_CONTROLS}")
        file(GLOB DASHIO_ICONS ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/icons/*.svg)
        add_custom_command(
            OUTPUT ${DASHIO_DISPLAY_OUTPUT}
            COMMAND ${PYTHON_EXECUTABLE} -B ${DASHIO_DISPLAY_GEN} ${DASHIO_DISPLAY_OUTPUT}
                    ${DASHIO_DISPLAY_LAYOUTS} --columns ${CONFIG_DASHIO_DISPLAY_COLUMNS}
                    --gperf ${DASHIO_GPERF_INPUT} ${DASHIO_DISPLAY_ARGS}
            DEPENDS ${DASHIO_DISPLAY_GEN} ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_colors.py
                    ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_config_parser.py
                    ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_display_geom.py
                    ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_icons.py
                    ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/dashio_svg.py ${DASHIO_ICONS}
                    ${DASHIO_DISPLAY_LAYOUTS} ${DASHIO_GPERF_INPUT}
            COMMENT "Generating DashIO display layout"
            VERBATIM
        )
        zephyr_library_sources(
            ../src/dash_display/dashio_display_conn.c
            ../src/dash_display/dashio_display_draw.c
            ../src/dash_display/dashio_display_icon.c
            ../src/dash_display/dashio_display_layout.c
            ../src/dash_display/dashio_display_msg.c
            ../src/dash_display/dashio_display_number.c
            ../src/dash_display/dashio_display_rows.c
            ../src/dash_display/dashio_display_text.c
            ../src/dash_display/dashio_display_view.c
            ${DASHIO_DISPLAY_OUTPUT}
        )
        zephyr_library_include_directories(../src/dash_display)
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
