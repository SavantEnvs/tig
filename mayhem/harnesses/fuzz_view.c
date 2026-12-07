/*
 * In-process libFuzzer harness for tig's stdin ("pager mode") views.
 *
 * `git log -p | tig`, `git show | tig show` and `git log --pretty=raw | tig --pretty=raw`
 * hand tig untrusted text on stdin; tig.c:open_pager_mode() opens the pager, diff or main view
 * with OPEN_STDIN. This harness does the same per input: the input file becomes fd 0, the view
 * is opened with OPEN_STDIN, read to EOF via update_views(), and drawn into a no-op curses
 * screen (TIG_NO_DISPLAY, as upstream's test suite does).
 *
 * tig needs a controlling terminal (display.c:init_tty opens /dev/tty), so the process
 * becomes a session leader on a fresh pty once, in LLVMFuzzerInitialize.
 *
 * The diff and main views refuse to open outside a git repository (view.c:open_view), as
 * `tig show` does; the harness uses the image's own checkout (/mayhem/.git, read-only) as the
 * repository, unless GIT_DIR is already set.
 *
 * Build with -DTIG_FUZZ_VIEW=1 (pager), 2 (diff), 3 (main), 4 (prompt), 5 (log).
 *
 * Mode 5 (log) feeds the input to the log view (log.c:log_read) the way `tig log` receives
 * `git log` output: the view is opened with OPEN_STDIN, so tig reads the input instead of
 * running git, and parses commit headers, graph indents and diffstats from it.
 *
 * Mode 4 (prompt) fuzzes tig's prompt/script commands instead (prompt.c:run_prompt_command,
 * what `:cmd` and a TIG_SCRIPT line run): a fixed sample is loaded into the pager view and every
 * input line is run as a command against it. Commands are allow-listed to the ones that only
 * touch tig's own state (:toggle, :set, :echo, :goto, :color, :bind, line numbers, commit ids,
 * searches); arguments using %(prompt) (it waits for terminal input) are skipped too; :!cmd, :exec, :script, :source and :save-* run programs or touch files and are
 * skipped. Requests a command returns (view switches, key actions) are not executed.
 * Each input starts from the same configuration: load_options() applies the built-in config
 * before the commands run, and tig_fuzz_state_restore() (tig_reset.h), called just before
 * it, frees every keybinding, run request, colour rule and colour pair the previous input
 * left and restores every option global, toggled or set, and argv_env (search string, goto
 * line) to the state at the end of LLVMFuzzerInitialize.
 */
#define _GNU_SOURCE
#include "tig/tig.h"
#include "tig/options.h"
#include "tig/display.h"
#include "tig/view.h"
#include "tig/draw.h"
#include "tig/pager.h"
#include "tig/diff.h"
#include "tig/main.h"
#include "tig/log.h"
#include "tig/repo.h"
#include "tig/refdb.h"
#include "tig/prompt.h"
#include "tig/argv.h"
#include "tig/line.h"
#include "tig_reset.h"

#include <fcntl.h>
#include <pty.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

#ifndef TIG_FUZZ_VIEW
#define TIG_FUZZ_VIEW 1
#endif

static char input_path[4096];

#if TIG_FUZZ_VIEW == 4
static const char prompt_sample[] =
	"commit 0123456789abcdef0123456789abcdef01234567\n"
	"Author: A U Thor <author@example.com>\n"
	"Date:   Mon Dec 7 21:00:00 2026 +0000\n"
	"\n"
	"    Sample\twith\ttabs\n"
	"\n"
	"diff --git a/src/file.c b/src/file.c\n"
	"index 1111111..2222222 100644\n"
	"--- a/src/file.c\n"
	"+++ b/src/file.c\n"
	"@@ -1,3 +1,3 @@ func\n"
	" \tcontext\tline\n"
	"-\told\n"
	"+\tnew \xc3\xa9\xe4\xb8\xad\n";

static bool
prompt_command_allowed(const char *cmd)
{
	static const char *allowed[] = {
		"toggle", "set", "echo", "goto", "color", "bind",
	};
	size_t i;

	if (string_isnumber(cmd) || iscommit(cmd))
		return true;
	if (cmd[0] == '/' || cmd[0] == '?')
		return true;
	for (i = 0; i < ARRAY_SIZE(allowed); i++)
		if (!strcmp(cmd, allowed[i]))
			return true;
	return false;
}

/* %(prompt) makes argv.c:format_expand_arg() read an answer from the terminal, which would
 * block forever on the harness's pty; it is checked after tokenizing, on the exact strings
 * the format code sees. */
static bool
prompt_reads_tty(const char *argv[])
{
	int i;

	for (i = 0; argv[i]; i++)
		if (strstr(argv[i], "%(prompt"))
			return true;
	return false;
}
#endif

