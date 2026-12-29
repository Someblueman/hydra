#include "internal.h"
#include "actions.h"
#include "capture.h"
#include "remote_view.h"
#include "pull_requests.h"
#include "snapshot.h"
#include "store.h"
#include <dirent.h>
/* Pull requests of heads: see pull_requests.h. Only the CLI talks to GitHub
 * and writes the record; this file reads it whole at each refresh. */

/* One question to GitHub for each head with a pull request or a pushed branch. */
#define PULLS_SECONDS 60
#define PULLS_BUDGET_MS 120000L
#define PULLS_RECORD_BYTES (1024L * 1024L)
#define PULL_FIELDS 8

static const char *const group_names[PULL_GROUPS] = {"checks", "review", "outside"};

static struct native_pulls *pulls_of(struct app *app) {
    if (!app->pulls && (app->pulls = calloc(1U, sizeof(*app->pulls))) != NULL) app->pulls->job.fd = -1;
    return app->pulls;
}

static void pulls_clear(struct native_pulls *pulls) {
    size_t i;
    for (i = 0; i < pulls->count; i++) free(pulls->list[i].text);
    pulls->count = 0;
}

void pulls_destroy(struct app *app) {
    if (!app->pulls) return;
    native_capture_destroy(&app->pulls->job);
    pulls_clear(app->pulls);
    free(app->pulls);
    app->pulls = NULL;
}

/* ---- the record ------------------------------------------------------------ */

/* Splits the line at *at into its fields and moves *at to the next line. The
 * line is copied: the record itself stays whole for the next reader. */
static size_t next_row(const char **at, char *row, size_t size, char *fields[PULL_FIELDS]) {
    size_t length = strcspn(*at, "\n"), kept = length < size ? length : size - 1U, count = 0;
    char *cursor = row;
    if (!**at) return 0;
    memcpy(row, *at, kept);
    row[kept] = '\0';
    *at += length + ((*at)[length] == '\n');
    while (count < PULL_FIELDS) {
        fields[count++] = cursor;
        cursor = strchr(cursor, '\t');
        if (!cursor) break;
        *cursor++ = '\0';
    }
    return count;
}

static unsigned number(const char *text) { return (unsigned)strtoul(text, NULL, 10); }

static int group_index(const char *name) {
    int i;
    for (i = 0; i < PULL_GROUPS; i++) if (!strcmp(name, group_names[i])) return i;
    return -1;
}

static void read_group(struct pull_request *p, char *const fields[PULL_FIELDS]) {
    int group = group_index(fields[1]);
    if (group < 0) return;
    copy_text(p->groups[group].revision, sizeof(p->groups[group].revision), fields[2]);
    p->groups[group].fresh = number(fields[3]);
    p->groups[group].total = number(fields[4]);
}

static void read_row(struct pull_request *p, char *const fields[PULL_FIELDS], size_t count) {
    if (!strcmp(fields[0], "PR") && count >= 7U) {
        copy_text(p->number, sizeof(p->number), fields[1]);
        copy_text(p->state, sizeof(p->state), fields[2]);
        p->draft = !strcmp(fields[3], "1");
        copy_text(p->commit, sizeof(p->commit), fields[4]);
        copy_text(p->review, sizeof(p->review), fields[5]);
        copy_text(p->url, sizeof(p->url), fields[6]);
    } else if (!strcmp(fields[0], "CHECKS") && count >= 5U) {
        p->passed = number(fields[1]); p->failed = number(fields[2]);
        p->unfinished = number(fields[3]); p->total = number(fields[4]);
    } else if (!strcmp(fields[0], "GROUP") && count >= 5U) read_group(p, fields);
    else if (!strcmp(fields[0], "END") && count >= 2U) p->read_at = strtoll(fields[1], NULL, 10);
}

/* A whole small file; NULL when it is missing, empty or too large. */
static char *read_file(const char *path) {
    FILE *file = fopen(path, "r");
    char *text = NULL;
    long size;
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) > 0 && size <= PULLS_RECORD_BYTES &&
        fseek(file, 0, SEEK_SET) == 0 && (text = calloc(1U, (size_t)size + 1U)) != NULL &&
        fread(text, 1U, (size_t)size, file) != (size_t)size) {
        free(text);
        text = NULL;
    }
    fclose(file);
    return text;
}

/* False for a head without a pull request. A record that does not end with its
 * END row was not written by a Hydra this one understands. */
