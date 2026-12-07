/*
 * libFuzzer harness for tig's commit graph renderers (graph-v1.c, graph-v2.c), fed the same
 * `git log --pretty=raw --parents` text that upstream's test/tools/test-graph reads from stdin
 * and that tig's main view parses. The first input byte picks the graph version and the symbol
 * set (UTF-8 / ASCII / chtype); the rest is the log text, read through tig's io layer from a
 * file (as test-graph reads its stdin) and parsed line by line as test-graph does.
 */
#include "tig/tig.h"
#include "tig/util.h"
#include "tig/io.h"
#include "tig/graph.h"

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
	snprintf(input_path, sizeof(input_path), "%s/tig-fuzz-graph-XXXXXX", tmp);
	fd = mkstemp(input_path);
	if (fd < 0) {
		perror("mkstemp");
		abort();
	}
	close(fd);
	return 0;
}

struct commit {
	char id[SIZEOF_REV];
	struct graph_canvas canvas;
};

static int symbol_set;
static size_t out_len;

static bool
visit_symbol(void *data, const struct graph *graph, const struct graph_symbol *symbol, int color_id, bool first)
{
	if (symbol_set == 0)
		out_len += strlen(graph->symbol_to_utf8(symbol));
	else if (symbol_set == 1)
		out_len += strlen(graph->symbol_to_ascii(symbol));
	else
		out_len += graph->symbol_to_chtype(symbol)[0] & 0xff;
	return false;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct graph *graph;
	struct io io;
	struct buffer buf;
	struct commit **commits = NULL;
	size_t ncommits = 0, i;
	struct commit *commit = NULL;
	FILE *f;

	if (size < 1)
		return 0;
	symbol_set = (data[0] >> 1) % 3;
	graph = init_graph((data[0] & 1) ? GRAPH_DISPLAY_V1 : GRAPH_DISPLAY_V2);
	if (!graph)
		return 0;

	f = fopen(input_path, "wb");
	if (!f)
		abort();
	if (size > 1 && fwrite(data + 1, 1, size - 1, f) != size - 1)
		abort();
	fclose(f);
	if (!io_open(&io, "%s", input_path)) {
		graph->done(graph);
		return 0;
	}

	while (!io_eof(&io)) {
		for (; io_get(&io, &buf, '\n', true); ) {
			char *line = buf.data;

			if (!prefixcmp(line, "commit ")) {
				bool is_boundary;
				struct commit **tmp;

				line += STRING_SIZE("commit ");
				is_boundary = *line == '-';
				if (is_boundary)
					line++;

				tmp = realloc(commits, (ncommits + 1) * sizeof(*commits));
				if (!tmp)
					abort();
				commits = tmp;
				commit = calloc(1, sizeof(*commit));
				if (!commit)
					abort();
				commits[ncommits++] = commit;
				string_copy_rev(commit->id, line);
				graph->add_commit(graph, &commit->canvas, commit->id, line, is_boundary);
				graph->render_parents(graph, &commit->canvas);

				if ((line = io_memchr(&buf, line, 0))) {
					graph->foreach_symbol(graph, &commit->canvas, visit_symbol, NULL);
					commit = NULL;
				}
			} else if (!prefixcmp(line, "    ")) {
				if (!commit)
					continue;
				graph->foreach_symbol(graph, &commit->canvas, visit_symbol, NULL);
				commit = NULL;
			}
		}
	}

	io_done(&io);
	graph->done_rendering(graph);
	for (i = 0; i < ncommits; i++) {
		free(commits[i]->canvas.symbols);
		free(commits[i]);
	}
	free(commits);
	graph->done(graph);	/* frees the graph */
	return 0;
}
