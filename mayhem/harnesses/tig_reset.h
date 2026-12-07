/*
 * Per-input reset of tig's process-global configuration state, for the harnesses that let an
 * input change it (fuzz_tigrc, and fuzz_prompt's :set/:toggle/:bind/:color).
 *
 * tig keeps its configuration in static tables with no reset API: keybindings and run requests
 * (keys.c), colour/line rules and colour pairs (line.c), option globals (options.c) and the
 * argv environment (argv.c). The reset_*.c files next to this header #include those upstream
 * sources unchanged and add the functions below; build.sh links them in place of
 * src/keys.o, src/line.o and src/options.o.
 *
 * tig_fuzz_state_snapshot() records the state once, at the end of LLVMFuzzerInitialize;
 * tig_fuzz_state_restore() puts it back after every input:
 *   - every keybinding and run request is freed (the next load_options() re-adds the
 *     built-in ones, as at startup), keymap visibility is restored;
 *   - every line rule an input added, every colour it set and every colour pair is freed
 *     (the built-in rules are re-created on next use, in the same order, so line types keep
 *     their indices);
 *   - every option global (scalars by value, strings and argv arrays by deep copy), its
 *     "seen" flag and the show-notes argument are restored to the snapshot;
 *   - argv_env (search string, goto line/id, ...) is restored.
 */
#ifndef TIG_FUZZ_RESET_H
#define TIG_FUZZ_RESET_H

void tig_fuzz_state_snapshot(void);
void tig_fuzz_state_restore(void);

/* Pieces, defined in reset_keys.c and reset_line.c. */
void tig_fuzz_keys_snapshot(void);
void tig_fuzz_keys_reset(void);
void tig_fuzz_line_rules_reset(void);

#endif