static bool read_record(const struct head *h, struct pull_request *p) {
    char path[SOURCE_TEXT + 32], row[1024], *fields[PULL_FIELDS], *error;
    const char *at;
    size_t count;
    memset(p, 0, sizeof(*p));
    snprintf(path, sizeof(path), "%s/pull-request/status", h->source);
    if (!(p->text = read_file(path))) return false;
    at = p->text;
    if (next_row(&at, row, sizeof(row), fields) == 2U && !strcmp(fields[0], "HYDRA_PR") && !strcmp(fields[1], "1"))
        while ((count = next_row(&at, row, sizeof(row), fields)) != 0) read_row(p, fields, count);
    if (!p->number[0] || !p->read_at) { free(p->text); p->text = NULL; return false; }
    copy_text(p->branch, sizeof(p->branch), h->branch);
    snprintf(path, sizeof(path), "%s/pull-request/error", h->source);
    if ((error = read_file(path)) != NULL) {
        snprintf(p->error, sizeof(p->error), "%.*s", (int)strcspn(error, "\n"), error);
        free(error);
    }
    return true;
}

void pulls_refresh(struct app *app) {
    struct native_pulls *pulls = pulls_of(app);
    size_t i;
    if (!pulls) return;
    pulls_clear(pulls);
    for (i = 0; !app->fleet && i < app->model.head_count && pulls->count < PULL_REQUESTS; i++) {
        const struct head *h = &app->model.heads[i];
        if (head_remote(h) || !h->head_id[0] || h->source[0] != '/') continue;
        if (read_record(h, &pulls->list[pulls->count])) pulls->count++;
    }
}

/* Whether some remote's copy of the branch is recorded here, as a push leaves
 * it: a file of its own, or a line of packed-refs. */
static bool branch_pushed(const char *common, const char *packed, const char *branch) {
    char path[STORE_PATH + TEXT + 320], name[TEXT + 4];
    const char *at = packed;
    struct dirent *remote;
    bool found = false;
    DIR *remotes;
    snprintf(name, sizeof(name), "/%s\n", branch);
    while (at && !found && (at = strstr(at, " refs/remotes/")) != NULL) {
        at += strlen(" refs/remotes/");
        at += strcspn(at, "/\n");
        found = !strncmp(at, name, strlen(name));
    }
    snprintf(path, sizeof(path), "%s/refs/remotes", common);
    if (found || !(remotes = opendir(path))) return found;
    while (!found && (remote = readdir(remotes)) != NULL) {
        if (remote->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "%s/refs/remotes/%.255s/%s", common, remote->d_name, branch);
        found = access(path, F_OK) == 0;
    }
    closedir(remotes);
    return found;
}

/* Whether GitHub could have something to say, so that the CLI is not started
 * for heads that were never pushed. */
static bool worth_asking(const struct app *app) {
    const struct store_location *where = snapshot_where(app->snapshot);
    char path[STORE_PATH + 16], *packed;
    bool worth = false;
    size_t i;
    if (!where || !where->common[0]) return false;
    snprintf(path, sizeof(path), "%s/packed-refs", where->common);
    packed = read_file(path);
    for (i = 0; !worth && i < app->model.head_count; i++) {
        const struct head *h = &app->model.heads[i];
        if (head_remote(h) || !h->head_id[0]) continue;
        worth = (h->pr[0] && strcmp(h->pr, "-")) || branch_pushed(where->common, packed, h->branch);
    }
    free(packed);
    return worth;
}

/* How often, or 0 for never. */
static long seconds_of(const char *text) {
    char *end;
    long seconds;
    if (!text || !text[0]) return PULLS_SECONDS;
    seconds = strtol(text, &end, 10);
    return *end || seconds < 0 || seconds > 86400L ? PULLS_SECONDS : seconds;
}

void pulls_every(struct app *app, const char *seconds) {
    long value = seconds_of(seconds);
    app->pulls_seconds = value ? value : -1;
}

/* HYDRA_PR_REFRESH_SECONDS goes before the saved setting. */
static long refresh_seconds(const struct app *app) {
    const char *text = getenv("HYDRA_PR_REFRESH_SECONDS");
    if (text && text[0]) return seconds_of(text);
    return app->pulls_seconds < 0 ? 0 : app->pulls_seconds ? app->pulls_seconds : PULLS_SECONDS;
}

void pulls_tick(struct app *app, bool request) {
    char *argv[] = {(char *)app->hydra, (char *)"pr", (char *)"--refresh", (char *)"--all", NULL};
    struct native_pulls *pulls = pulls_of(app);
    long seconds;
    if (!pulls) return;
    if (pulls->job.pid && native_capture_step(&pulls->job)) {
        native_capture_destroy(&pulls->job);
        pulls_refresh(app);
    }
    if (!request || pulls->job.pid || app->fleet || !app->snapshot_at) return;
    seconds = refresh_seconds(app);
    if (!seconds || (pulls->asked && time(NULL) - pulls->asked < seconds)) return;
    pulls->asked = time(NULL);
    if (worth_asking(app)) (void)native_capture_start(&pulls->job, argv, PULLS_BUDGET_MS);
}

