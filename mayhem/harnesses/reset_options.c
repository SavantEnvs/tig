/* Upstream src/options.c, unchanged, plus a snapshot/restore of the option globals and of the
 * rest of tig's configuration state (see tig_reset.h). */
#include "src/options.c"
#include "tig_reset.h"

/* Size of each opt_* variable, in option_info[] order. */
#define DEFINE_OPTION_SIZE(name, type, flags) sizeof(opt_##name),
static const size_t option_size[] = { OPTION_INFO(DEFINE_OPTION_SIZE) };

static struct option_snapshot {
	union {
		unsigned char raw[sizeof(double) > sizeof(void *) ? sizeof(double) : sizeof(void *)];
		const char *str;	/* "const char *": a copy */
		const char **argv;	/* "const char **": a copy */
	} value;
	bool seen;
} option_snapshot[ARRAY_SIZE(option_info)];

static char notes_arg_snapshot[sizeof(opt_notes_arg)];
static struct argv_env argv_env_snapshot;

static bool
option_is_string(const struct option_info *option)
{
	return !strcmp(option->type, "const char *");
}

static bool
option_is_argv(const struct option_info *option)
{
	return !strcmp(option->type, "const char **");
}

/* view_settings and reference-format are rebuilt from scratch by the built-in config, which
 * load_options() applies before any input is read (the built-in tigrc sets every *-view and
 * reference-format), so they are not copied here. */
static bool
option_is_rebuilt_by_builtin_config(const struct option_info *option)
{
	return !strcmp(option->type, "view_settings") ||
	       !strcmp(option->type, "struct ref_format **");
}

static bool
argv_same(const char **a, const char **b)
{
	size_t i;

	/* NULL and an empty array differ: load_options() tests opt_diff_options for NULL. */
	if (!a || !b)
		return a == b;
	for (i = 0; a[i] && b[i]; i++)
		if (strcmp(a[i], b[i]))
			return false;
	return !a[i] && !b[i];
}

/* Re-applying the built-in config replaces these without freeing the previous values
 * (refdb.c:parse_ref_format_arg overwrites ref_formats[type]; view.c:parse_view_config frees
 * the column array but not the strings its options own), so free them before the next
 * load_options() rebuilds them. */
static void
free_rebuilt_option_values(struct option_info *option)
{
	if (!strcmp(option->type, "struct ref_format **")) {
		struct ref_format **formats = *(struct ref_format ***) option->value;
		size_t i;

		for (i = 0; formats && i < reference_type_map->size; i++) {
			if (!formats[i])
				continue;
			free((void *) formats[i]->start);
			free((void *) formats[i]->end);
			free(formats[i]);
			formats[i] = NULL;
		}
	} else if (!strcmp(option->type, "view_settings")) {
		struct view_column *column;

		for (column = *(struct view_column **) option->value; column; column = column->next) {
			/* The date format is the only string a column option owns (parse_option's
			 * strdup); section text is set to literals by status.c. */
			if (column->type == VIEW_COLUMN_DATE) {
				free((void *) column->opt.date.format);
				column->opt.date.format = column->prev_opt.date.format = NULL;
			}
		}
	}
}

void
tig_fuzz_state_snapshot(void)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(option_info); i++) {
		struct option_info *option = &option_info[i];
		struct option_snapshot *snap = &option_snapshot[i];

		snap->seen = option->seen;
		if (option_is_rebuilt_by_builtin_config(option))
			continue;
		if (option_is_string(option)) {
			const char *value = *(const char **) option->value;

			snap->value.str = value ? strdup(value) : NULL;
			if (value && !snap->value.str)
				abort();
		} else if (option_is_argv(option)) {
			const char **value = *(const char ***) option->value;

			snap->value.argv = NULL;
			if (value && !argv_copy(&snap->value.argv, value))
				abort();
		} else {
			if (option_size[i] > sizeof(snap->value.raw))
				abort();
			memcpy(snap->value.raw, option->value, option_size[i]);
		}
	}
	memcpy(notes_arg_snapshot, opt_notes_arg, sizeof(opt_notes_arg));
	argv_env_snapshot = argv_env;
	tig_fuzz_keys_snapshot();
}

void
tig_fuzz_state_restore(void)
{
	size_t i;

	tig_fuzz_keys_reset();
	tig_fuzz_line_rules_reset();

	for (i = 0; i < ARRAY_SIZE(option_info); i++) {
		struct option_info *option = &option_info[i];
		struct option_snapshot *snap = &option_snapshot[i];

		option->seen = snap->seen;
		if (option_is_rebuilt_by_builtin_config(option)) {
			free_rebuilt_option_values(option);
			continue;
		}
		if (option_is_string(option)) {
			const char **value = option->value;

			if (*value == snap->value.str ||
			    (*value && snap->value.str && !strcmp(*value, snap->value.str)))
				continue;
			free((void *) *value);
			*value = snap->value.str ? strdup(snap->value.str) : NULL;
			if (snap->value.str && !*value)
				abort();
		} else if (option_is_argv(option)) {
			const char ***value = option->value;

			if (argv_same(*value, snap->value.argv))
				continue;
			if (snap->value.argv) {
				if (!argv_copy(value, snap->value.argv))
					abort();
			} else {
				argv_free(*value);
				free(*value);
				*value = NULL;
			}
		} else {
			memcpy(option->value, snap->value.raw, option_size[i]);
		}
	}
	memcpy(opt_notes_arg, notes_arg_snapshot, sizeof(opt_notes_arg));
	argv_env = argv_env_snapshot;
}
