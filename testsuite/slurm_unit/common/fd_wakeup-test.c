/*****************************************************************************\
 *  fd_wakeup-test.c - Tests for fd_wakeup_create() and fd_wakeup_signal()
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
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdlib.h>
#include <unistd.h>

#include "slurm/slurm_errno.h"

#include "src/common/fd.h"
#include "src/common/log.h"

#include <check.h>

typedef int (*create_func_t)(int *read_fd, int *write_fd);

static bool _is_cloexec(int fd)
{
	int flags = fcntl(fd, F_GETFD);

	ck_assert_int_ge(flags, 0);
	return (flags & FD_CLOEXEC);
}

static bool _is_nonblock(int fd)
{
	int flags = fcntl(fd, F_GETFL);

	ck_assert_int_ge(flags, 0);
	return (flags & O_NONBLOCK);
}

static bool _is_readable(int fd)
{
	struct pollfd pfd = { .fd = fd, .events = POLLIN };

	ck_assert_int_ge(poll(&pfd, 1, 0), 0);
	return (pfd.revents & POLLIN);
}

static void _test_wakeup(create_func_t func)
{
	int read_fd = -1, write_fd = -1;

	ck_assert_int_eq(func(&read_fd, &write_fd), SLURM_SUCCESS);
	ck_assert_int_ge(read_fd, 0);
	ck_assert_int_ge(write_fd, 0);

	ck_assert_msg(_is_cloexec(read_fd), "read_fd close-on-exec not set");
	ck_assert_msg(_is_cloexec(write_fd), "write_fd close-on-exec not set");
	ck_assert_msg(_is_nonblock(read_fd), "read_fd O_NONBLOCK not set");
	ck_assert_msg(_is_nonblock(write_fd), "write_fd O_NONBLOCK not set");

	ck_assert_msg(!_is_readable(read_fd), "readable before any signal");

	ck_assert_int_eq(fd_wakeup_signal(write_fd), SLURM_SUCCESS);
	ck_assert_msg(_is_readable(read_fd), "not readable after signal");

	/* Nothing reads read_fd, so it stays readable */
	ck_assert_msg(_is_readable(read_fd), "not readable a second time");

	/* Enough signals to fill a pipe, which must not count as an error */
	for (int i = 0; i < 100000; i++)
		ck_assert_int_eq(fd_wakeup_signal(write_fd), SLURM_SUCCESS);
	ck_assert_msg(_is_readable(read_fd), "not readable when full");

	close(read_fd);
	if (write_fd != read_fd)
		close(write_fd);

	/* Errors are returned with errno set */
	errno = 0;
	ck_assert_int_eq(fd_wakeup_signal(write_fd), SLURM_ERROR);
	ck_assert_int_eq(errno, EBADF);
}

START_TEST(test_wakeup_default)
{
	_test_wakeup(fd_wakeup_create);
}
END_TEST

START_TEST(test_wakeup_pipe)
{
	_test_wakeup(fd_wakeup_create_pipe);
}
END_TEST

int main(void)
{
	int number_failed;
	log_options_t log_opts = LOG_OPTS_INITIALIZER;

	log_opts.stderr_level = LOG_LEVEL_DEBUG5;
	log_init("fd_wakeup-test", log_opts, 0, NULL);

	Suite *s = suite_create("fd_wakeup");
	TCase *tc_core = tcase_create("fd_wakeup");

	tcase_add_test(tc_core, test_wakeup_default);
	tcase_add_test(tc_core, test_wakeup_pipe);

	suite_add_tcase(s, tc_core);

	SRunner *sr = srunner_create(s);

	srunner_run_all(sr, CK_ENV);
	number_failed = srunner_ntests_failed(sr);
	srunner_free(sr);

	return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
