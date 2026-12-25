// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/shared/thread.h: Small thread compatibility helpers
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#ifndef THREAD_H
#define THREAD_H

#include <stdlib.h>

#ifdef _WIN32
#include <windows.h>

typedef CRITICAL_SECTION thread_mutex_t;
typedef HANDLE thread_t;

static inline int thread_mutex_init(thread_mutex_t *mutex) {
	InitializeCriticalSection(mutex);
	return 0;
}

static inline int thread_mutex_destroy(thread_mutex_t *mutex) {
	DeleteCriticalSection(mutex);
	return 0;
}

static inline int thread_mutex_lock(thread_mutex_t *mutex) {
	EnterCriticalSection(mutex);
	return 0;
}

static inline int thread_mutex_unlock(thread_mutex_t *mutex) {
	LeaveCriticalSection(mutex);
	return 0;
}

typedef struct {
	void *(*fn)(void *);
	void *arg;
} thread_start_t;

static inline DWORD WINAPI thread_start_win(LPVOID param) {
	thread_start_t start = *(thread_start_t *)param;
	free(param);
	start.fn(start.arg);
	return 0;
}

static inline int thread_create(thread_t *thread, void *(*fn)(void *), void *arg) {
	thread_start_t *start = (thread_start_t *)malloc(sizeof(*start));
	if (start == NULL)
		return 1;

	start->fn = fn;
	start->arg = arg;
	*thread = CreateThread(NULL, 0, thread_start_win, start, 0, NULL);
	if (*thread == NULL) {
		free(start);
		return 1;
	}

	return 0;
}

static inline int thread_join(thread_t thread, void **value) {
	(void)value;
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
	return 0;
}

static inline int thread_detach(thread_t thread) {
	return CloseHandle(thread) ? 0 : 1;
}
#else
#include <pthread.h>

typedef pthread_mutex_t thread_mutex_t;
typedef pthread_t thread_t;

static inline int thread_mutex_init(thread_mutex_t *mutex) {
	return pthread_mutex_init(mutex, NULL);
}

static inline int thread_mutex_destroy(thread_mutex_t *mutex) {
	return pthread_mutex_destroy(mutex);
}

static inline int thread_mutex_lock(thread_mutex_t *mutex) {
	return pthread_mutex_lock(mutex);
}

static inline int thread_mutex_unlock(thread_mutex_t *mutex) {
	return pthread_mutex_unlock(mutex);
}

static inline int thread_create(thread_t *thread, void *(*fn)(void *), void *arg) {
	return pthread_create(thread, NULL, fn, arg);
}

static inline int thread_join(thread_t thread, void **value) {
	return pthread_join(thread, value);
}

static inline int thread_detach(thread_t thread) {
	return pthread_detach(thread);
}
#endif

#endif
