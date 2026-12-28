#ifndef HYDRA_PLAN_H
#define HYDRA_PLAN_H
#include "fleet/fleet.h"
#include "fleet/support/json.h"

#define PLAN_LIMIT (256U * 1024U)
#define PLAN_STEPS 64U
#define PLAN_REQUIREMENTS 64U
#define PLAN_OBLIGATIONS 256U
#define PLAN_COMPILER "hydra-plan-1"
/* Deterministic analysis version recorded by plan decisions and evaluations. */
#define PLAN_EVALUATION "hydra-plan-evaluate-1"
/* Inline agent prompts and proposal assets travel inside the compiled artifact. */
#define PLAN_PROMPT_LIMIT (32U * 1024U)
/* A human step's question: one line of text. */
#define PLAN_QUESTION_LIMIT 1000U
/* The step kind that stops a run until the user answers. */
#define PLAN_HUMAN_KIND "approval-wait"
#define PLAN_ASSET_LIMIT (64U * 1024U)
#define PLAN_ASSETS 16U
#define PLAN_INPUT_PREFIX "@input/"
/* The short plan form an agent writes; lowered to schema 1 before validation. */
#define PLAN_SIMPLE_FORM "simple-1"
/* All returned JSON objects are owned by the caller. Diagnostics accumulate in
 * a caller-owned array; no validation function executes proposed operations. */
json_object *plan_cli(int argc, char **argv);
/* Offline inspections borrow paths and return caller-owned JSON. */
json_object *plan_inspect_cli(int argc, char **argv);
json_object *plan_read(const char *path);
/* assets may be NULL; otherwise the draft's asset references must match its files exactly. */
json_object *plan_proposal_copy(const char *input, const char *output, const char *assets);
/* Copies one bounded UTF-8 text asset without following a final symlink. */
json_object *plan_proposal_asset(const char *name, const char *file, const char *directory);
/* The bytes of an open regular UTF-8 text file of at most 64 KiB without NUL
 * bytes, or NULL; closes the descriptor. */
json_object *plan_text_file(int fd);
/* Well-formed UTF-8 without NUL bytes. */
bool plan_utf8(const char *text, size_t length);
/* Loads the assets referenced by plan data inputs from directory (may be NULL)
 * into a caller-owned {name: text} object; unreadable assets add diagnostics. */
json_object *plan_assets_load(json_object *plan, const char *directory, json_object *errors);
/* Returns a caller-owned plan with inline prompts and asset inputs lowered to
 * digest-bound bundle inputs; files receives {bundle-path: text}. NULL on error. */
json_object *plan_expand(json_object *plan, json_object *assets, json_object *files, json_object *errors);
/* Writes {bundle-path: text} below directory/bundle. */
int plan_bundle_write(json_object *files, const char *directory);
/* The {name: text} assets carried by files, or NULL when there are none. */
json_object *plan_bundle_assets(json_object *files);
/* Borrows NUL-terminated JSON text; checks member uniqueness and exact signed integer tokens. */
bool plan_json_unique(const char *text);
json_object *plan_canonical(json_object *value);
void plan_error(json_object *errors, const char *path, const char *code, const char *message);
/* A failed planning command envelope whose recovery is the next step for that command. */
#define PLAN_RECOVERY "inspect the compiled artifact, source, inputs, head availability and verification; compile and accept fresh scope when bindings change"
json_object *plan_failure(const char *command, const char *code, const char *message, const char *recovery);
void plan_obligation_error(json_object *errors, const char *path, const char *code,
                           const char *message, const char *obligation,
                           const char *counterexample);
