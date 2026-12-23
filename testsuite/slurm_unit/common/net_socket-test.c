/*****************************************************************************\
 *  net_socket-test.c - Tests for net_socket() and net_accept()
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

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "src/common/log.h"
#include "src/common/net.h"

#include <check.h>

typedef int (*socket_func_t)(int domain, int type, int protocol,
			     bool nonblock);
typedef int (*accept_func_t)(int fd, struct sockaddr *addr,
			     socklen_t *addrlen, bool nonblock);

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

static void _test_socket(socket_func_t func)
{
	for (int nonblock = 0; nonblock <= 1; nonblock++) {
		int fd = func(AF_UNIX, SOCK_STREAM, 0, nonblock);

		ck_assert_int_ge(fd, 0);
		ck_assert_msg(_is_cloexec(fd), "close-on-exec not set");
		ck_assert_int_eq(_is_nonblock(fd), nonblock);
		close(fd);
	}

	/* Errors are returned with errno set */
	errno = 0;
	ck_assert_int_eq(func(-1, SOCK_STREAM, 0, false), -1);
	ck_assert_int_ne(errno, 0);
}

/*
 * Accept from a non-blocking listening socket: BSD and macOS accept() copy
 * O_NONBLOCK to the new socket and Linux accept4() does not, so this checks
 * that the result follows nonblock either way.
 */
static void _test_accept(socket_func_t sfunc, accept_func_t afunc)
{
	for (int nonblock = 0; nonblock <= 1; nonblock++) {
		struct sockaddr_in addr = {
			.sin_family = AF_INET,
			.sin_addr.s_addr = htonl(INADDR_LOOPBACK),
		};
		socklen_t len = sizeof(addr);
		int listen_fd, client_fd, fd;

		listen_fd = sfunc(AF_INET, SOCK_STREAM, 0, true);
		ck_assert_int_ge(listen_fd, 0);
		ck_assert(!bind(listen_fd, (struct sockaddr *) &addr,
				sizeof(addr)));
		ck_assert(!getsockname(listen_fd, (struct sockaddr *) &addr,
				       &len));
		ck_assert(!listen(listen_fd, 1));

		client_fd = socket(AF_INET, SOCK_STREAM, 0);
		ck_assert_int_ge(client_fd, 0);
		ck_assert(!connect(client_fd, (struct sockaddr *) &addr,
				   sizeof(addr)));

		len = sizeof(addr);
		do {
			fd = afunc(listen_fd, (struct sockaddr *) &addr, &len,
				   nonblock);
		} while ((fd < 0) && ((errno == EAGAIN) ||
				      (errno == EWOULDBLOCK) ||
				      (errno == EINTR)));

		ck_assert_int_ge(fd, 0);
		ck_assert_msg(_is_cloexec(fd), "close-on-exec not set");
		ck_assert_int_eq(_is_nonblock(fd), nonblock);

		close(fd);
		close(client_fd);
		close(listen_fd);
	}

	/* Errors are returned with errno set */
	errno = 0;
	ck_assert_int_eq(afunc(-1, NULL, NULL, false), -1);
	ck_assert_int_eq(errno, EBADF);
}

START_TEST(test_socket_default)
{
	_test_socket(net_socket);
}
END_TEST

START_TEST(test_socket_fcntl)
{
	_test_socket(net_socket_fcntl);
}
END_TEST

START_TEST(test_accept_default)
{
	_test_accept(net_socket, net_accept);
}
END_TEST

START_TEST(test_accept_fcntl)
{
	_test_accept(net_socket_fcntl, net_accept_fcntl);
}
END_TEST

int main(void)
{
	int number_failed;
	log_options_t log_opts = LOG_OPTS_INITIALIZER;

	log_opts.stderr_level = LOG_LEVEL_DEBUG5;
	log_init("net_socket-test", log_opts, 0, NULL);

	Suite *s = suite_create("net_socket");
	TCase *tc_core = tcase_create("net_socket");

	tcase_add_test(tc_core, test_socket_default);
	tcase_add_test(tc_core, test_socket_fcntl);
	tcase_add_test(tc_core, test_accept_default);
	tcase_add_test(tc_core, test_accept_fcntl);

	suite_add_tcase(s, tc_core);

	SRunner *sr = srunner_create(s);

	srunner_run_all(sr, CK_ENV);
	number_failed = srunner_ntests_failed(sr);
	srunner_free(sr);

	return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
