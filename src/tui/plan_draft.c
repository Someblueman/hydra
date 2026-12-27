#define _POSIX_C_SOURCE 200809L
#include "plan_draft.h"
#include "hydra_text.h"
#include "setup_json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Room for a draft the size the plan schema allows; a larger one is not
 * summarised, and the page says so. */
#define DRAFT_TOKENS 8192

/* Room kept for the words that say how much was left out. */
#define DRAFT_MARK 64U

/* Appends as much of text as fits with limit bytes of out used, and says how
 * much is missing. False when it was cut. */
static bool append(char *out, size_t size, size_t limit, const char *text) {
    size_t used = strlen(out), length = strlen(text), keep;
    if (used + length <= limit) { memcpy(out + used, text, length + 1U); return true; }
    keep = used < limit ? limit - used : 0;
    while (keep && ((unsigned char)text[keep] & 0xc0U) == 0x80U) keep--;
    snprintf(out + used, size - used, "%.*s [... %zu more bytes]", (int)keep, text, length - keep);
    return false;
}

/* One text, whole or marked as cut. */
static void set_text(char *out, size_t size, const char *text) {
    if (size <= 2U * DRAFT_MARK || strlen(text) < size) { (void)hydra_text_show(out, size, text); return; }
    out[0] = '\0';
    (void)append(out, size, size - DRAFT_MARK, text);
}

/* The string items of an array joined with ", " (argv with spaces). Items
 * that do not fit are counted, never dropped in silence. */
static void joined(const struct sj_doc *d, int array, const char *separator, char *out, size_t size) {
    unsigned more = 0;
    bool whole = true;
    int i, token;
    out[0] = '\0';
    for (i = 0; (token = sj_item(d, array, i)) >= 0; i++) {
        char *item;
        if (out[0] && strlen(out) + strlen(separator) > size - DRAFT_MARK) whole = false;
        if (!whole) { more++; continue; }
        if (!(item = sj_text_dup(d, token))) { more++; continue; }
        if (out[0]) (void)append(out, size, size - DRAFT_MARK, separator);
        whole = append(out, size, size - DRAFT_MARK, item);
        free(item);
    }
    if (more) snprintf(out + strlen(out), size - strlen(out), "%sand %u more", separator, more);
}

static void token_text(const struct sj_doc *d, int token, char *out, size_t size) {
    char *text = sj_text_dup(d, token);
    set_text(out, size, text ? text : "");
    free(text);
}

static void text_of(const struct sj_doc *d, int object, const char *key, char *out, size_t size) {
    token_text(d, object < 0 ? -1 : sj_path(d, object, key), out, size);
}

/* An agent step's instructions, or where they come from. */
static void agent_text(const struct sj_doc *d, int args, struct plan_draft_step *s) {
    char input[128];
    text_of(d, args, "profile", s->agent, sizeof(s->agent));
    text_of(d, args, "prompt", s->what, sizeof(s->what));
    text_of(d, args, "prompt_input", input, sizeof(input));
    if (!s->what[0] && input[0]) snprintf(s->what, sizeof(s->what), "instructions from %s", input);
}

static void spawn_text(struct plan_draft_step *s) {
    snprintf(s->what, sizeof(s->what), "starts a head on branch %s", s->head[0] ? s->head : "(unnamed)");
}

/* A workflow-schema step: what its kind and args say it does. */
static void schema_step(const struct sj_doc *d, int step, struct plan_draft_step *s) {
    int args = sj_find(d, step, "args"), argv = args >= 0 ? sj_find(d, args, "argv") : -1;
    text_of(d, args, !strcmp(s->kind, "spawn") ? "branch" : "head", s->head, sizeof(s->head));
    s->check = !strcmp(s->role, "verify");
    joined(d, sj_find(d, step, "needs"), ",", s->needs, sizeof(s->needs));
    if (!strcmp(s->kind, "spawn")) spawn_text(s);
    else if (argv >= 0) { s->command = true; joined(d, argv, " ", s->what, sizeof(s->what)); }
    else if (args >= 0 && sj_find(d, args, "merge") >= 0) {
        set_text(s->agent, sizeof(s->agent), "merge");
        set_text(s->what, sizeof(s->what), "merges ");
        joined(d, sj_find(d, args, "merge"), ", ", s->what + 7, sizeof(s->what) - 7U);
    } else if (args >= 0 && sj_find(d, args, "question") >= 0) {
        set_text(s->agent, sizeof(s->agent), "asks you");
        text_of(d, args, "question", s->what, sizeof(s->what));
    } else if (args >= 0 && sj_find(d, args, "profile") >= 0) agent_text(d, args, s);
}

