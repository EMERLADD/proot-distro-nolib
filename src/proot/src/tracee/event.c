/* -*- c-set-style: "K&R"; c-basic-offset: 8 -*-
 *
 * This file is part of PRoot.
 *
 * Copyright (C) 2015 STMicroelectronics
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
 * 02110-1301 USA.
 */

#include <sys/uio.h>
#include <sched.h>      /* CLONE_*,  */
#include <sys/types.h>  /* pid_t, */
#include <sys/ptrace.h> /* ptrace(1), PTRACE_*, */
#include <sys/prctl.h>
#include <sys/types.h>  /* waitpid(2), */
#include <sys/wait.h>   /* waitpid(2), */
#include <sys/utsname.h> /* uname(2), */
#include <unistd.h>     /* fork(2), chdir(2), getpid(2), */
#include <string.h>     /* strcmp(3), */
#include <errno.h>      /* errno(3), */
#include <fcntl.h>      /* open, O_* */
#include <stdbool.h>    /* bool, true, false, */
#include <assert.h>     /* assert(3), */
#include <stdlib.h>     /* atexit(3), getenv(3), */
#include <talloc.h>     /* talloc_*, */
#include <inttypes.h>   /* PRI*, */

#include "build.h"
#include "cli/pdn_events.h"
#include "cli/pdn_exec_policy.h"
#include "tracee/event.h"
#include "tracee/profile.h"
#include "tracee/seccomp.h"
#include "tracee/mem.h"
#include "cli/note.h"
#include "path/path.h"
#include "path/binding.h"
#include "syscall/syscall.h"
#include "syscall/seccomp.h"
#include "ptrace/wait.h"
#include "extension/extension.h"
#include "execve/elf.h"

#include "attribute.h"
#include "compat.h"

static bool seccomp_after_ptrace_enter = false;
static bool stacked_filter;
static bool can_skip_stat_exit;
static volatile sig_atomic_t draining;
static PdnProfile counters;
PdnProfile *pdn_profile;

static void report_profile(void)
{
	if (!pdn_profile)
		return;
	fprintf(stderr, "pdn-profile stops=%" PRIu64 " seccomp_events=%" PRIu64
		" sigsys=%" PRIu64 " fallbacks=%" PRIu64 " bindings=%" PRIu64
		" comparisons=%" PRIu64 "\n", counters.stops, counters.events,
		counters.sigsys, counters.fallbacks, counters.bindings, counters.comparisons);
	for (int i = 0; i < PR_NB_SYSNUM; i++) {
		if (counters.traps[i])
			fprintf(stderr, "pdn-profile trap %s=%" PRIu64 "\n",
				stringify_sysnum(i), counters.traps[i]);
		if (counters.exits[i])
			fprintf(stderr, "pdn-profile exit %s=%" PRIu64 "\n",
				stringify_sysnum(i), counters.exits[i]);
		if (counters.entries[i])
			fprintf(stderr, "pdn-profile enter %s=%" PRIu64 "\n",
				stringify_sysnum(i), counters.entries[i]);
	}
}
static int launch_error_fd = -1;

static void collect_launch_error(void)
{
    int failure[2];
    int saved_errno = errno;
    if (launch_error_fd < 0) return;
    ssize_t count;
    do { count = read(launch_error_fd, failure, sizeof(failure)); } while (count < 0 && errno == EINTR);
    if (count == sizeof(failure))
        pdn_events_startup_problem(failure[0] ? "guest_exec" : "ptrace", failure[1]);
    if (count >= 0) { close(launch_error_fd); launch_error_fd = -1; }
    errno = saved_errno;
}

static void child_launch_error(int fd, int kind, int saved_errno)
{
    int failure[2] = {kind, saved_errno};
    ssize_t count;
    if (fd >= 0) {
        do { count = write(fd, failure, sizeof(failure)); } while (count < 0 && errno == EINTR);
    }
    _exit(EXIT_FAILURE);
}


#if defined(ARCH_ARM64) && defined(HAVE_SECCOMP_FILTER)
#include <sys/syscall.h>
#include <linux/elf.h>
#include <sys/stat.h>

/* Test the real filter on a disposable tracee. No guest code runs here.
 * An inherited ERRNO can hide a syscall from TRACE without raising SIGSYS,
 * so verify both event order and the child's results. */