bool plan_id(const char *text);
/* Whether Hydra leaves a step's work as a commit: an agent or a merge step. */
bool plan_commits(json_object *step);
/* Whether another computer does the step's work. */
bool plan_away_step(json_object *step);
bool plan_human(json_object *step);
bool plan_question(json_object *value);
/* The one head whose commits the plan's deliverables are, borrowed, or NULL. */
const char *plan_result_head(json_object *plan);
/* The first word of a merge step's projected argv, which no command has. */
#define PLAN_MERGE_COMMAND "hydra-plan-merge"
bool plan_list(json_object *value, size_t minimum, size_t maximum);
bool plan_text(json_object *value);
/* Plan text is written by an agent and read by the person who approves it, so
 * nothing in it may move the cursor or hide other text. plan_clean replaces
 * such bytes in place, keeping the length; newlines stay only with lines.
 * plan_printable is a copy to print from (caller-owned), where only the fields
 * printed as blocks keep their newlines. */
void plan_clean(char *text, bool lines);
json_object *plan_printable(json_object *value);
bool plan_has(json_object *array, const char *text);
int plan_index(json_object *steps, const char *id);
int plan_validate(json_object *plan, json_object *policy, json_object *errors);
/* Whether a <head>:<path> scope is covered by an envelope's write scopes, and
 * whether its head is a branch created by one of the given spawn steps. */
bool plan_scope_permitted(json_object *allowed, const char *scope);
bool plan_scope_spawned(json_object *steps, const char *scope);
int plan_relations(json_object *plan, json_object *errors);
int plan_graph(json_object *plan, json_object *errors);
/* reach[i][j] is true when step i needs step j, directly or through other
 * steps (reach[i][i] means i is on a cycle). Every needs name that is no step
 * is reported to errors as missing_dependency, unless errors is NULL. */
void plan_reachability(json_object *steps, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors);
/* The last step that leaves a commit on the head, or -1. */
int plan_last_commit(json_object *steps, const char *head, bool reach[PLAN_STEPS][PLAN_STEPS]);
/* Fills order with step indices so that each step follows the steps it needs
 * and returns how many it placed: fewer than the steps when some are on, or
 * depend on, a cycle. Needs names that are no step are ignored. */
size_t plan_order(json_object *steps, size_t order[PLAN_STEPS]);
void plan_evidence_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors);
int plan_obligations_validate(json_object *plan, json_object *errors);
void plan_obligations_graph(json_object *plan, bool reach[PLAN_STEPS][PLAN_STEPS], json_object *errors);
json_object *plan_obligations_projection(json_object *plan);
json_object *plan_obligations_reviews(json_object *plan);
int plan_lower(json_object *plan, const char *directory);
json_object *plan_task_bindings(json_object *plan, json_object *data, json_object *source, const char *scratch, json_object *errors);
json_object *plan_validation_context(json_object *compiled, const char *step);
/* Whether digest is the one the run accepted (plan-accepted). */
bool plan_accepted(const char *run, const char *digest);
/* The run's compiled plan, once it validates and is the accepted one. */
json_object *plan_run_definition(const char *run);
int plan_attempt_directory(const char *run, const char *step, char directory[F_PATH]);
json_object *plan_repair_evidence(const char *run, json_object *compiled);
int plan_reuse_validate(json_object *plan, json_object *errors);
int plan_reuse_environment(json_object *compiled, const char *scratch, json_object *errors);
json_object *plan_reuse_capture(const char *run, json_object *compiled, json_object *failures);
bool plan_reuse_verify(const char *run, json_object *compiled, json_object *evidence, int round, bool applying);
int plan_repair(const char *run, bool resume);
int plan_task_attempt(const char *run);
int plan_repair_write(const char *run, const char *directory, const char *name);
bool plan_repair_fresh(const char *run, json_object *check, const char *subject);
int plan_step_check(const char *run, const char *step);
int plan_validation_write(const char *run, const char *step, const char *directory, const char *name);
json_object *plan_artifact(json_object *compiled, const char *run, const char *step, const char *name, char path[F_PATH]);
/* assets is a borrowed {name: text} object or NULL. */
json_object *plan_compile(json_object *plan, json_object *policy, const char *source, json_object *assets, json_object *errors);
/* Adds an invalid_source diagnostic naming the checkout and failed condition. */
void plan_source_error(json_object *errors, const char *source);
int plan_digest(json_object *value, char digest[65]);
/* The record of an array with that id, borrowed, or NULL. */
json_object *plan_find(json_object *array, const char *id);
/* The declaration of a step's output in the plan's data, or NULL. */
json_object *plan_output(json_object *plan, const char *step, const char *name);
/* Whether o's member key is an integer from lo to hi. */
bool plan_integer(json_object *o, const char *key, int64_t lo, int64_t hi);
/* An argv array's words joined by spaces, cut to size. */
void plan_argv_text(json_object *argv, char *out, size_t size);
/* Writes the canonical bytes of a compiled artifact to a new file at output
 * (when output is not NULL) and sets digest to their SHA-256, which equals
 * plan_digest. 0 on success, -1 when it cannot be serialized, 1 when it is
 * over PLAN_LIMIT or the file cannot be written. */