/* Adds a need, once. One that does not fit leaves a mark that names no step. */
static void add_need(struct plan_draft_step *s, const char *id) {
    size_t length = strlen(id), used = strlen(s->needs);
    const char *at = s->needs;
    while (length && at) {
        if (!strncmp(at, id, length) && (!at[length] || at[length] == ',')) return;
        at = strchr(at, ',');
        if (at) at++;
    }
    if (!length || used >= sizeof(s->needs) - DRAFT_MARK) return;
    if (used) (void)append(s->needs, sizeof(s->needs), sizeof(s->needs) - DRAFT_MARK, ",");
    (void)append(s->needs, sizeof(s->needs), sizeof(s->needs) - DRAFT_MARK, id);
}

/* What a simple step waits for when it does not say: the step before it, or
 * on a branch of its own the last step there. */
static void implied_need(const struct plan_draft *out, struct plan_draft_step *s, bool own) {
    size_t i = out->step_count;
    if (!own && i) { add_need(s, out->steps[i - 1U].id); return; }
    while (i-- > 0) if (!strcmp(out->steps[i].head, s->head)) { add_need(s, out->steps[i].id); return; }
}

/* The steps a simple merge step takes in, which it always waits for. */
static void simple_merge(const struct sj_doc *d, int merge, struct plan_draft_step *s) {
    int i, token;
    char id[65];
    snprintf(s->agent, sizeof(s->agent), "merge");
    snprintf(s->what, sizeof(s->what), "merges ");
    joined(d, merge, ", ", s->what + 7, sizeof(s->what) - 7U);
    for (i = 0; (token = sj_item(d, merge, i)) >= 0; i++) { token_text(d, token, id, sizeof(id)); add_need(s, id); }
}

/* A step in which Hydra pushes the work or waits for its checks on GitHub. */
static bool simple_send(const struct sj_doc *d, int step, struct plan_draft_step *s) {
    int push = sj_find(d, step, "push"), checks = sj_find(d, step, "checks");
    char target[256];
    if (push < 0 && checks < 0) return false;
    set_text(s->kind, sizeof(s->kind), push >= 0 ? "push" : "checks");
    set_text(s->agent, sizeof(s->agent), "Hydra");
    token_text(d, push >= 0 ? push : checks, target, sizeof(target));
    snprintf(s->what, sizeof(s->what), push >= 0 ? "pushes the work to %s on origin" : "waits for the checks of the commit pushed in %s", target);
    return true;
}

/* A step that asks someone about the work: the user or another agent. */
static bool simple_opinion(const struct sj_doc *d, int step, struct plan_draft_step *s) {
    int human = sj_find(d, step, "human"), review = sj_find(d, step, "review");
    if (human < 0 && review < 0) return simple_send(d, step, s);
    set_text(s->kind, sizeof(s->kind), human >= 0 ? "human" : "review");
    if (human < 0) text_of(d, step, "profile", s->agent, sizeof(s->agent));
    if (!s->agent[0]) set_text(s->agent, sizeof(s->agent), human >= 0 ? "asks you" : "reviewer");
    token_text(d, human >= 0 ? human : review, s->what, sizeof(s->what));
    return true;
}

/* A simple-form step: "agent" is the worker's instructions, "run" a command,
 * "merge" the steps whose branches come together, "human" a question for the
 * user, "review" what another agent looks at, "push" a branch on origin and
 * "checks" the push whose checks it waits for. It works on the plan's worker
 * branch unless it names one. */
static void simple_step(const struct sj_doc *d, int step, const struct plan_draft *out, struct plan_draft_step *s) {
    int agent = sj_find(d, step, "agent"), run = sj_find(d, step, "run"), merge = sj_find(d, step, "merge"), needs = sj_find(d, step, "needs");
    bool own = sj_find(d, step, "branch") >= 0;
    if (own) text_of(d, step, "branch", s->head, sizeof(s->head));
    else set_text(s->head, sizeof(s->head), out->worker);
    if (needs >= 0) joined(d, needs, ",", s->needs, sizeof(s->needs));
    else implied_need(out, s, own);
    if (simple_opinion(d, step, s)) return;
    s->command = agent < 0 && merge < 0;
    set_text(s->kind, sizeof(s->kind), agent >= 0 ? "agent" : merge >= 0 ? "merge" : "run");
    if (agent < 0) {
        if (merge >= 0) simple_merge(d, merge, s);
        else joined(d, run, " ", s->what, sizeof(s->what));
        return;
    }
    text_of(d, step, "profile", s->agent, sizeof(s->agent));
    if (!s->agent[0]) set_text(s->agent, sizeof(s->agent), "agent");
    token_text(d, agent, s->what, sizeof(s->what));
}

