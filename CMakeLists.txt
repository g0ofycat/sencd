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

target_link_libraries(sencd-client PRIVATE
	PkgConfig::SODIUM
	PkgConfig::ZSTD
	${PLATFORM_LIBS}
)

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
	if (SENCD_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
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

	if (SENCD_RUNTIME_DLLS)
		foreach(target sencd-client sencd-server)
			add_custom_command(TARGET ${target} POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different
					${SENCD_RUNTIME_DLLS}
					"$<TARGET_FILE_DIR:${target}>"
				VERBATIM
			)
		endforeach()
	endif()
endif()
