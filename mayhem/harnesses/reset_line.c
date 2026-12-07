/* Upstream src/line.c, unchanged, plus a reset of its static tables (see tig_reset.h). */
#include "src/line.c"
#include "tig_reset.h"

void
tig_fuzz_line_rules_reset(void)
{
	size_t i;

	for (i = 0; i < line_rules; i++) {
		struct line_rule *rule = &line_rule[i];
		struct line_info *info = rule->info.next;

		/* Per-view colours (add_line_rule) are calloc'ed. */
		while (info) {
			struct line_info *next = info->next;

			free(info);
			info = next;
		}
		/* Built-in rules (INIT_BUILTIN_LINE_INFO) have a name and point at string
		 * literals; rules an input added ("color 'text' ...", "color /regex/ ...") have
		 * no name and own the strndup'ed text and the compiled regex
		 * (options.c:parse_color_name). */
		if (!rule->namelen) {
			free((void *) rule->line);
			if (rule->regex) {
				regfree(rule->regex);
				free(rule->regex);
			}
		}
	}
	free(line_rule);
	line_rule = NULL;
	line_rules = 0;

	/* Colour pairs point into the rules just freed. */
	free(color_pair);
	color_pair = NULL;
	color_pairs = 0;
}
