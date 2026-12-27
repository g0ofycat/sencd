cmake_minimum_required(VERSION 3.16)
project(sencd LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)

pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
pkg_check_modules(ZSTD REQUIRED IMPORTED_TARGET libzstd)

if (WIN32)
	set(PLATFORM_SOURCES src/platform/windows/tun.c src/platform/windows/route.c)
	set(PLATFORM_INCLUDE_DIR src/platform/windows)
	set(PLATFORM_LIBS iphlpapi ws2_32)
	enable_language(RC)
else()
	set(PLATFORM_SOURCES src/platform/linux/tun.c src/platform/linux/route.c)
	set(PLATFORM_INCLUDE_DIR src/platform/linux)
	set(PLATFORM_LIBS "")
endif()

add_executable(sencd-client
	main/client.c
	src/debug/logs.c
	src/server/serverinit/idle.c
	src/commands/client_env.c
	src/commands/utility/clear.c
	src/client/client_core.c
	src/shared/packet.c
	src/shared/security/crypto.c
	src/sessions/session.c
	src/sessions/session_manager.c
	src/tunnel/udp_tunnel.c
	src/tunnel/tunnel_packet.c
	src/tunnel/tunnel_compress.c
	${PLATFORM_SOURCES}
	src/shared/privilege.c
)

target_include_directories(sencd-client PRIVATE
	src/debug
	src/server/serverinit
	src/commands
	src/commands/utility
	src/client
	src/shared
	src/shared/security
	src/sessions
	src/tunnel
	${PLATFORM_INCLUDE_DIR}
)

if (WIN32)
	file(TO_CMAKE_PATH "${CMAKE_SOURCE_DIR}/main/admin.manifest" SENCD_ADMIN_MANIFEST_RC_PATH)
endif()

target_link_libraries(sencd-client PRIVATE
	PkgConfig::SODIUM
	PkgConfig::ZSTD
	${PLATFORM_LIBS}
)

pkg_check_modules(GTK4 QUIET IMPORTED_TARGET gtk4)
if (GTK4_FOUND)
	pkg_get_variable(GTK4_PREFIX gtk4 prefix)
	set(SENCD_GTK_RUNTIME_DATA_DIRS
		"share/glib-2.0/schemas"
		"share/gtk-4.0"
		"share/icons/Adwaita"
		"share/icons/hicolor"
	)
endif()

if (GTK4_FOUND)
	add_executable(sencd-client-gui
		main/client_gui.c
		main/tray.c
		src/debug/logs.c
		src/server/serverinit/idle.c
		src/commands/client_env.c
		src/commands/utility/clear.c
		src/client/client_core.c
		src/shared/packet.c
		src/shared/security/crypto.c
		src/sessions/session.c
		src/sessions/session_manager.c
		src/tunnel/udp_tunnel.c
		src/tunnel/tunnel_packet.c
		src/tunnel/tunnel_compress.c
		${PLATFORM_SOURCES}
	)

	target_include_directories(sencd-client-gui PRIVATE
		src/debug
		src/server/serverinit
		src/commands
		src/commands/utility
		src/client
		src/shared
		src/shared/security
		src/sessions
		src/tunnel
		${PLATFORM_INCLUDE_DIR}
	)

	target_link_libraries(sencd-client-gui PRIVATE
		PkgConfig::SODIUM
		PkgConfig::ZSTD
		PkgConfig::GTK4
		${PLATFORM_LIBS}
	)

	if (WIN32)
		set_target_properties(sencd-client-gui PROPERTIES WIN32_EXECUTABLE TRUE)
		target_link_libraries(sencd-client-gui PRIVATE dwmapi)
		configure_file(main/client_admin.rc.in
			"${CMAKE_CURRENT_BINARY_DIR}/sencd-client-gui-admin.rc" @ONLY)
		target_sources(sencd-client-gui PRIVATE
			"${CMAKE_CURRENT_BINARY_DIR}/sencd-client-gui-admin.rc")
	endif()
else()
	message(STATUS "GTK4 not found; sencd-client-gui will not be built")
endif()

add_executable(sencd-server
	main/server.c
	src/debug/logs.c
	src/server/server_core.c
	src/server/serverinit/idle.c
	src/commands/server_env.c
	src/commands/utility/clear.c
	src/shared/packet.c
	src/shared/security/crypto.c
	src/sessions/session.c
	src/sessions/session_manager.c
	src/tunnel/udp_tunnel.c
	src/tunnel/tunnel_packet.c
	src/tunnel/tunnel_compress.c
	${PLATFORM_SOURCES}
)

target_include_directories(sencd-server PRIVATE
	src/debug
	src/server
	src/server/serverinit
	src/commands
	src/commands/utility
	src/shared
	src/shared/security
	src/sessions
	src/tunnel
	${PLATFORM_INCLUDE_DIR}
)

target_link_libraries(sencd-server PRIVATE
	PkgConfig::SODIUM
	PkgConfig::ZSTD
	${PLATFORM_LIBS}
)