static void read_step(const struct sj_doc *d, int step, struct plan_draft *out) {
    struct plan_draft_step *s = &out->steps[out->step_count];
    memset(s, 0, sizeof(*s));
    text_of(d, step, "id", s->id, sizeof(s->id));
    text_of(d, step, "kind", s->kind, sizeof(s->kind));
    text_of(d, step, "role", s->role, sizeof(s->role));
    if (s->kind[0]) schema_step(d, step, s);
    else simple_step(d, step, out, s);
}

/* The simple form's worker branch: named, or "<id>-work"; empty when Hydra
 * will take the id from the objective. */
static void read_worker(const struct sj_doc *d, struct plan_draft *out) {
    char id[96];
    text_of(d, 0, "worker", out->worker, sizeof(out->worker));
    text_of(d, 0, "id", id, sizeof(id));
    if (!out->worker[0] && id[0]) snprintf(out->worker, sizeof(out->worker), "%s-work", id);
}

/* The simple form marks its checks in done_when, and makes one branch a
 * name its steps work on. */
static void read_simple(const struct sj_doc *d, struct plan_draft *out) {
    int done = sj_find(d, 0, "done_when"), item, i;
    size_t k, j;
    char id[65];
    for (i = 0; done >= 0 && (item = sj_item(d, done, i)) >= 0; i++) {
        text_of(d, item, "check", id, sizeof(id));
        for (k = 0; k < out->step_count; k++) if (!strcmp(out->steps[k].id, id)) out->steps[k].check = true;
    }
    for (k = 0; k < out->step_count; k++) {
        for (j = 0; j < k && strcmp(out->steps[j].head, out->steps[k].head); j++) continue;
        if (j == k) out->heads++;
    }
}

/* The declared envelope: tools, repository writes and the time limit. */
static void read_envelope(const struct sj_doc *d, int root, struct plan_draft *out) {
    int envelope = sj_find(d, root, "envelope");
    char seconds[32], parallelism[32];
    if (envelope < 0) return;
    joined(d, sj_find(d, envelope, "tools"), ", ", out->tools, sizeof(out->tools));
    joined(d, sj_find(d, envelope, "writes"), ", ", out->writes, sizeof(out->writes));
    text_of(d, envelope, "timeout_seconds", seconds, sizeof(seconds));
    if (seconds[0]) out->minutes = (unsigned)((strtoul(seconds, NULL, 10) + 59UL) / 60UL);
    text_of(d, envelope, "parallelism", parallelism, sizeof(parallelism));
    out->parallelism = (unsigned)strtoul(parallelism, NULL, 10);
}

bool plan_draft_parse(const char *text, size_t length, struct plan_draft *out) {
    struct sj_token *tokens = calloc(DRAFT_TOKENS, sizeof(*tokens));
    struct sj_doc d;
    int steps, step, i;
    bool ok = false, simple;
    memset(out, 0, sizeof(*out));
    if (!tokens || !text || sj_parse(&d, text, length, tokens, DRAFT_TOKENS) || sj_type_of(&d, 0) != SJ_OBJECT) goto done;
    steps = sj_find(&d, 0, "steps");
    if (sj_type_of(&d, steps) != SJ_ARRAY) goto done;
    simple = sj_find(&d, 0, "plan") >= 0;
    if (simple) read_worker(&d, out);
    for (i = 0; (step = sj_item(&d, steps, i)) >= 0; i++) {
        out->steps_total++;
        if (out->step_count == PLAN_DRAFT_STEPS) continue;
        read_step(&d, step, out);
        if (!strcmp(out->steps[out->step_count].kind, "spawn")) out->heads++;
        out->step_count++;
    }
    if (simple) read_simple(&d, out);
    read_envelope(&d, 0, out);
    text_of(&d, 0, "host", out->host, sizeof(out->host));
    if (!strcmp(out->host, "local")) out->host[0] = '\0';
    if (!strcmp(out->host, "any")) (void)snprintf(out->host, sizeof(out->host), "a free computer");
    ok = true;
done:
    free(tokens);
    return ok;
}
