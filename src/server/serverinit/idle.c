#include "idle.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

//--============
// -- GLOBALS
//--============

static int idle_f = 0;

//--============
// -- PRIVATE
//--============

#ifndef _WIN32
/// @brief enable raw mode
/// @param *old
static void enable_raw_mode(struct termios *old) {
	struct termios raw;
	tcgetattr(STDIN_FILENO, old);
	raw = *old;
	raw.c_lflag &= ~(ICANON | ECHO);
	tcsetattr(STDIN_FILENO, TCSANOW, &raw);
}

/// @brief disable raw mode
/// @param *old
static void disable_raw_mode(struct termios *old) {
	tcsetattr(STDIN_FILENO, TCSANOW, old);
}
#endif

//--============
// -- LOGIC
//--============

void idle_mode(char **argv) {
#ifndef _WIN32
	struct termios old;
	enable_raw_mode(&old);
#endif

	idle_f = 1;

	cmd_clear(argv);
	printf("C-x to exit\n\n");

	while (1) {
#ifdef _WIN32
		int ch = _getch();
#else
		int ch = getchar();
#endif
		if (ch == EXIT_KEY)
			break;
	}

	idle_f = 0;

#ifndef _WIN32
	disable_raw_mode(&old);
#endif
	cmd_clear(argv);
}

int is_idle(void) { return idle_f; }
