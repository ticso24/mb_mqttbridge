cmake_minimum_required(VERSION 3.31)

project("mb_mqttbridge"
	VERSION 0.9
	LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)

include(GNUInstallDirs)

# minimum library versions, bwctmb::bwctmb brings bwct::bwct and all
# its dependencies
find_package(bwct 0.23 REQUIRED)
find_package(bwctmb 0.23 REQUIRED)

# libmosquitto: prefer pkg-config, fall back to a plain library search
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
	pkg_check_modules(MOSQUITTO QUIET IMPORTED_TARGET libmosquitto)
endif()
if(TARGET PkgConfig::MOSQUITTO)
	set(MOSQUITTO_TARGET PkgConfig::MOSQUITTO)
else()
	find_path(MOSQUITTO_INCLUDE_DIR mosquitto.h)
	find_library(MOSQUITTO_LIBRARY NAMES mosquitto)
	if(NOT MOSQUITTO_INCLUDE_DIR OR NOT MOSQUITTO_LIBRARY)
		message(FATAL_ERROR "libmosquitto not found")
	endif()
	add_library(mosquitto::mosquitto UNKNOWN IMPORTED)
	set_target_properties(mosquitto::mosquitto PROPERTIES
		IMPORTED_LOCATION "${MOSQUITTO_LIBRARY}"
		INTERFACE_INCLUDE_DIRECTORIES "${MOSQUITTO_INCLUDE_DIR}"
	)
	set(MOSQUITTO_TARGET mosquitto::mosquitto)
endif()

add_executable(${PROJECT_NAME})

target_sources(${PROJECT_NAME}
	PRIVATE
		src/main.cc
		src/mqtt.cc
		src/vendor_bwct.cc
		src/vendor_eastron.cc
		src/vendor_epever.cc
		src/vendor_mru.cc
		src/vendor_trucki.cc
		src/vendor_zgej.cc
)

target_compile_definitions(${PROJECT_NAME}
	PRIVATE
		MB_MQTTBRIDGE_VERSION="${PROJECT_VERSION}"
)

target_link_libraries(${PROJECT_NAME}
	PRIVATE
		bwctmb::bwctmb
		${MOSQUITTO_TARGET}
)

# daemon, the rc script expects it in sbin
install(TARGETS ${PROJECT_NAME}
	RUNTIME DESTINATION ${CMAKE_INSTALL_SBINDIR}
)

# example configuration, the real one stays untouched
install(FILES mb_mqttbridge.json
	DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}
	RENAME mb_mqttbridge.json.sample
)

if(CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")
	install(PROGRAMS mb_mqttbridge.sh
		DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/rc.d
		RENAME mb_mqttbridge
	)
endif()
