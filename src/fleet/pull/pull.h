#ifndef HYDRA_FLEET_PULL_PULL_H
#define HYDRA_FLEET_PULL_PULL_H
#include "fleet/fleet.h"
#include "fleet/state/heads.h"
#include "fleet/support/caller.h"
#include "hydra_text.h"

/* hydra pr: the pull request of a head, its checks and reviews, and what of
 * them its agent should hear.
 *
 * gh reads GitHub in one question for each head. The answer is kept as
 * heads/<head>/pull-request/status, which src/tui/pull_requests.c reads too:
 *   HYDRA_PR<TAB>1
 *   PR<TAB>number<TAB>state<TAB>draft<TAB>commit<TAB>review<TAB>url
 *   CHECKS<TAB>passed<TAB>failed<TAB>unfinished<TAB>all
 *   ITEM<TAB>group<TAB>key<TAB>mark<TAB>title<TAB>where<TAB>url<TAB>text
 *   GROUP<TAB>group<TAB>revision<TAB>new items<TAB>items
 *   END<TAB>epoch
 * Groups: checks (failed checks), review (comments by people of the
 * repository), outside (comments by anyone else, bots included). Marks: new,
 * sent, seen. The text has \n, \t and \\ escaped. A revision names exactly the
 * new items of a group, so what is sent is what was shown.
 *
 * Comments and logs are written by others, and on a public repository by
 * anyone. They reach an agent only when the user sends them, quoted line by
 * line, without control or invisible characters. */
int pull_command(int argc, char **argv);

/* --- record.c --- */

enum { PULL_GROUP, PULL_KEY, PULL_MARK, PULL_TITLE, PULL_WHERE, PULL_URL, PULL_TEXT, PULL_PARTS };
struct pull_item { const char *part[PULL_PARTS]; };
struct pull_record {
    char *bytes;                         /* which the rest points into */
    const char *number, *state, *draft, *commit, *review, *url, *read_at;
    const char *checks[4];               /* passed, failed, unfinished, all */
    struct pull_item *items; size_t count;
};
extern const char *const pull_groups[];  /* ends with NULL */
/* Reads rows, which it takes over. False when they name no pull request. */
HYDRA_MUST_USE bool pull_parse(struct pull_record *record, char *rows);
/* Reads the record of a head. False when it has none. */
HYDRA_MUST_USE bool pull_load(struct pull_record *record, const struct f_head *head);
void pull_free(struct pull_record *record);
bool pull_is_new(const struct pull_item *item, const char *group);
struct pull_tally { size_t fresh, all; char revision[24]; };
struct pull_tally pull_count(const struct pull_record *record, const char *group);
/* Saves what GitHub answered, with the marks of the items that were there. */
HYDRA_MUST_USE bool pull_save(struct pull_record *answer, const struct f_head *head);
/* Marks the first items of a group in seen (all of them for "new") in the
 * record as it is now. */
struct pull_marking { const char *group, *mark; size_t first; };
HYDRA_MUST_USE bool pull_mark(const struct pull_record *seen, const struct f_head *head, const struct pull_marking *marking);

/* --- refresh.c --- */

/* Runs gh; false and what it complained about, in one line, when it failed. */
HYDRA_MUST_USE bool pull_gh(char *const argv[], char **out, char complaint[256]);
/* Asks GitHub and records the answer. A head whose branch was never pushed is
 * not asked about. A failed read keeps the record and its reason beside it. */
HYDRA_MUST_USE bool pull_refresh(const struct f_caller *caller, const char *branch);
/* Every active head, several at a time. */
HYDRA_MUST_USE bool pull_refresh_all(const struct f_caller *caller);

/* --- question.c --- */

char *pull_query(void);
char *pull_program(void);

/* --- feedback.c --- */

/* What the agent gets for the new items of a group, to free, and in *taken for
 * how many of them it had room. NULL when there is room for none. */
char *pull_feedback(const struct pull_record *record, const char *group, size_t *taken);

/* --- plain.c --- */

/* Takes terminal sequences, control characters but tabs and newlines, and
 * invisible Unicode out of text. */
void pull_plain(char *text);
/* Undoes the escapes of a row's text in place. */
void pull_unescape(char *text);
/* Adds every line of text, after "| ". */
void pull_quote(struct hydra_text *out, const char *text);
#endif