int plan_write_canonical(json_object *compiled, const char *output, char digest[65]);
/* The same, for directory/name. */
int plan_write_record(const char *directory, const char *name, json_object *value, char digest[65]);
/* Borrowed JSON inputs. Digest is caller-owned; reports retain no references.
 * INVALID is malformed/stale evidence, distinct from a valid negative verdict. */
enum plan_verdict { PLAN_INVALID, PLAN_PASS, PLAN_FAIL, PLAN_INCONCLUSIVE };
enum plan_verdict plan_check_result(json_object *compiled, const char *run, json_object *check);
int plan_check_digest(json_object *compiled, const char *check, char digest[65]);
/* The same digest when plan_sha256 is already known to be plan_digest(compiled),
 * such as a run's verified plan-accepted; NULL computes it. */
int plan_bound_check_digest(json_object *compiled, const char *plan_sha256, const char *check, char digest[65]);
int plan_recipe_digest(json_object *compiled, const char *check, char digest[65]);
enum plan_verdict plan_report(json_object *compiled, json_object *check,
                              json_object *report, const char *subject);
/* plan_report with plan_sha256 as in plan_bound_check_digest. */
enum plan_verdict plan_report_bound(json_object *compiled, const char *plan_sha256, json_object *check,
                                    json_object *report, const char *subject);
int plan_materialize(json_object *compiled, const char *directory);
/* Admits an accepted artifact, NULL when it could not be read, to a run in
 * source: its workflow.yml, data and inputs are put into the directory stage.
 * The answer, to free, says "ok" or why not. */
json_object *plan_admit(json_object *compiled, const char *source, const char *accepted, const char *stage);
/* Prints a "step<TAB>role<TAB>kind<TAB>head" line per step, "-" for no head. */
int plan_roles(json_object *compiled, FILE *out);
/* Why an accepted artifact may not run. STALE fills errors with the diagnostics
 * of recompiling it against source; CHANGED recompiled to another digest. When
 * fresh is not NULL it receives the caller-owned recompiled artifact, if any. */
enum plan_admission { PLAN_ADMITTED, PLAN_DIGEST_FORMAT, PLAN_UNDIGESTIBLE, PLAN_DIGEST_MISMATCH, PLAN_STALE, PLAN_CHANGED };
enum plan_admission plan_admission(json_object *compiled, const char *source, const char *accepted, json_object *errors, json_object **fresh);
#define PLAN_REF 128
/* 0 when no spawn branch exists in source, locally or as origin's; 1 when one
 * does and -1 when one cannot be checked, with conflict naming that ref. */
int plan_heads_available(json_object *compiled, const char *source, char conflict[PLAN_REF]);
int plan_finish(const char *run);
json_object *plan_delivery(const char *run);
/* Borrows a successful plan_delivery result; prints its verification evidence. */
void plan_delivery_view(json_object *delivery);
int plan_preview(json_object *compiled, FILE *out);
/* Whether a spawn step among steps creates head. */
bool plan_spawns(json_object *steps, const char *head);
/* The ID of the check with method command that step reports, or NULL. */
const char *plan_command_check(json_object *plan, const char *step);
/* Whether draft uses the short form ("plan": "simple-1"). */
/* An ID from the first whole words of an objective: lowercase letters and
 * digits joined by single hyphens, at most 24 characters, starting with a
 * letter ("Add a greeting file and a test" gives add-a-greeting-file-and), or
 * with the fallback, which is also the ID of a text without words. */