static bool probe_filter(Tracee *tracee)
{
	static const int expected[] = { __NR_openat, __NR_newfstatat, __NR_execve, __NR_newfstatat };
	size_t index = 0;
	int status;
	pid_t pid = fork();
	if (pid < 0)
		return false;
	if (pid == 0) {
		struct stat st;
		char *const empty[] = { NULL };
		if (ptrace(PTRACE_TRACEME, 0, NULL, NULL) < 0)
			_exit(1);
		kill(getpid(), SIGSTOP);
		if (enable_syscall_filtering(tracee) < 0)
			_exit(2);
		int fd = syscall(__NR_openat, AT_FDCWD, "/dev/null", O_RDONLY | O_CLOEXEC, 0);
		if (fd < 0 || syscall(__NR_newfstatat, AT_FDCWD, "/dev/null", &st, 0) ||
		    !S_ISCHR(st.st_mode))
			_exit(3);
		if (syscall(__NR_execve, "", empty, empty) != -1 || errno != ENOENT)
			_exit(4);
		/* Test one-stop ENOENT delivery separately. Some devices do
		 * not allow changing the syscall number on a ptrace stop. */
		int rc = syscall(__NR_newfstatat, AT_FDCWD, "/dev/null", &st, 0);
		_exit(rc == -1 && errno == ENOENT ? 0 : 5);
	}

	bool ready = false;
	for (;;) {
		pid_t got;
		do { got = waitpid(pid, &status, __WALL); } while (got < 0 && errno == EINTR);
		if (got != pid)
			return false;
		if (WIFEXITED(status)) {
			if (index != sizeof(expected) / sizeof(*expected))
				return false;
			can_skip_stat_exit = WEXITSTATUS(status) == 0;
			return can_skip_stat_exit || WEXITSTATUS(status) == 5;
		}
		if (!WIFSTOPPED(status))
			return false;
		if (!ready) {
			if (WSTOPSIG(status) != SIGSTOP ||
			    ptrace(PTRACE_SETOPTIONS, pid, NULL, PTRACE_O_TRACESECCOMP) < 0)
				break;
			ready = true;
		} else {
			unsigned long flags;
			if ((status >> 8) != (SIGTRAP | PTRACE_EVENT_SECCOMP << 8) ||
			    index >= sizeof(expected) / sizeof(*expected) ||
			    ptrace(PTRACE_GETEVENTMSG, pid, NULL, &flags) < 0 ||
			    (expected[index] == __NR_execve && !(flags & FILTER_SYSEXIT)))
				break;
			struct user_regs_struct regs;
			struct iovec io = { &regs, sizeof(regs) };
			if (ptrace(PTRACE_GETREGSET, pid, NT_PRSTATUS, &io) < 0 ||
			    io.iov_len != sizeof(regs) || regs.regs[8] != (word_t)expected[index])
				break;
			if (++index == sizeof(expected) / sizeof(*expected)) {
				word_t nr = SYSCALL_AVOIDER;
				struct iovec num = { &nr, sizeof(nr) };
				regs.regs[0] = (word_t)-ENOENT;
				regs.regs[8] = nr;
				if (ptrace(PTRACE_SETREGSET, pid, NT_ARM_SYSTEM_CALL, &num) == 0 &&
				    ptrace(PTRACE_SETREGSET, pid, NT_PRSTATUS, &io) < 0)
					break;
			}
		}
		if (ptrace(PTRACE_CONT, pid, NULL, NULL) < 0)
			break;
	}
	kill(pid, SIGKILL);
	while (waitpid(pid, NULL, __WALL) < 0 && errno == EINTR) {}
	return false;
}
#endif

/**
 * Start @tracee->exe with the given @argv[].  This function
 * returns -errno if an error occurred, otherwise 0.
 */