int
LLVMFuzzerInitialize(int *argc, char ***argv)
{
	int master, slave;
	const char *tmp = getenv("TMPDIR");
	int fd;

	(void) argc; (void) argv;
	if (!tmp || !*tmp)
		tmp = "/tmp";
	snprintf(input_path, sizeof(input_path), "%s/tig-fuzz-view-XXXXXX", tmp);
	fd = mkstemp(input_path);
	if (fd < 0) {
		perror("mkstemp");
		abort();
	}
	close(fd);

	/* Become session leader with a pty as controlling terminal. */
	if (openpty(&master, &slave, NULL, NULL, NULL) < 0) {
		perror("openpty");
		abort();
	}
	if (setsid() < 0 && getsid(0) != getpid()) {
		/* Already a process-group leader: fork once so setsid() works. */
		pid_t pid = fork();
		if (pid < 0)
			abort();
		if (pid > 0) {
			int status;
			waitpid(pid, &status, 0);
			if (WIFSIGNALED(status)) {
				signal(WTERMSIG(status), SIG_DFL);
				raise(WTERMSIG(status));
			}
			_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
		}
		setsid();
	}
	ioctl(slave, TIOCSCTTY, 0);

	setenv("TIG_NO_DISPLAY", "1", 1);
	setenv("TERM", "dumb", 1);
	setenv("LINES", "200", 1);
	setenv("COLUMNS", "120", 1);
	setenv("TIGRC_SYSTEM", "", 1);	/* built-in config only */
	setenv("TIGRC_USER", "", 1);
	setenv("GIT_CONFIG_NOSYSTEM", "1", 1);

	if (!getenv("GIT_DIR"))
		setenv("GIT_DIR", "/mayhem/.git", 1);
	/* The checkout may be owned by another uid than the fuzzing user. */
	setenv("GIT_CONFIG_COUNT", "1", 1);
	setenv("GIT_CONFIG_KEY_0", "safe.directory", 1);
	setenv("GIT_CONFIG_VALUE_0", "*", 1);
#if TIG_FUZZ_VIEW != 1
	if (load_repo_info() != SUCCESS || !repo.git_dir[0]) {
		fprintf(stderr, "fuzz_view: no git repository at $GIT_DIR\n");
		abort();
	}
#endif

	if (load_options() != SUCCESS)
		abort();
	{
		/* Tab sizes greater than eight exercise the wide tab-expansion path. */
		const char *tab[] = { "tab-size", "=", "12", NULL };
		set_option("set", 3, tab);
	}
	init_tty();
	prompt_init();
	init_display();
#if TIG_FUZZ_VIEW == 4
	tig_fuzz_state_snapshot();
#endif
	return 0;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	FILE *f = fopen(input_path, "wb");
	struct view *view;
	bool loading;
	int fd;

	if (!f)
		abort();
#if TIG_FUZZ_VIEW == 4
	tig_fuzz_state_restore();
	if (load_options() != SUCCESS)
		abort();
	init_colors();	/* as init_display() does at startup; the restore freed the pairs */
	if (fwrite(prompt_sample, 1, sizeof(prompt_sample) - 1, f) != sizeof(prompt_sample) - 1)
		abort();
#else
	if (size && fwrite(data, 1, size, f) != size)
		abort();
#endif
	fclose(f);

	fd = open(input_path, O_RDONLY);
	if (fd < 0)
		abort();
	dup2(fd, STDIN_FILENO);
	close(fd);

#if TIG_FUZZ_VIEW == 2
	view = &diff_view;
	open_diff_view(NULL, OPEN_STDIN);
#elif TIG_FUZZ_VIEW == 3
	view = &main_view;
	/* An empty *initial* main view is a deliberate die("No revisions match ...")
	 * (main.c:main_read); give the view a previous view so such input is just empty. */
	main_view.prev = &pager_view;
	open_main_view(NULL, OPEN_STDIN);
#elif TIG_FUZZ_VIEW == 5
	view = &log_view;
	open_log_view(NULL, OPEN_STDIN);
#else
	view = &pager_view;
	open_pager_view(NULL, OPEN_STDIN);
#endif
	/* Same loop as display.c:update_views(): read until every view's pipe is drained. */
	do {
		struct view *v;
		int i;

		loading = false;
		foreach_view (v, i) {
			update_view(v);
			if (v->pipe)
				loading = true;
		}
	} while (loading);
#if TIG_FUZZ_VIEW == 4
	{
		size_t pos = 0;

		while (pos < size) {
			char line[SIZEOF_STR];
			const char *argv[SIZEOF_ARG] = { NULL };
			size_t len = 0;
			int argc = 0;
			char *cmd;

			while (pos < size && data[pos] != '\n') {
				if (len < sizeof(line) - 1)
					line[len++] = data[pos];
				pos++;
			}
			pos++;
			line[len] = 0;
			cmd = line + (line[0] == ':');
			if (!argv_from_string(argv, &argc, cmd) || argc == 0)
				continue;
			if (!prompt_command_allowed(argv[0]) || prompt_reads_tty(argv))
				continue;
			run_prompt_command(view, argv);
		}
	}
#endif
	redraw_display(true);

	/* Forget this input: free its lines and per-view state so the next input starts from
	 * a fresh view, as at tig startup (otherwise OPEN_STDIN's reload restores positions
	 * saved from the previous input). */
	if (view->pipe)
		end_update(view, true);
	/* What view.c:load_view() does before reopening a view: free the per-line state the
	 * view's ops keep (main_done() frees each commit's graph symbols, so it must run while
	 * the lines still exist), then clear the private state. */
	if (view->private && view->ops->private_size) {
		if (view->ops->done)
			view->ops->done(view);
		memset(view->private, 0, view->ops->private_size);
	}
	reset_view(view);
	clear_position(&view->prev_pos);
	/* A view opened from stdin has no command; drop the one a follow-up load (the diff
	 * view's `git describe`) left, or the next OPEN_STDIN would re-run it (view.c:begin_update). */
	argv_free(view->argv);
	free(view->argv);
	view->argv = NULL;
	return 0;
}
