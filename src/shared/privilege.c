#include "privilege.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static wchar_t *windows_quote_arguments(int argc, char **argv) {
	size_t capacity = 1;
	for (int i = 1; i < argc; i++) {
		int length = MultiByteToWideChar(CP_UTF8, 0, argv[i], -1, NULL, 0);
		if (length <= 0 || (size_t)length > (SIZE_MAX - capacity - 3) / 2)
			return NULL;
		capacity += (size_t)length * 2 + 3;
	}

	wchar_t *command_line = calloc(capacity, sizeof(*command_line));
	if (command_line == NULL)
		return NULL;
	wchar_t *output = command_line;

	for (int i = 1; i < argc; i++) {
		int length = MultiByteToWideChar(CP_UTF8, 0, argv[i], -1, NULL, 0);
		wchar_t *argument = malloc((size_t)length * sizeof(*argument));
		if (argument == NULL ||
				MultiByteToWideChar(CP_UTF8, 0, argv[i], -1, argument, length) == 0) {
			free(argument);
			free(command_line);
			return NULL;
		}

		if (i > 1)
			*output++ = L' ';
		*output++ = L'"';
		size_t backslashes = 0;
		for (const wchar_t *current = argument; *current != L'\0'; current++) {
			if (*current == L'\\') {
				backslashes++;
				continue;
			}
			if (*current == L'"') {
				for (size_t j = 0; j < backslashes * 2 + 1; j++)
					*output++ = L'\\';
			} else {
				for (size_t j = 0; j < backslashes; j++)
					*output++ = L'\\';
			}
			*output++ = *current;
			backslashes = 0;
		}
		for (size_t j = 0; j < backslashes * 2; j++)
			*output++ = L'\\';
		*output++ = L'"';
		free(argument);
	}

	*output = L'\0';
	return command_line;
}

int platform_elevate_if_needed(int argc, char **argv) {
	SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
	PSID administrators = NULL;
	if (!AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID,
				DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &administrators)) {
		fprintf(stderr, "sencd-client: Could not check Administrator privileges (error %lu)\n",
				(unsigned long)GetLastError());
		return -1;
	}

	BOOL is_administrator = FALSE;
	BOOL checked = CheckTokenMembership(NULL, administrators, &is_administrator);
	FreeSid(administrators);
	if (!checked) {
		fprintf(stderr, "sencd-client: Could not check Administrator privileges (error %lu)\n",
				(unsigned long)GetLastError());
		return -1;
	}
	if (is_administrator)
		return 0;

	wchar_t executable[32768];
	DWORD path_length = GetModuleFileNameW(NULL, executable,
			(DWORD)(sizeof(executable) / sizeof(executable[0])));
	wchar_t *arguments = windows_quote_arguments(argc, argv);
	if (path_length == 0 ||
			path_length >= sizeof(executable) / sizeof(executable[0]) ||
			arguments == NULL) {
		fprintf(stderr, "sencd-client: Could not prepare the elevated launch request\n");
		free(arguments);
		return -1;
	}

	SHELLEXECUTEINFOW launch = {0};
	launch.cbSize = sizeof(launch);
	launch.fMask = SEE_MASK_NOCLOSEPROCESS;
	launch.lpVerb = L"runas";
	launch.lpFile = executable;
	launch.lpParameters = arguments;
	launch.nShow = SW_SHOWNORMAL;
	BOOL started = ShellExecuteExW(&launch);
	free(arguments);
	if (!started) {
		DWORD error = GetLastError();
		fprintf(stderr, error == ERROR_CANCELLED
				? "sencd-client: Administrator permission was not granted\n"
				: "sencd-client: Could not request Administrator privileges (error %lu)\n",
				(unsigned long)error);
		return -1;
	}
	if (launch.hProcess != NULL)
		CloseHandle(launch.hProcess);
	return 1;
}

#else
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int platform_elevate_if_needed(int argc, char **argv) {
	if (geteuid() == 0)
		return 0;

	char executable[4096];
	ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
	if (length < 0 || (size_t)length >= sizeof(executable) - 1) {
		fprintf(stderr, "sencd-client: Unable to resolve the client executable path\n");
		return -1;
	}
	executable[length] = '\0';

	char **elevated_argv = calloc((size_t)argc + 2, sizeof(*elevated_argv));
	if (elevated_argv == NULL) {
		fprintf(stderr, "sencd-client: Unable to allocate elevated launch arguments\n");
		return -1;
	}

	elevated_argv[0] = "pkexec";
	elevated_argv[1] = executable;
	for (int i = 1; i < argc; i++)
		elevated_argv[i + 1] = argv[i];

	execvp(elevated_argv[0], elevated_argv);
	fprintf(stderr, "sencd-client: Unable to launch pkexec: %s\n", strerror(errno));
	free(elevated_argv);
	return -1;
}
#endif