if (WIN32)
	string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" SENCD_SYSTEM_PROCESSOR)
	string(TOLOWER "${CMAKE_C_COMPILER}" SENCD_C_COMPILER)
	if (SENCD_C_COMPILER MATCHES "(mingw32|i686)")
		set(SENCD_WINTUN_ARCH x86)
	elseif (SENCD_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
		set(SENCD_WINTUN_ARCH arm64)
	elseif (SENCD_SYSTEM_PROCESSOR MATCHES "^(amd64|x86_64|x64)$")
		set(SENCD_WINTUN_ARCH amd64)
	elseif (SENCD_SYSTEM_PROCESSOR MATCHES "^(x86|i[3-6]86)$")
		set(SENCD_WINTUN_ARCH x86)
	elseif (SENCD_SYSTEM_PROCESSOR MATCHES "^arm")
		set(SENCD_WINTUN_ARCH arm)
	else()
		message(FATAL_ERROR "Unsupported Windows architecture for Wintun: ${CMAKE_SYSTEM_PROCESSOR}")
	endif()

	set(SENCD_WINTUN_DLL "${CMAKE_SOURCE_DIR}/wintun/bin/${SENCD_WINTUN_ARCH}/wintun.dll")
	if (NOT EXISTS "${SENCD_WINTUN_DLL}")
		message(FATAL_ERROR
			"Wintun DLL not found at ${SENCD_WINTUN_DLL}. "
			"Download the official Wintun archive and extract it in the project directory."
		)
	endif()

	pkg_get_variable(SODIUM_PREFIX libsodium prefix)
	pkg_get_variable(ZSTD_PREFIX libzstd prefix)
	file(GLOB SODIUM_RUNTIME_DLLS "${SODIUM_PREFIX}/bin/libsodium*.dll")
	file(GLOB ZSTD_RUNTIME_DLLS "${ZSTD_PREFIX}/bin/*zstd*.dll")
	set(SENCD_RUNTIME_DLLS ${SODIUM_RUNTIME_DLLS} ${ZSTD_RUNTIME_DLLS})
	list(APPEND SENCD_RUNTIME_DLLS "${SENCD_WINTUN_DLL}")
	if (GTK4_FOUND)
		file(GLOB GTK4_RUNTIME_DLLS
			"${GTK4_PREFIX}/bin/*.dll"
		)
		list(APPEND SENCD_RUNTIME_DLLS ${GTK4_RUNTIME_DLLS})
	endif()

	if (SENCD_RUNTIME_DLLS)
		if (CMAKE_CONFIGURATION_TYPES)
			set(SENCD_TARGET_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
		else()
			set(SENCD_TARGET_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")
		endif()
		add_custom_target(sencd-stage-runtime
			COMMAND ${CMAKE_COMMAND} -E make_directory
				"${SENCD_TARGET_OUTPUT_DIR}"
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				${SENCD_RUNTIME_DLLS}
				"${SENCD_TARGET_OUTPUT_DIR}"
			VERBATIM
		)
		add_dependencies(sencd-client sencd-stage-runtime)
		add_dependencies(sencd-server sencd-stage-runtime)
		if (GTK4_FOUND)
			add_dependencies(sencd-client-gui sencd-stage-runtime)
		endif()
	endif()

endif()

if (GTK4_FOUND)
	foreach(runtime_dir ${SENCD_GTK_RUNTIME_DATA_DIRS})
		if (EXISTS "${GTK4_PREFIX}/${runtime_dir}")
			add_custom_command(TARGET sencd-client-gui POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_directory
					"${GTK4_PREFIX}/${runtime_dir}"
					"$<TARGET_FILE_DIR:sencd-client-gui>/${runtime_dir}"
				VERBATIM
			)
		endif()
	endforeach()

	set(SENCD_GUI_LOGO "${CMAKE_SOURCE_DIR}/media/sencd-logo.png")
	if (NOT EXISTS "${SENCD_GUI_LOGO}")
		message(FATAL_ERROR "GUI logo not found at ${SENCD_GUI_LOGO}")
	endif()

	if (WIN32)
		set(SENCD_GUI_ICON "${CMAKE_SOURCE_DIR}/media/sencd-logo.ico")
		if (NOT EXISTS "${SENCD_GUI_ICON}")
			message(FATAL_ERROR "Windows GUI icon not found at ${SENCD_GUI_ICON}")
		endif()
		file(TO_CMAKE_PATH "${SENCD_GUI_ICON}" SENCD_GUI_ICON_RC_PATH)
		configure_file(
			main/client_gui.rc.in
			"${CMAKE_CURRENT_BINARY_DIR}/sencd-client-gui.rc"
			@ONLY
		)
		target_sources(sencd-client-gui PRIVATE
			"${CMAKE_CURRENT_BINARY_DIR}/sencd-client-gui.rc"
		)
	endif()

	add_custom_command(TARGET sencd-client-gui POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E make_directory
			"$<TARGET_FILE_DIR:sencd-client-gui>/share/icons/hicolor/128x128/apps"
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"${SENCD_GUI_LOGO}"
			"$<TARGET_FILE_DIR:sencd-client-gui>/share/icons/hicolor/128x128/apps/sencd.png"
		VERBATIM
	)
endif()