int launch_process(Tracee *tracee, char *const argv[])
{
	char *const default_argv[] = { "-sh", NULL };
	long status;
	pid_t pid;
	int channel[2] = {-1, -1};
	const char *mode = getenv("PDN_ACCEL");
	const char *profile = getenv("PDN_PROFILE");
	bool disabled = getenv("PROOT_NO_SECCOMP") != NULL || (mode && !strcmp(mode, "off"));
	int inherited = disabled ? -1 : prctl(PR_GET_SECCOMP, 0, 0, 0, 0);
	stacked_filter = false;
	can_skip_stat_exit = false;
#if defined(ARCH_ARM64) && defined(HAVE_SECCOMP_FILTER)
	if (inherited == 2) {
		if (mode ? !strcmp(mode, "auto") : pdn_auto_accel)
			stacked_filter = probe_filter(tracee);
		else if (mode && !strcmp(mode, "experimental"))
			stacked_filter = true;
	}
#endif
	bool enable_seccomp = inherited == 0 || stacked_filter;
	if (profile && !strcmp(profile, "1")) {
		pdn_profile = &counters;
		fprintf(stderr, "pdn-profile filter=%s stat_skip=%d\n", disabled ? "off" :
			inherited == 0 ? "native" : stacked_filter ? "stacked" : "full", can_skip_stat_exit);
	}

	if (pdn_events_bootstrapping()) {
		if (pipe2(channel, O_CLOEXEC | O_NONBLOCK) < 0) {
			int saved_errno = errno;
			pdn_events_startup_problem("launch_pipe", saved_errno);
			return -saved_errno;
		}
	}

	/* Set pokedata workaround stub addr if needed. */
	mem_prepare_before_first_execve(tracee);

	/* Warn about open file descriptors. They won't be
	 * translated until they are closed. */
	if (tracee->verbose > 0)
		list_open_fd(tracee);

	pid = fork();
	switch(pid) {
	case -1: {
		int saved_errno = errno;
		if (channel[0] >= 0) { close(channel[0]); close(channel[1]); }
		pdn_events_startup_problem("launch_fork", saved_errno);
		errno = saved_errno;
		note(tracee, ERROR, SYSTEM, "fork()");
		return -saved_errno;
	}

	case 0: /* child */
		if (channel[0] >= 0) close(channel[0]);
		pdn_events_disable();
		/* Declare myself as ptraceable before executing the
		 * requested program. */
		status = ptrace(PTRACE_TRACEME, 0, NULL, NULL);
		if (status < 0) {
			int saved_errno = errno;
			note(tracee, ERROR, SYSTEM, "ptrace(TRACEME)");
			child_launch_error(channel[1], 0, saved_errno);
		}

		/* Synchronize with the tracer's event loop.  Without
		 * this trick the tracer only sees the "return" from
		 * the next execve(2) so PRoot wouldn't handle the
		 * interpreter/runner.  I also verified that strace
		 * does the same thing. */
		kill(getpid(), SIGSTOP);

		if (enable_seccomp)
			enable_syscall_filtering(tracee);

		/* Now process is ptraced, so the current rootfs is already the
		 * guest rootfs.  Note: Valgrind can't handle execve(2) on
		 * "foreign" binaries (ENOEXEC) but can handle execvp(3) on such
		 * binaries.  */
		execvp(tracee->exe, argv[0] != NULL ? argv : default_argv);
		int saved_errno = errno;
		note(tracee, ERROR, SYSTEM, "execve(\"%s\")", tracee->exe);
		child_launch_error(channel[1], 1, saved_errno);

	default: /* parent */
		if (channel[1] >= 0) close(channel[1]);
		launch_error_fd = channel[0];
		/* We know the pid of the first tracee now.  */
		tracee->pid = pid;
		return 0;
	}

	/* Never reached.  */
	return -ENOSYS;
}

/* Send the KILL signal to all tracees when PRoot has received a fatal
 * signal.  */
static void kill_all_tracees2(int signum, siginfo_t *siginfo UNUSED, void *ucontext UNUSED)
{
	note(NULL, WARNING, INTERNAL, "signal %d received from process %d",
		signum, siginfo->si_pid);
	draining = 1;
	kill_all_tracees();

	/* Exit immediately for system signals (segmentation fault,
	 * illegal instruction, ...), otherwise exit cleanly through
	 * the event loop.  */
	if (signum != SIGQUIT && signum != SIGTERM)
		_exit(EXIT_FAILURE);
}

/**
 * Helper for print_talloc_hierarchy().
 */
