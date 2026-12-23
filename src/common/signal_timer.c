/*****************************************************************************\
 *  signal_timer.c - Timer that raises a signal at an absolute time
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

#include "config.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

#include "slurm/slurm_errno.h"

#include "src/common/log.h"
#include "src/common/macros.h"
#include "src/common/signal_timer.h"
#include "src/common/xmalloc.h"

#define MAGIC_SIGNAL_TIMER 0x5a1e7171
#define NSEC_IN_SEC 1000000000L

struct signal_timer {
	int magic; /* MAGIC_SIGNAL_TIMER */
	bool use_thread; /* false: POSIX timer, true: thread */
#ifdef HAVE_TIMER_CREATE
	timer_t posix_timer;
#endif

	/* Thread implementation only, all protected by mutex */
	int signo;
	pthread_t tid;
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	bool armed; /* when is set and has not fired yet */
	bool shutdown; /* thread must exit */
	uint64_t generation; /* incremented on every set */
	struct timespec when;
};

static bool _is_zero(const struct timespec ts)
{
	return (!ts.tv_sec && !ts.tv_nsec);
}

static bool _is_valid(const struct timespec ts)
{
	return ((ts.tv_sec >= 0) && (ts.tv_nsec >= 0) &&
		(ts.tv_nsec < NSEC_IN_SEC));
}

static void _free_timer(signal_timer_t *timer)
{
	timer->magic = ~MAGIC_SIGNAL_TIMER;
	xfree(timer);
}

static void *_timer_thread(void *arg)
{
	signal_timer_t *timer = arg;

	slurm_mutex_lock(&timer->mutex);
	while (!timer->shutdown) {
		const uint64_t generation = timer->generation;
		const struct timespec when = timer->when;
		int rc;

		if (!timer->armed) {
			slurm_cond_wait(&timer->cond, &timer->mutex);
			continue;
		}

		rc = pthread_cond_timedwait(&timer->cond, &timer->mutex, &when);

		/*
		 * Only fire for the deadline this wait was for: the timer may
		 * have been re-armed, disarmed or deleted while waiting.
		 */
		if ((rc == ETIMEDOUT) && timer->armed && !timer->shutdown &&
		    (generation == timer->generation)) {
			const int signo = timer->signo;

			timer->armed = false;
			slurm_mutex_unlock(&timer->mutex);
			/* Process-directed, as SIGEV_SIGNAL would be */
			(void) kill(getpid(), signo);
			slurm_mutex_lock(&timer->mutex);
		} else if (rc && (rc != ETIMEDOUT)) {
			error("%s: pthread_cond_timedwait() failed: %s",
			      __func__, slurm_strerror(rc));
			timer->armed = false;
		}
	}
	slurm_mutex_unlock(&timer->mutex);

	return NULL;
}

extern int signal_timer_create_thread(int signo, signal_timer_t **timer_ptr)
{
	signal_timer_t *timer;
	sigset_t all, old;
	int rc;

	if (!timer_ptr || (signo <= 0) || (signo >= NSIG)) {
		errno = EINVAL;
		return -1;
	}

	timer = xmalloc(sizeof(*timer));
	timer->magic = MAGIC_SIGNAL_TIMER;
	timer->use_thread = true;
	timer->signo = signo;
	slurm_mutex_init(&timer->mutex);
	slurm_cond_init(&timer->cond, NULL);

	/*
	 * Start the thread with every signal blocked so that the signal it
	 * sends is always handled by another thread of the process.
	 */
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &old);
	rc = pthread_create(&timer->tid, NULL, _timer_thread, timer);
	pthread_sigmask(SIG_SETMASK, &old, NULL);

	if (rc) {
		slurm_cond_destroy(&timer->cond);
		slurm_mutex_destroy(&timer->mutex);
		_free_timer(timer);
		errno = rc;
		return -1;
	}

	*timer_ptr = timer;
	return 0;
}

extern int signal_timer_create(int signo, signal_timer_t **timer_ptr)
{
#ifdef HAVE_TIMER_CREATE
	signal_timer_t *timer;
	struct sigevent sevp = {
		.sigev_notify = SIGEV_SIGNAL,
		.sigev_signo = signo,
	};

	if (!timer_ptr) {
		errno = EINVAL;
		return -1;
	}

	timer = xmalloc(sizeof(*timer));
	timer->magic = MAGIC_SIGNAL_TIMER;
	sevp.sigev_value.sival_ptr = timer;

	if (timer_create(CLOCK_REALTIME, &sevp, &timer->posix_timer)) {
		const int err = errno;

		_free_timer(timer);
		errno = err;
		return -1;
	}

	*timer_ptr = timer;
	return 0;
#else
	return signal_timer_create_thread(signo, timer_ptr);
#endif
}

extern int signal_timer_set(signal_timer_t *timer, const struct timespec when)
{
	if (!timer || (timer->magic != MAGIC_SIGNAL_TIMER) ||
	    !_is_valid(when)) {
		errno = EINVAL;
		return -1;
	}

#ifdef HAVE_TIMER_CREATE
	if (!timer->use_thread) {
		const struct itimerspec spec = {
			.it_value = when,
		};

		/* A zero it_value disarms the timer */
		return timer_settime(timer->posix_timer, TIMER_ABSTIME, &spec,
				     NULL);
	}
#endif

	slurm_mutex_lock(&timer->mutex);
	timer->generation++;
	timer->armed = !_is_zero(when);
	timer->when = when;
	slurm_cond_signal(&timer->cond);
	slurm_mutex_unlock(&timer->mutex);

	return 0;
}

extern int signal_timer_delete(signal_timer_t *timer)
{
	int rc;

	if (!timer || (timer->magic != MAGIC_SIGNAL_TIMER)) {
		errno = EINVAL;
		return -1;
	}

#ifdef HAVE_TIMER_CREATE
	if (!timer->use_thread) {
		if (timer_delete(timer->posix_timer))
			return -1;
		_free_timer(timer);
		return 0;
	}
#endif

	slurm_mutex_lock(&timer->mutex);
	timer->shutdown = true;
	timer->armed = false;
	slurm_cond_signal(&timer->cond);
	slurm_mutex_unlock(&timer->mutex);

	if ((rc = pthread_join(timer->tid, NULL))) {
		errno = rc;
		return -1;
	}

	slurm_cond_destroy(&timer->cond);
	slurm_mutex_destroy(&timer->mutex);
	_free_timer(timer);

	return 0;
}
