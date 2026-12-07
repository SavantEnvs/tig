/* Upstream src/keys.c, unchanged, plus a reset of its static tables (see tig_reset.h). */
#include "src/keys.c"
#include "tig_reset.h"

static bool keymap_hidden_snapshot[ARRAY_SIZE(keymaps)];

void
tig_fuzz_keys_snapshot(void)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(keymaps); i++)
		keymap_hidden_snapshot[i] = keymaps[i].hidden;
}

void
tig_fuzz_keys_reset(void)
{
	size_t i, j;

	for (i = 0; i < ARRAY_SIZE(keymaps); i++) {
		struct keymap *table = &keymaps[i];

		for (j = 0; j < table->size; j++)
			free(table->data[j]);
		free(table->data);
		table->data = NULL;
		table->size = 0;
		table->hidden = keymap_hidden_snapshot[i];
	}

	for (i = 0; i < run_requests; i++) {
		argv_free(run_request[i].argv);
		free(run_request[i].argv);
	}
	free(run_request);
	run_request = NULL;
	run_requests = 0;
}