static void print_talloc_chunk(const void *ptr, int depth, int max_depth UNUSED,
			int is_ref, void *data UNUSED)
{
	const char *name;
	size_t count;
	size_t size;

	name = talloc_get_name(ptr);
	size = talloc_get_size(ptr);
	count = talloc_reference_count(ptr);

	if (depth == 0)
		return;

	while (depth-- > 1)
		fprintf(stderr, "\t");

	fprintf(stderr, "%-16s ", name);

	if (is_ref)
		fprintf(stderr, "-> %-8p", ptr);
	else {
		fprintf(stderr, "%-8p  %zd bytes  %zd ref'", ptr, size, count);

		if (name[0] == '$') {
			fprintf(stderr, "\t(\"%s\")", (char *)ptr);
		}
		if (name[0] == '@') {
			char **argv;
			int i;

			fprintf(stderr, "\t(");
			for (i = 0, argv = (char **)ptr; argv[i] != NULL; i++)
				fprintf(stderr, "\"%s\", ", argv[i]);
			fprintf(stderr, ")");
		}
		else if (strcmp(name, "Tracee") == 0) {
			fprintf(stderr, "\t(pid = %d, parent = %p)",
				((Tracee *)ptr)->pid, ((Tracee *)ptr)->parent);
		}
		else if (strcmp(name, "Bindings") == 0) {
			Tracee *tracee;

			tracee = TRACEE(ptr);

			if (ptr == tracee->fs->bindings.pending)
				fprintf(stderr, "\t(pending)");
			else if (ptr == tracee->fs->bindings.guest)
				fprintf(stderr, "\t(guest)");
			else if (ptr == tracee->fs->bindings.host)
				fprintf(stderr, "\t(host)");
		}
		else if (strcmp(name, "Binding") == 0) {
			Binding *binding = (Binding *)ptr;
			fprintf(stderr, "\t(%s:%s)", binding->host.path, binding->guest.path);
		}
	}

	fprintf(stderr, "\n");
}

/* Print on stderr the complete talloc hierarchy.  */
static void print_talloc_hierarchy(int signum, siginfo_t *siginfo UNUSED, void *ucontext UNUSED)
{
	switch (signum) {
	case SIGUSR1:
		talloc_report_depth_cb(NULL, 0, 100, print_talloc_chunk, NULL);
		break;

	case SIGUSR2:
		talloc_report_depth_file(NULL, 0, 100, stderr);
		break;

	default:
		break;
	}
}

static int last_exit_status = -1;

/**
 * Check if this instance of PRoot can *technically* handle @tracee.
 */
static void check_architecture(Tracee *tracee)
{
	struct utsname utsname;
	ElfHeader elf_header;
	char path[PATH_MAX];
	int status;

	if (tracee->exe == NULL)
		return;

	status = translate_path(tracee, path, AT_FDCWD, tracee->exe, false);
	if (status < 0)
		return;

	status = open_elf(path, &elf_header);
	if (status < 0)
		return;
	close(status);

	if (!IS_CLASS64(elf_header) || sizeof(word_t) == sizeof(uint64_t))
		return;

	note(tracee, ERROR, USER,
		"'%s' is a 64-bit program whereas this version of "
		"%s handles 32-bit programs only", path, tracee->tool_name);

	status = uname(&utsname);
	if (status < 0)
		return;

	if (strcmp(utsname.machine, "x86_64") != 0)
		return;

	note(tracee, INFO, USER,
		"Get a 64-bit version that supports 32-bit binaries here: "
		"http://static.proot.me/proot-x86_64");
}

/**
 * Wait then handle any event from any tracee.  This function returns
 * the exit status of the last terminated program.
 */