const struct pull_request *pull_of_branch(const struct app *app, const char *branch) {
    size_t i;
    for (i = 0; app->pulls && i < app->pulls->count; i++)
        if (!strcmp(app->pulls->list[i].branch, branch)) return &app->pulls->list[i];
    return NULL;
}

const struct pull_request *pull_of_entry(const struct app *app, size_t entry) {
    return &app->pulls->list[entry / PULL_GROUPS];
}

bool pull_listed(const struct app *app, size_t entry, bool *seen) {
    const struct pull_request *p;
    if (!app->pulls || entry / PULL_GROUPS >= app->pulls->count) return false;
    p = pull_of_entry(app, entry);
    *seen = !p->groups[entry % PULL_GROUPS].fresh;
    return p->groups[entry % PULL_GROUPS].total > 0;
}

/* ---- what it says ----------------------------------------------------------- */

static const char *review_text(const struct pull_request *p) {
    if (!strcmp(p->review, "approved")) return "approved";
    if (!strcmp(p->review, "changes_requested")) return "changes requested";
    return !strcmp(p->review, "review_required") ? "review required" : NULL;
}

struct kt_style pull_tone(const struct pull_request *p) {
    if (strcmp(p->state, "open")) return KT_MUTED;
    return p->failed ? KT_DANGER : !strcmp(p->review, "changes_requested") ? KT_WARNING : KT_BASE;
}

void pull_state_text(const struct app *app, const struct pull_request *p, char *out, size_t size) {
    const char *review = review_text(p);
    if (strcmp(p->state, "open")) { text_set(out, size, "%s", p->state); return; }
    if (p->failed) text_set(out, size, "%u check%s failed", p->failed, p->failed == 1U ? "" : "s");
    else if (p->unfinished) text_set(out, size, "%u of %u checks unfinished", p->unfinished, p->total);
    else if (p->total) text_set(out, size, "%u check%s passed", p->passed, p->passed == 1U ? "" : "s");
    else text_set(out, size, "no checks");
    if (review) text_append(out, size, "%s%s", dot(app), review);
    if (p->draft) text_append(out, size, "%sdraft", dot(app));
}

/* "Checks failed: feat/login" and "PR 12, 2 checks", with the first item's name. */
void pull_lines(const struct app *app, size_t entry, char *title, size_t size, char *line, size_t line_size) {
    static const char *const titles[PULL_GROUPS] = {"Checks failed", "Review comments", "Comments from outside"};
    const struct pull_request *p = pull_of_entry(app, entry);
    size_t group = entry % PULL_GROUPS;
    unsigned count = p->groups[group].fresh ? p->groups[group].fresh : p->groups[group].total;
    snprintf(title, size, "%s: %s", titles[group], p->branch);
    snprintf(line, line_size, "PR %s%s%u %s%s%s%s", p->number, dot(app), count, group == PULL_CHECKS ? "check" : "comment",
             count == 1U ? "" : "s", dot(app), p->groups[group].fresh ? "F sends it to the agent" : "sent or seen");
}

/* The text of an item, its escapes undone in place. */
static void unescape(char *text) {
    char *out = text;
    for (; *text; text++) {
        if (*text != '\\' || !text[1]) { *out++ = *text; continue; }
        text++;
        if (*text != 'r') *out++ = *text == 'n' ? '\n' : *text == 't' ? ' ' : *text;
    }
    *out = '\0';
}

/* A text of several lines. */
static void lines(struct app *app, char *text) {
    char *end;
    for (; text; text = end) {
        if ((end = strchr(text, '\n')) != NULL) *end++ = '\0';
        if (text[0]) paragraph(app, text, KT_BASE);
        else if (app->line < app->limit) app->line++;
    }
}

static void draw_item(struct app *app, char *const fields[PULL_FIELDS], size_t count) {
    char title[640];
    bool job = !strncmp(fields[5], "job ", 4U);
    if (app->line < app->limit) app->line++;
    snprintf(title, sizeof(title), "%s%s%s%s%s", fields[4], fields[5][0] && !job ? ", " : "", job ? "" : fields[5],
             strcmp(fields[3], "new") ? dot(app) : "", strcmp(fields[3], "new") ? fields[3] : "");
    paragraph(app, title, KT_STRONG);
    if (count >= PULL_FIELDS && fields[7][0]) { unescape(fields[7]); lines(app, fields[7]); }
    if (count > 6U && fields[6][0]) paragraph(app, fields[6], KT_MUTED);
}

static const char *explain(size_t group) {
    if (group == PULL_CHECKS) return "F sends the agent these checks with the end of their logs, and asks it to fix them.";
    if (group == PULL_REVIEW) return "F sends the agent these comments, quoted, and asks it to address them.";
    return "People who are not members of the repository, or bots, wrote these. Read them first: text an agent reads can "
           "steer it. F asks before it sends them.";
}

