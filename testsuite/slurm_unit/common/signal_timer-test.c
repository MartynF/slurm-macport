/*****************************************************************************\
 *  signal_timer-test.c - Tests for src/common/signal_timer.c
 *****************************************************************************
 *  Copyright (C) 2026 Martyn Foster.
 *
 *  This file is part of Slurm, a resource management program.
 *  For details, see <https://slurm.schedmd.com/>.
 *  Please also read the included file: DISCLAIMER.
 *
 *  Slurm is free software; you can redistribute it and/or modify it under
 *  the terms of the GNU General Public License as published by the Free
 *  Software Foundation; either version 2 of the License, or (at your option)
 *  any later version.
 *
 *  In addition, as a special exception, the copyright holders give permission
 *  to link the code of portions of this program with the OpenSSL library under
 *  certain conditions as described in each individual source file, and
 *  distribute linked combinations including the two. You must obey the GNU
 *  General Public License in all respects for all of the code used other than
 *  OpenSSL. If you modify file(s) with this exception, you may extend this
 *  exception to your version of the file(s), but you are not obligated to do
 *  so. If you do not wish to do so, delete this exception statement from your
 *  version.  If you delete this exception statement from all source files in
 *  the program, then also delete it here.
 *
 *  Slurm is distributed in the hope that it will be useful, but WITHOUT ANY
 *  WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 *  FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 *  details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with Slurm; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA.
\*****************************************************************************/

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <time.h>

#include "src/common/log.h"
#include "src/common/signal_timer.h"

#include <check.h>

/*
 * check uses SIGALRM for its own test timeouts, so test with SIGUSR1.
 *
 * Timing assertions only check what cannot be flaky on a loaded machine: a
 * timer never fires before its deadline, and it fires within a generous
 * bound after it.
 */
#define TEST_SIGNAL SIGUSR1
#define MS (1000L * 1000L)
#define FIRE_BOUND_MS 2000

typedef int (*create_func_t)(int signo, signal_timer_t **timer_ptr);

static volatile sig_atomic_t fired = 0;
static struct timespec fired_at = { 0 };

static void _handler(int signo)
{
	/* clock_gettime() is async-signal-safe */
	(void) clock_gettime(CLOCK_REALTIME, &fired_at);
	fired++;
}

static void _install_handler(void)
{
	struct sigaction sa = { .sa_handler = _handler };
	sigset_t set;

	sigemptyset(&sa.sa_mask);
	ck_assert(!sigaction(TEST_SIGNAL, &sa, NULL));
	sigemptyset(&set);
	sigaddset(&set, TEST_SIGNAL);
	ck_assert(!pthread_sigmask(SIG_UNBLOCK, &set, NULL));
	fired = 0;
}

static struct timespec _from_now(long ms)
{
	struct timespec ts;

	ck_assert(!clock_gettime(CLOCK_REALTIME, &ts));
	ts.tv_sec += ms / 1000;
	ts.tv_nsec += (ms % 1000) * MS;
	if (ts.tv_nsec >= 1000 * MS) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000 * MS;
	}
	return ts;
}

static bool _not_before(const struct timespec a, const struct timespec b)
{
	return ((a.tv_sec > b.tv_sec) ||
		((a.tv_sec == b.tv_sec) && (a.tv_nsec >= b.tv_nsec)));
}

static void _sleep_ms(long ms)
{
	struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * MS };

	while (nanosleep(&ts, &ts) && (errno == EINTR))
		;
}

/* Wait up to ms for the signal count to reach count */
static bool _wait_for(int count, long ms)
{
	for (long waited = 0; waited < ms; waited++) {
		if (fired >= count)
			return true;
		_sleep_ms(1);
	}
	return (fired >= count);
}

static void _test_fires(create_func_t create)
{
	signal_timer_t *timer = NULL;
	struct timespec when;

	_install_handler();
	ck_assert(!create(TEST_SIGNAL, &timer));

	when = _from_now(50);
	ck_assert(!signal_timer_set(timer, when));
	ck_assert_msg(_wait_for(1, FIRE_BOUND_MS), "timer did not fire");
	ck_assert_msg(_not_before(fired_at, when), "timer fired early");

	/* One-shot: it must not fire again */
	_sleep_ms(200);
	ck_assert_int_eq(fired, 1);

	ck_assert(!signal_timer_delete(timer));
}

static void _test_past(create_func_t create)
{
	signal_timer_t *timer = NULL;

	_install_handler();
	ck_assert(!create(TEST_SIGNAL, &timer));

	ck_assert(!signal_timer_set(timer, _from_now(-1000)));
	ck_assert_msg(_wait_for(1, FIRE_BOUND_MS), "past time did not fire");

	ck_assert(!signal_timer_delete(timer));
}