int event_loop()
{
	struct sigaction signal_action;
	long status;
	int signum;

	/* Kill all tracees when exiting.  */
	status = atexit(kill_all_tracees);
	if (status != 0)
		note(NULL, WARNING, INTERNAL, "atexit() failed");

	/* All signals are blocked when the signal handler is called.
	 * SIGINFO is used to know which process has signaled us and
	 * RESTART is used to restart waitpid(2) seamlessly.  */
	bzero(&signal_action, sizeof(signal_action));
	signal_action.sa_flags = SA_SIGINFO | SA_RESTART;
	status = sigfillset(&signal_action.sa_mask);
	if (status < 0)
		note(NULL, WARNING, SYSTEM, "sigfillset()");

	/* Handle all signals.  */
	for (signum = 0; signum < SIGRTMAX; signum++) {
		switch (signum) {
		case SIGQUIT:
		case SIGTERM:
		case SIGILL:
		case SIGABRT:
		case SIGFPE:
		case SIGSEGV:
			/* Kill all tracees on abnormal termination
			 * signals.  This ensures no process is left
			 * untraced.  */
			signal_action.sa_sigaction = kill_all_tracees2;
			break;

		case SIGUSR1:
		case SIGUSR2:
			/* Print on stderr the complete talloc
			 * hierarchy, useful for debug purpose.  */
			signal_action.sa_sigaction = print_talloc_hierarchy;
			break;

		case SIGCHLD:
		case SIGCONT:
		case SIGSTOP:
		case SIGTSTP:
		case SIGTTIN:
		case SIGTTOU:
			/* The default action is OK for these signals,
			 * they are related to tty and job control.  */
			continue;

		default:
			/* Ignore all other signals, including
			 * terminating ones (^C for instance). */
			signal_action.sa_sigaction = (void *)SIG_IGN;
			break;
		}

		status = sigaction(signum, &signal_action, NULL);
		if (status < 0 && errno != EINVAL)
			note(NULL, WARNING, SYSTEM, "sigaction(%d)", signum);
	}

	while (1) {
		int tracee_status;
		Tracee *tracee;
		int signal;
		pid_t pid;

		/* This is the only safe place to free tracees.  */
		free_terminated_tracees();

		/* Wait for the next tracee's stop. */
		pid = waitpid(-1, &tracee_status, __WALL);
		if (pid < 0) {
			collect_launch_error();
			if (errno != ECHILD) {
				note(NULL, ERROR, SYSTEM, "waitpid()");
				return EXIT_FAILURE;
			}
			break;
		}

		collect_launch_error();

		if (pdn_profile && WIFSTOPPED(tracee_status))
			counters.stops++;

		/* Get information about this tracee. */
		tracee = get_tracee(NULL, pid, true);
		assert(tracee != NULL);

		tracee->running = false;

		/* A child may stop before its parent's fork event. If --kill-on-exit
		 * already killed the parent, there will be no event to resume it. */
		if (draining && WIFSTOPPED(tracee_status) && tracee->exe == NULL) {
			kill(pid, SIGKILL);
			ptrace(PTRACE_CONT, pid, NULL, SIGKILL);
			continue;
		}
		if (tracee->killall_on_exit && (WIFEXITED(tracee_status) || WIFSIGNALED(tracee_status)))
			draining = 1;

		status = notify_extensions(tracee, NEW_STATUS, tracee_status, 0);
		if (status != 0)
			continue;

		if (tracee->as_ptracee.ptracer != NULL) {
			bool keep_stopped = handle_ptracee_event(tracee, tracee_status);
			if (keep_stopped)
				continue;
		}

		signal = handle_tracee_event(tracee, tracee_status);
		(void) restart_tracee(tracee, signal);
	}

	report_profile();
	return last_exit_status;
}

/**
 * Handle the current event (@tracee_status) of the given @tracee.
 * This function returns the "computed" signal that should be used to
 * restart the given @tracee.
 */