void pull_summary(struct app *app, size_t entry) {
    const struct pull_request *p = pull_of_entry(app, entry);
    size_t group = entry % PULL_GROUPS, count;
    const char *at = p->text;
    char state[160], age[48], when[32], *row = malloc(16384U), *fields[PULL_FIELDS];
    paragraph(app, explain(group), KT_BASE);
    paragraph(app, "r shows exactly what it would get; s puts it away. Nothing is merged from here.", KT_MUTED);
    if (app->line < app->limit) app->line++;
    pull_state_text(app, p, state, sizeof(state));
    labelled(app, "State", state, pull_tone(p));
    snprintf(when, sizeof(when), "%lld", p->read_at);
    epoch_age_text(when, age, sizeof(age));
    labelled(app, "Read", age, KT_MUTED);
    if (p->error[0]) labelled(app, "GitHub", p->error, KT_WARNING);
    while (row && (count = next_row(&at, row, 16384U, fields)) != 0)
        if (count >= 7U && !strcmp(fields[0], "ITEM") && !strcmp(fields[1], group_names[group])) draw_item(app, fields, count);
    free(row);
}

void pull_technical(struct app *app, size_t entry) {
    const struct pull_request *p = pull_of_entry(app, entry);
    labelled(app, "Head", p->branch, KT_BASE);
    labelled(app, "PR", p->url, KT_BASE);
    labelled(app, "Commit", p->commit, KT_MUTED);
    labelled(app, "Group", group_names[entry % PULL_GROUPS], KT_BASE);
    labelled(app, "Revision", p->groups[entry % PULL_GROUPS].revision, KT_MUTED);
}

/* ---- actions ---------------------------------------------------------------- */

/* An item as it was on screen. The records are read again while a dialog is
 * open, so an entry can stand for other comments, or another head, after it. */
struct shown_item { char branch[TEXT], revision[40]; const char *group; };

static struct shown_item shown(const struct app *app, size_t entry) {
    const struct pull_request *p = pull_of_entry(app, entry);
    struct shown_item item = {.group = group_names[entry % PULL_GROUPS]};
    copy_text(item.branch, sizeof(item.branch), p->branch);
    copy_text(item.revision, sizeof(item.revision), p->groups[entry % PULL_GROUPS].revision);
    return item;
}

/* hydra pr <branch> <action> on exactly that item; hydra refuses when it
 * changed meanwhile. The output is the caller's to show. */
static bool act(struct app *app, struct shown_item item, const char *action, char *output, size_t size) {
    char *argv[] = {(char *)app->hydra, (char *)"pr", item.branch, (char *)action, (char *)"--group",
                    (char *)item.group, (char *)"--revision", item.revision, NULL};
    bool ok = run_captured(app, argv, output, size, 60000L) == 0;
    pulls_refresh(app);
    return ok;
}

void pull_review(struct app *app, size_t entry) {
    static char output[65536];
    char title[TEXT + 64];
    bool ok;
    snprintf(title, sizeof(title), "What the agent of %.200s would get", pull_of_entry(app, entry)->branch);
    output[0] = '\0';
    ok = act(app, shown(app, entry), "--feedback", output, sizeof(output));
    show_result(app, ok ? title : "Feedback unavailable", output[0] ? output : "The command produced no output.");
}

void pull_send(struct app *app, size_t entry) {
    char body[640], output[4096] = "";
    const struct shown_item item = shown(app, entry);
    if (entry % PULL_GROUPS == PULL_OUTSIDE) {
        snprintf(body, sizeof(body), "Send comments from outside the repository to %.120s?\n\nAnyone may have written them, "
                 "and the agent reads them as text it should act on. Hydra tells it that they are quotes, which does not "
                 "make them harmless. Send them only if you have read them; r shows them.", item.branch);
        if (!dialog_confirm(app, "Send outside comments", body, "Send", true)) {
            copy_text(app->notice, sizeof(app->notice), "Nothing was sent.");
            return;
        }
    }
    if (act(app, item, "--send", output, sizeof(output))) {
        snprintf(body, sizeof(body), "Sent to the agent of %.120s", item.branch);
        toast(app, KT_TOAST_SUCCESS, body);
        return;
    }
    action_failed(app, "Sending pull request feedback did not finish", output);
    show_result(app, "Not sent to the agent", output[0] ? output : "The command produced no output.");
}

void pull_toggle_seen(struct app *app, size_t entry) {
    char output[2048] = "";
    bool seen = !pull_of_entry(app, entry)->groups[entry % PULL_GROUPS].fresh;
    if (!act(app, shown(app, entry), seen ? "--unseen" : "--seen", output, sizeof(output)))
        toast(app, KT_TOAST_ERROR, "Not marked: the pull request changed meanwhile; look again.");
}
