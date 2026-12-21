/*****************************************************************************\
 *  signal_timer.h - Timer that raises a signal at an absolute time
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

#ifndef _COMMON_SIGNAL_TIMER_H_
#define _COMMON_SIGNAL_TIMER_H_

#include <time.h>

/*
 * A one-shot timer that sends a signal to the whole process when
 * CLOCK_REALTIME reaches an absolute time, like a POSIX timer created with
 * SIGEV_SIGNAL and armed with TIMER_ABSTIME.
 *
 * Where the system has POSIX timers (timer_create()) they are used.
 * Elsewhere, such as macOS, a thread waits for the deadline and then sends
 * the signal with kill(). Both behave the same: the signal is
 * process-directed, the timer is not inherited across fork(), and it is
 * independent of alarm() and setitimer().
 *
 * All functions return 0 on success, or -1 with errno set.
 */

typedef struct signal_timer signal_timer_t;

/* Create a disarmed timer that will send signo */
extern int signal_timer_create(int signo, signal_timer_t **timer_ptr);

/*
 * Arm the timer to fire at the absolute CLOCK_REALTIME time when, replacing
 * any earlier setting. A time in the past fires at once. A zero time
 * ({0, 0}) disarms the timer.
 */
extern int signal_timer_set(signal_timer_t *timer, const struct timespec when);

/* Disarm and free the timer */
extern int signal_timer_delete(signal_timer_t *timer);

/*
 * Create a timer that always uses the thread implementation, even where
 * POSIX timers exist, so that it can be tested on every platform. Set and
 * delete it with the functions above.
 */
extern int signal_timer_create_thread(int signo, signal_timer_t **timer_ptr);

#endif /* _COMMON_SIGNAL_TIMER_H_ */