int handle_tracee_event(Tracee *tracee, int tracee_status)
{
	static bool seccomp_detected = false;
	static bool seccomp_after_ptrace_enter_checked = false;
	long status;
	int signal;
	bool sysexit_necessary;

	if (!seccomp_after_ptrace_enter_checked) {
		seccomp_after_ptrace_enter = getenv("PROOT_ASSUME_NEW_SECCOMP") != NULL;
		seccomp_after_ptrace_enter_checked = true;
	}

	/* When seccomp is enabled, all events are restarted in
	 * non-stop mode, but this default choice could be overwritten
	 * later if necessary.  The check against "sysexit_pending"
	 * ensures PTRACE_SYSCALL (used to hit the exit stage under
	 * seccomp) is not cleared due to an event that would happen
	 * before the exit stage, eg. PTRACE_EVENT_EXEC for the exit
	 * stage of execve(2).  */
	sysexit_necessary = tracee->sysexit_pending
				|| tracee->chain.syscalls != NULL
				|| tracee->restore_original_regs_after_seccomp_event;
	/* Don't overwrite restart_how if it is explicitly set
	 * elsewhere, i.e in the ptrace emulation when single
	 * stepping.  */
	if (tracee->restart_how == 0) {
		tracee->restart_how = tracee->seccomp == ENABLED && !sysexit_necessary
			? PTRACE_CONT : PTRACE_SYSCALL;
	}

	/* Not a signal-stop by default.  */
	signal = 0;

	if (WIFEXITED(tracee_status)) {
		if (tracee->vpid == 1) {
			pdn_events_startup_stopped(WEXITSTATUS(tracee_status), 0);
			pdn_events_guest_exit(WEXITSTATUS(tracee_status), 0);
		}
		last_exit_status = WEXITSTATUS(tracee_status);
		VERBOSE(tracee, 1,
			"vpid %" PRIu64 ": exited with status %d",
			tracee->vpid, last_exit_status);
		terminate_tracee(tracee);
	}
	else if (WIFSIGNALED(tracee_status)) {
		if (tracee->vpid == 1) {
			pdn_events_startup_stopped(-1, WTERMSIG(tracee_status));
			pdn_events_guest_exit(-1, WTERMSIG(tracee_status));
		}
		check_architecture(tracee);
		VERBOSE(tracee, (int) (tracee->vpid != 1),
			"vpid %" PRIu64 ": terminated with signal %d",
			tracee->vpid, WTERMSIG(tracee_status));
		terminate_tracee(tracee);
	}
	else if (WIFSTOPPED(tracee_status)) {
		/* Don't use WSTOPSIG() to extract the signal
		 * since it clears the PTRACE_EVENT_* bits. */
		signal = (tracee_status & 0xfff00) >> 8;

		switch (signal) {
			static bool deliver_sigtrap = false;

		case SIGTRAP: {
			const unsigned long default_ptrace_options = (
				PTRACE_O_TRACESYSGOOD	|
				PTRACE_O_TRACEFORK	|
				PTRACE_O_TRACEVFORK	|
				PTRACE_O_TRACEVFORKDONE	|
				PTRACE_O_TRACEEXEC	|
				PTRACE_O_TRACECLONE	|
				PTRACE_O_TRACEEXIT);

			/* Distinguish some events from others and
			 * automatically trace each new process with
			 * the same options.
			 *
			 * Note that only the first bare SIGTRAP is
			 * related to the tracing loop, others SIGTRAP
			 * carry tracing information because of
			 * TRACE*FORK/CLONE/EXEC.  */
			if (deliver_sigtrap)
				break;  /* Deliver this signal as-is.  */

			deliver_sigtrap = true;

			/* Try to enable seccomp mode 2...  */
			status = ptrace(PTRACE_SETOPTIONS, tracee->pid, NULL,
					default_ptrace_options | PTRACE_O_TRACESECCOMP);
			if (status < 0) {
				/* ... otherwise use default options only.  */
				status = ptrace(PTRACE_SETOPTIONS, tracee->pid, NULL,
						default_ptrace_options);
				if (status < 0) {
					int saved_errno = errno;
					if (tracee->vpid == 1 && pdn_events_bootstrapping()) {
						pdn_events_startup_problem("ptrace", saved_errno);
						kill(tracee->pid, SIGKILL);
						while (waitpid(tracee->pid, NULL, __WALL) < 0 && errno == EINTR) {}
						terminate_tracee(tracee);
					}
					errno = saved_errno;
					note(tracee, ERROR, SYSTEM, "ptrace(PTRACE_SETOPTIONS)");
					exit(EXIT_FAILURE);
				}
			}
		}
			/* Fall through. */
		case SIGTRAP | 0x80:
			signal = 0;

			/* This tracee got signaled then freed during the
			   sysenter stage but the kernel reports the sysexit
			   stage; just discard this spurious tracee/event.  */
			if (tracee->exe == NULL) {
				tracee->restart_how = PTRACE_CONT;
				return 0;
			}

			switch (tracee->seccomp) {
			case ENABLED:
				if (IS_IN_SYSENTER(tracee)) {
					/* sysenter: ensure the sysexit
					 * stage will be hit under seccomp.  */
					tracee->restart_how = PTRACE_SYSCALL;
					tracee->sysexit_pending = true;
				}
				else {
					/* sysexit: the next sysenter
					 * will be notified by seccomp.  */
					tracee->restart_how = PTRACE_CONT;
					tracee->sysexit_pending = false;
				}
				/* Fall through.  */
			case DISABLED:
				if (!tracee->seccomp_already_handled_enter)
				{
					bool was_sysenter = IS_IN_SYSENTER(tracee);

					translate_syscall(tracee);

					/* While reporting startup errors, observe the loader's
					 * mmap and close results too. PR_SET_NAME ends this phase. */
					if (!was_sysenter && tracee->vpid == 1 && pdn_events_loader_active())
						tracee->restart_how = PTRACE_SYSCALL;

					/* In case we've changed on enter sysnum to PR_void,
					 * seccomp check is happening after our change
					 * and seccomp policy raises SIGSYS on -1 syscall,
					 * set tracee flag to ignore next SIGSYS.  */
					if (was_sysenter) {
						tracee->skip_next_seccomp_signal = (
								seccomp_after_ptrace_enter &&
								get_sysnum(tracee, CURRENT) == PR_void);
					}

					/* Redeliver signal suppressed during
					 * syscall chain once it's finished.  */
					if (tracee->chain.suppressed_signal && tracee->chain.syscalls == NULL && !tracee->restore_original_regs_after_seccomp_event) {
						signal = tracee->chain.suppressed_signal;
						tracee->chain.suppressed_signal = 0;
						VERBOSE(tracee, 6, "vpid %" PRIu64 ": redelivering suppressed signal %d", tracee->vpid, signal);
					}
				}
				else {
					VERBOSE(tracee, 6, "skipping SIGTRAP for already handled sysenter");
					assert(!IS_IN_SYSENTER(tracee));
					assert(!seccomp_after_ptrace_enter);
					tracee->seccomp_already_handled_enter = false;
					tracee->restart_how = PTRACE_SYSCALL;
				}

				/* This syscall has disabled seccomp.  */
				if (tracee->seccomp == DISABLING) {
					tracee->restart_how = PTRACE_SYSCALL;
					tracee->seccomp = DISABLED;
				}

				break;

			case DISABLING:
				/* Seccomp was disabled by the
				 * previous syscall, but its sysenter
				 * stage was already handled.  */
				tracee->seccomp = DISABLED;
				if (IS_IN_SYSENTER(tracee))
					tracee->status = 1;
				break;
			}
			break;

		case SIGTRAP | PTRACE_EVENT_SECCOMP2 << 8:
		case SIGTRAP | PTRACE_EVENT_SECCOMP << 8: {
			unsigned long flags = 0;

			signal = 0;

			if (pdn_profile) counters.events++;
			if (!seccomp_detected) {
				tracee->seccomp = ENABLED;
				seccomp_detected = true;
				seccomp_after_ptrace_enter = !IS_IN_SYSENTER(tracee);
				VERBOSE(tracee, 1, "ptrace acceleration (seccomp mode 2, %s syscall order) enabled",
						seccomp_after_ptrace_enter ? "new" : "old");
			}

			tracee->skip_next_seccomp_signal = false;

			/* If kernel triggered seccomp event after we handled
			 * syscall enter, skip this event and continue as it didn't happen */
			if (seccomp_after_ptrace_enter && !IS_IN_SYSENTER(tracee))
			{
				tracee->restart_how = tracee->last_restart_how;
				VERBOSE(tracee, 6, "skipping PTRACE_EVENT_SECCOMP for already handled sysenter");

				/* "!IS_IN_SYSENTER(tracee)" in condition above means we have pending sysexit,
				 * so requesting to not be notified about it makes no sense */
				assert(tracee->restart_how != PTRACE_CONT);
				break;
			}

			assert(IS_IN_SYSENTER(tracee));

			/* Use the common ptrace flow if seccomp was
			 * explicitely disabled for this tracee.  */
			if (tracee->seccomp != ENABLED)
				break;

			status = ptrace(PTRACE_GETEVENTMSG, tracee->pid, NULL, &flags);
			if (status < 0)
				break;

			/* Use the common ptrace flow when
			 * sysexit has to be handled.  */
			if ((flags & FILTER_SYSEXIT) != 0 || sysexit_necessary) {
				tracee->restart_how = PTRACE_SYSCALL;
				if (seccomp_after_ptrace_enter) {
					tracee->allow_stat_skip = can_skip_stat_exit && !sysexit_necessary;
					translate_syscall(tracee);
					tracee->allow_stat_skip = false;
				}
				break;
			}

			/* Otherwise, handle the sysenter
			 * stage right now.  */
			tracee->restart_how = PTRACE_CONT;
			translate_syscall(tracee);

			/* This syscall has disabled seccomp, so move
			 * the ptrace flow back to the common path to
			 * ensure its sysexit will be handled.  */
			if (tracee->seccomp == DISABLING)
				tracee->restart_how = PTRACE_SYSCALL;

			if (!seccomp_after_ptrace_enter && tracee->restart_how == PTRACE_SYSCALL)
				tracee->seccomp_already_handled_enter = true;
			break;
		}

		case SIGTRAP | PTRACE_EVENT_VFORK << 8:
			signal = 0;
			(void) new_child(tracee, CLONE_VFORK);
			break;

		case SIGTRAP | PTRACE_EVENT_FORK  << 8:
		case SIGTRAP | PTRACE_EVENT_CLONE << 8:
			signal = 0;
			(void) new_child(tracee, 0);
			break;

		case SIGTRAP | PTRACE_EVENT_VFORK_DONE << 8:
		case SIGTRAP | PTRACE_EVENT_EXEC  << 8:
		case SIGTRAP | PTRACE_EVENT_EXIT  << 8:
			signal = 0;
			if (tracee->last_restart_how) {
				tracee->restart_how = tracee->last_restart_how;
			}
			break;

		case SIGSTOP:
			/* Stop this tracee until PRoot has received
			 * the EVENT_*FORK|CLONE notification.  */
			if (tracee->exe == NULL) {
				tracee->sigstop = SIGSTOP_PENDING;
				signal = -1;
			}

			/* For each tracee, the first SIGSTOP
			 * is only used to notify the tracer.  */
			if (tracee->sigstop == SIGSTOP_IGNORED) {
				tracee->sigstop = SIGSTOP_ALLOWED;
				signal = 0;
			}
			break;

		case SIGSYS: {
			siginfo_t siginfo = {};
			ptrace(PTRACE_GETSIGINFO, tracee->pid, NULL, &siginfo);
			if (siginfo.si_code == SYS_SECCOMP) {
				if (pdn_profile) counters.sigsys++;
				/* Signal cannot happen when we're inside syscall,
				 * tracee would have to exit from syscall first.
				 * Execute exit handler now if seccomp triggered sysexit skip.  */
				if (!IS_IN_SYSENTER(tracee)) {
					VERBOSE(tracee, 1, "Handling syscall exit from SIGSYS");
					translate_syscall(tracee);
				}

				if (tracee->skip_next_seccomp_signal || siginfo.si_syscall == (int) SYSCALL_AVOIDER) {
					VERBOSE(tracee, 4, "suppressed SIGSYS after void syscall");
					tracee->skip_next_seccomp_signal = false;
					signal = 0;
				} else {
					bool missed_entry = stacked_filter && tracee->seccomp == ENABLED &&
						tracee->last_restart_how == PTRACE_CONT;
					signal = handle_seccomp_event(tracee, missed_entry);
				}
			} else {
				VERBOSE(tracee, 1, "non-seccomp SIGSYS");
			}
			break;
		}

		default:
			/* Deliver this signal as-is,
			 * unless we're chaining syscall.  */
			if (tracee->chain.syscalls != NULL || tracee->restore_original_regs_after_seccomp_event) {
				VERBOSE(tracee, 5,
						"vpid %" PRIu64 ": suppressing signal during chain signal=%d, prev suppressed_signal=%d",
						tracee->vpid, signal, tracee->chain.suppressed_signal);
				tracee->chain.suppressed_signal = signal;
				signal = 0;
			}
			break;
		}
	}

	/* Clear the pending event, if any.  */
	tracee->as_ptracee.event4.proot.pending = false;

	return signal;
}