static void _test_disarm(create_func_t create)
{
	signal_timer_t *timer = NULL;

	_install_handler();
	ck_assert(!create(TEST_SIGNAL, &timer));

	ck_assert(!signal_timer_set(timer, _from_now(100)));
	ck_assert(!signal_timer_set(timer, (struct timespec) { 0 }));
	_sleep_ms(300);
	ck_assert_int_eq(fired, 0);

	ck_assert(!signal_timer_delete(timer));
}

static void _test_rearm_later(create_func_t create)
{
	signal_timer_t *timer = NULL;
	struct timespec later;

	_install_handler();
	ck_assert(!create(TEST_SIGNAL, &timer));

	ck_assert(!signal_timer_set(timer, _from_now(50)));
	later = _from_now(300);
	ck_assert(!signal_timer_set(timer, later));

	/* The first deadline was replaced, so nothing may fire before later */
	ck_assert_msg(_wait_for(1, FIRE_BOUND_MS), "timer did not fire");
	ck_assert_msg(_not_before(fired_at, later), "old deadline fired");
	_sleep_ms(100);
	ck_assert_int_eq(fired, 1);

	ck_assert(!signal_timer_delete(timer));
}

static void _test_rearm_earlier(create_func_t create)
{
	signal_timer_t *timer = NULL;

	_install_handler();
	ck_assert(!create(TEST_SIGNAL, &timer));

	ck_assert(!signal_timer_set(timer, _from_now(60 * 1000)));
	ck_assert(!signal_timer_set(timer, _from_now(50)));
	ck_assert_msg(_wait_for(1, FIRE_BOUND_MS), "earlier time did not fire");

	ck_assert(!signal_timer_delete(timer));
}

static void _test_delete_armed(create_func_t create)
{
	signal_timer_t *timer = NULL;

	_install_handler();
	ck_assert(!create(TEST_SIGNAL, &timer));

	ck_assert(!signal_timer_set(timer, _from_now(100)));
	ck_assert(!signal_timer_delete(timer));
	_sleep_ms(300);
	ck_assert_int_eq(fired, 0);
}

static void _test_invalid(create_func_t create)
{
	signal_timer_t *timer = NULL;
	struct timespec bad = { .tv_sec = 1, .tv_nsec = 1000 * MS };

	ck_assert(!create(TEST_SIGNAL, &timer));

	errno = 0;
	ck_assert_int_eq(signal_timer_set(timer, bad), -1);
	ck_assert_int_eq(errno, EINVAL);

	errno = 0;
	ck_assert_int_eq(signal_timer_set(NULL, _from_now(10)), -1);
	ck_assert_int_eq(errno, EINVAL);

	ck_assert(!signal_timer_delete(timer));
}

/* Run each case against the default and the thread implementation */
#define BOTH(name)						\
	START_TEST(name##_default)				\
	{							\
		name(signal_timer_create);			\
	}							\
	END_TEST						\
	START_TEST(name##_thread)				\
	{							\
		name(signal_timer_create_thread);		\
	}							\
	END_TEST

BOTH(_test_fires)
BOTH(_test_past)
BOTH(_test_disarm)
BOTH(_test_rearm_later)
BOTH(_test_rearm_earlier)
BOTH(_test_delete_armed)
BOTH(_test_invalid)

#define ADD_BOTH(tc, name)				\
	do {						\
		tcase_add_test(tc, name##_default);	\
		tcase_add_test(tc, name##_thread);	\
	} while (0)

int main(void)
{
	int number_failed;
	log_options_t log_opts = LOG_OPTS_INITIALIZER;

	log_opts.stderr_level = LOG_LEVEL_DEBUG5;
	log_init("signal_timer-test", log_opts, 0, NULL);

	Suite *s = suite_create("signal_timer");
	TCase *tc_core = tcase_create("signal_timer");

	tcase_set_timeout(tc_core, 10);
	ADD_BOTH(tc_core, _test_fires);
	ADD_BOTH(tc_core, _test_past);
	ADD_BOTH(tc_core, _test_disarm);
	ADD_BOTH(tc_core, _test_rearm_later);
	ADD_BOTH(tc_core, _test_rearm_earlier);
	ADD_BOTH(tc_core, _test_delete_armed);
	ADD_BOTH(tc_core, _test_invalid);

	suite_add_tcase(s, tc_core);

	SRunner *sr = srunner_create(s);

	srunner_run_all(sr, CK_ENV);
	number_failed = srunner_ntests_failed(sr);
	srunner_free(sr);

	return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