void plan_slug(const char *text, const char *fallback, char out[65]);
bool plan_simple(json_object *draft);
/* Returns the caller-owned schema 1 plan a simple-1 draft stands for, or NULL
 * with diagnostics. policy may be NULL to check the draft's shape only. */
json_object *plan_simple_lower(json_object *draft, json_object *policy, json_object *errors);
/* A caller-owned schema 1 plan for draft: lowered when it is simple-1, else a
 * new reference to draft itself. NULL with diagnostics on error. */
json_object *plan_lowered(json_object *draft, json_object *policy, json_object *errors);
/* Writes the report of the command check a step owns into attempt/outputs,
 * from the commit the step ran on; refuses when it did not run on its subject. */
int plan_command_report(const char *run, const char *step, const char *attempt);
/* Validates the plan in a file and compiles it for the checkout source; the
 * artifact goes to the new file output, and the answer has its sha256. output
 * and assets, the directory of the files a plan names, may be NULL. */
json_object *plan_compile_files(const char *plan, const char *policy, const char *source, const char *output, const char *assets);
/* The short flow's commands (plan_flow.c); each borrows argv. */
json_object *plan_check_cli(int argc, char **argv);
/* The policy in the file for one planning head: it also authorizes that head's
 * own agent profile and steps, the user's default for the steps of plans.
 * NULL when the file holds no policy. */
json_object *plan_policy_for(const char *file, const char *profile, const char *steps);
/* Changes a setting of the policy: allow-tool, remove-tool, steps, minutes,
 * heads, review, rounds, protect, unprotect or push. NULL, or an answer that
 * says why it stays as it was. */
json_object *plan_policy_edit(json_object *policy, const char *option, const char *value);
/* Prints the policy in the file for people; NULL, or why it cannot. */
json_object *plan_policy_text(const char *file);
/* Prints it as the rows that the control centre's Settings screen reads,
 * "V<TAB>name<TAB>value" and "L<TAB>list<TAB>entry"; nothing for a damaged one. */
void plan_policy_rows(json_object *policy);
json_object *plan_review_text_cli(int argc, char **argv);
json_object *plan_verified_commit_cli(int argc, char **argv);
/* The commit of a run on a branch and the plan's ID, when the run succeeded,
 * its delivery verifies now, and every command after the last agent step on
 * the branch ran on that agent step's commit: the only commit landing accepts
 * as the run's result. NULL then, or an answer that says why not. */
json_object *plan_verified_commit(const char *run, const char *branch, char commit[65], char id[65]);
/* The readable plan (plan_summary.c): a caller-owned schema 1 projection of a
 * valid compiled artifact, or NULL; its text; and the summary command. */
json_object *plan_summary(json_object *compiled);
void plan_summary_text(json_object *summary);
json_object *plan_summary_cli(int argc, char **argv);
/* Gives the branches that the steps of a compiled plan create or run on to
 * take, until it says false. */
void plan_branches(json_object *compiled, bool (*take)(void *context, const char *branch), void *context);
/* Prints the run driver's per-step hooks for exec steps on spawned heads. */
int plan_hooks(json_object *compiled, FILE *out);
/* The run guard: 0 when run's compiled artifact still has the accepted digest
 * and its data, definition, graph and copied inputs are those admitted. With
 * record, writes the digests it compares against later instead. */
int plan_run_guard(const char *run, bool record);
/* The commit the last succeeded agent step on branch recorded: 0 when every
 * later command on that head ran on it and a check covers it, -3 when no check
 * does, -2 when a command ran on something else, -1 when there is no commit. */
int plan_head_commit(const char *run, json_object *plan, const char *branch, char commit[65]);
int plan_tui(json_object *compiled);
#endif