/**
 * Returns true if on current system SIGTRAP|0x80
 * for syscall enter is reported before SIGSYS
 * when syscall is being blocked by seccomp
 */
bool seccomp_event_happens_after_enter_sigtrap()
{
	return !seccomp_after_ptrace_enter;
}

/**
 * Restart the given @tracee with the specified @signal.  This
 * function returns false if the tracee was not restarted (error or
 * put in the "waiting for ptracee" state), otherwise true.
 */
bool restart_tracee(Tracee *tracee, int signal)
{
	int status;

	/* Put in the "stopped"/"waiting for ptracee" state?.  */
	if (tracee->as_ptracer.wait_pid != 0 || signal == -1)
		return false;

	/* Restart the tracee and stop it at the next instruction, or
	 * at the next entry or exit of a system call. */
	assert(tracee->restart_how != 0);
	status = ptrace(tracee->restart_how, tracee->pid, NULL, signal);
	if (status < 0) {
		int saved_errno = errno;
		if (saved_errno != ESRCH && tracee->vpid == 1 && pdn_events_bootstrapping()) {
			pdn_events_startup_problem("ptrace", saved_errno);
			kill(tracee->pid, SIGKILL);
			terminate_tracee(tracee);
		}
		errno = saved_errno;
		return false;
	}

	tracee->last_restart_how = tracee->restart_how;
	tracee->restart_how = 0;
	tracee->running = true;

	return true;
}
