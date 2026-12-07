/*
 * libFuzzer harness for tig's configuration file reader: the input is a tigrc
 * (~/.tigrc / $TIGRC_USER), loaded through the public load_options() entry point exactly as
 * tig does at startup — options.c read_option/set_option (set, bind, color, source), view
 * column specs, compat option rewriting, keys.c key parsing, line.c colors and
 * argv.c argv_from_string.
 *
 * Each input starts from a fresh process's configuration: after load_options(),
 * tig_fuzz_state_restore() (tig_reset.h) frees every keybinding, run request, colour rule and
 * colour pair and restores every option global and argv_env to their values before the first
 * load_options(), so the next input's load_options() starts as tig does at startup.
 */
#include "tig/tig.h"
#include "tig/options.h"
#include "tig_reset.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static char input_path[4096];

int
LLVMFuzzerInitialize(int *argc, char ***argv)
{
	const char *tmp = getenv("TMPDIR");
	int fd;

	(void) argc; (void) argv;
	if (!tmp || !*tmp)
		tmp = "/tmp";
	snprintf(input_path, sizeof(input_path), "%s/tig-fuzz-tigrc-XXXXXX", tmp);
	fd = mkstemp(input_path);
	if (fd < 0) {
		perror("mkstemp");
		abort();
	}
	close(fd);
	setenv("TIGRC_SYSTEM", "", 1);	/* built-in config, then the user file */
	setenv("TIGRC_USER", input_path, 1);
	unsetenv("TIG_DIFF_OPTS");
	tig_fuzz_state_snapshot();
	return 0;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	FILE *f = fopen(input_path, "wb");

	if (!f)
		abort();
	if (size && fwrite(data, 1, size, f) != size)
		abort();
	fclose(f);
	load_options();
	tig_fuzz_state_restore();
	return 0;
}
