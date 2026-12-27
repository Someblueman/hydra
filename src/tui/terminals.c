#include "internal.h"
#include "wake.h"
#include <poll.h>
#define TERMINAL_BACKLOG (8U*1024U*1024U)
/* Hydra owns the attachment set. Each PTY owns only an attach client; tmux
 * continues owning the agent session when a client is closed or the UI exits. */





struct native_terminal *native_terminal_selected(struct app *app) {
    if (!app->terminals) return NULL;
    return &app->terminals->slots[app->terminals->selected];
}

const char *native_agent_name(const struct head *h) {
    return !h->profile[0] || !strcmp(h->profile, "none") || !strcmp(h->profile, "-") ? "shell" : h->profile;
}

/* The exact instance on the exact host and project; local rows have no host. */
static bool terminal_is_head(const struct head *h, const struct native_terminal *t) {
    return !strcmp(h->head_id,t->head) && !strcmp(h->instance,t->instance) &&
        !strcmp(h->remote_host,t->remote_host) && !strcmp(h->remote_project,t->remote_project);
}

const struct head *terminal_head(const struct app *app, const struct native_terminal *t) {
    size_t i;
    for (i=0;i<app->model.head_count;i++) if (terminal_is_head(&app->model.heads[i],t)) return &app->model.heads[i];
    return NULL;
}

/* Only an exact recorded exit or failure is an outcome worth naming. */
static const char *recorded_outcome(const struct head *h) {
    if (strcmp(h->confidence,"exact")) return NULL;
    if (!strcmp(h->observed,"exited")) return "exit recorded";
    if (!strcmp(h->observed,"failed")) return "failure recorded";
    return NULL;
}

/* Names the agent and what Hydra observes about its session. Output activity,
 * a live tmux session and a reported outcome cannot establish whether an
 * interactive agent is waiting for a decision, so the label never claims one. */
void native_terminal_attention(struct app *app, const struct native_terminal *t, char *out, size_t size) {
    const struct head *h=terminal_head(app,t);
    const char *outcome;
    if (!h) { snprintf(out,size,"%s",app->snapshot_stale ? "snapshot stale" : "old instance"); return; }
    outcome=head_stale(app,h) ? "snapshot stale" : recorded_outcome(h);
    if (outcome) snprintf(out,size,"%s%s%s",native_agent_name(h),dot(app),outcome);
    else if (head_remote(h)) snprintf(out,size,"%s%son %s%s%s",remote_agent_name(h),dot(app),h->remote_host,dot(app),remote_head_status(app,h));
    else snprintf(out,size,"%s%ssession %s",native_agent_name(h),dot(app),status_label(h));
}

struct native_terminal *native_terminal_for_head(struct app *app, const struct head *h) {
    struct native_terminal *t=native_terminal_any_for_head(app,h);
    return t && !t->client.finished && !t->client.eof ? t : NULL;
}

struct native_terminal *native_terminal_any_for_head(struct app *app, const struct head *h) {
    size_t i;
    if (!app->terminals || !h) return NULL;
    for (i = 0; i < NATIVE_TERMINALS; i++) {
        struct native_terminal *t = &app->terminals->slots[i];
        if (t->screen && terminal_is_head(h, t)) return t;
    }
    return NULL;
}

static void outbox_clear(struct native_terminal *t) {
    size_t i;
    for (i=0;i<t->outbox_count;i++) free(t->outbox[i]);
    t->outbox_count=0; t->enter_pending=false;
    free(t->backlog); t->backlog=NULL; t->backlog_length=t->backlog_sent=0;
}

/* A terminal that ends before Hydra typed what was waiting for it: the user
 * was told that text was on its way. */
static void outbox_lost(struct app *app, struct native_terminal *t) {
    char text[TEXT + 128];
    if (!t->outbox_count || t->enter_pending) return;
    text_set(text, sizeof(text), "%.100s's terminal closed before Hydra could type into it; nothing was sent", t->label);
    toast(app, KT_TOAST_ERROR, text);
    outbox_clear(t);
    t->notes_entry = 0;
}

/* A remote client is the host's own tmux client over SSH: its history lives
 * in that tmux, so the terminal.history chord forwards the host's default
 * prefix (Ctrl-B) and [ to enter copy mode there (the host's tmux must use
 * that prefix; Hydra cannot verify it), and the terminal.live chord sends q
 * only while Hydra put it there. */
static bool remote_history(struct app *app, struct native_terminal *t, bool enter) {
    if (t->client.finished || t->client.eof) return false;
    if (enter) {
        native_terminal_send(app, t, "\002[", 2);
        t->remote_history = true;
        copy_text(app->notice, sizeof(app->notice), "Remote agent history: the host's tmux copy mode; PgUp/PgDn or arrows scroll, q leaves");
    } else {
        if (t->remote_history) native_terminal_send(app, t, "q", 1);
        t->remote_history = false;
        copy_text(app->notice, sizeof(app->notice), "Back to live agent output");
    }
    return true;
}

/* A tmux client draws on the alternate screen without scrollback, so the
 * pane's history lives in tmux: scrolling uses tmux copy mode on the exact
 * session, and q, Esc or the terminal.live chord leave it. tmux is not waited for: the command runs in the background
 * and keys typed to the pane meanwhile are held until it has ended. */
enum { HISTORY_NONE, HISTORY_ENTER, HISTORY_LEAVE };
/* A busy machine can take seconds to run one tmux command. Giving up on a
 * leave would let the agent's keys go to copy mode, which discards them. */
#define HISTORY_TMUX_MS 10000L

static bool history_available(struct app *app, const struct native_terminal *t) {
    const struct head *h = terminal_head(app, t);
    return !t->remote_host[0] && h && h->session[0] && !t->client.finished && !t->client.eof;
}

/* Drops the keys typed since the history was asked for; older input stays. */
static void history_keys_drop(struct native_terminal *t) {
    if (t->backlog_length > t->backlog_sent + t->before_history) t->backlog_length = t->backlog_sent + t->before_history;
}

/* The command ended. Without tmux history the client's model scrolls, and
 * keys held for the history are not the agent's to receive. */
static void history_done(struct app *app, struct native_terminal *t, int op, bool ok) {
    t->held = false;
    if (op == HISTORY_ENTER && !ok && t->history_next != HISTORY_LEAVE) {
        t->scrolling = true;
        history_keys_drop(t);
        return;
    }
    copy_text(app->notice, sizeof(app->notice), op == HISTORY_ENTER ? "Agent history: PgUp/PgDn or arrows scroll; q leaves" : "Back to live agent output");
}

static void history_start(struct app *app, struct native_terminal *t, int op) {
    const struct head *h = terminal_head(app, t);
    char target[TEXT + 8U];
    char *copy[] = {(char *)"tmux", (char *)"copy-mode", (char *)"-u", (char *)"-t", target, NULL};
    char *cancel[] = {(char *)"tmux", (char *)"send-keys", (char *)"-t", target, (char *)"-X", (char *)"cancel", NULL};
    t->history_next = HISTORY_NONE;
    if (!h) return;
    snprintf(target, sizeof(target), "=%s:", h->session);
    if (!native_capture_start(&t->history_job, op == HISTORY_ENTER ? copy : cancel, HISTORY_TMUX_MS)) { history_done(app, t, op, false); return; }
    t->history_op = op; t->held = true;
    t->before_history = t->backlog_length - t->backlog_sent;
}

/* One command at a time; the newest one asked for meanwhile runs next. Leaving
 * a history that has not opened yet drops the keys meant for it: they would
 * reach the agent instead, in front of what is typed next. */
static void history_request(struct app *app, struct native_terminal *t, int op) {
    if (!history_available(app, t)) return;
    if (!t->history_job.pid) { history_start(app, t, op); return; }
    if (op == HISTORY_LEAVE && t->history_op == HISTORY_ENTER && t->history_next != HISTORY_LEAVE) history_keys_drop(t);
    t->history_next = op;
}

static void history_step(struct app *app, struct native_terminal *t) {
    FILE *output;
    bool ok;
    int next = t->history_next;
    if (!t->history_job.pid || !native_capture_step(&t->history_job)) return;
    output = native_capture_result(&t->history_job, &ok);
    if (output) fclose(output);
    history_done(app, t, t->history_op, ok);
    if (next != HISTORY_NONE) history_request(app, t, next);
}

void native_terminal_history(struct app *app, struct native_terminal *t, bool enter) {
    if (t->remote_host[0]) { (void)remote_history(app, t, enter); return; }
    if (!enter) {
        if (!t->scrolling) history_request(app, t, HISTORY_LEAVE);
        t->scrolling = false; t->scroll = 0;
    } else if (history_available(app, t)) {
        t->scrolling = false;
        history_request(app, t, HISTORY_ENTER);
    } else t->scrolling = true;
}

void native_terminal_close(struct app *app, struct native_terminal *t) {
    if (!t->screen) return;
    outbox_lost(app, t);
    if (t->history_job.pid) native_capture_destroy(&t->history_job);
    outbox_clear(t);
    kt_pty_close(&t->client);
    free(t->screen); free(t->cells); free(t->history);
    memset(t,0,sizeof(*t)); t->client.fd=-1; t->client.pid=-1;
}

void native_terminals_destroy(struct app *app) {
    size_t i;
    if (!app->terminals) return;
    for (i=0;i<NATIVE_TERMINALS;i++) native_terminal_close(app,&app->terminals->slots[i]);
    free(app->terminals); app->terminals=NULL;
}

static size_t terminal_slot(struct app *app, const struct head *h) {
    size_t i, available = NATIVE_TERMINALS;
    for (i = 0; i < NATIVE_TERMINALS; i++) {
        struct native_terminal *t = &app->terminals->slots[i];
        if (!t->screen && available == NATIVE_TERMINALS) available = i;
        if (t->screen && terminal_is_head(h, t)) {
            app->terminals->selected = i;
            if (!t->client.finished && !t->client.eof) return i;
            native_terminal_close(app, t); return i;
        }
    }
    return available;
}

/* PTY children drop nesting variables. Carry the observed server explicitly. */
static bool attachment_socket(char socket[4096]) {
    const char *parent = getenv("TMUX");
    socket[0] = '\0';
    if (!parent || !parent[0]) return true;
    if (strlen(parent) >= 4096) return false;
    copy_text(socket, 4096, parent);
    for (int i = 0; i < 2; i++) {
        char *comma = strrchr(socket, ',');
        if (!comma) return false;
        *comma = '\0';
    }
    return socket[0] == '/';
}

static bool attachment_argv(const struct app *app, const struct head *h,
                            struct native_terminal *t, char *argv[12], char socket[4096]) {
    if (head_remote(h)) {
        argv[0]=(char *)app->hydra; argv[1]=(char *)"fleet"; argv[2]=(char *)"attach"; argv[3]=(char *)h->remote_host;
        argv[4]=(char *)"--project"; argv[5]=(char *)h->remote_project; argv[6]=(char *)"--instance"; argv[7]=t->instance;
        argv[8]=(char *)"--"; argv[9]=(char *)h->remote_branch; argv[10]=NULL;
    } else {
        argv[0]=(char *)app->hydra; argv[1]="tui"; argv[2]="--attach"; argv[3]=t->head; argv[4]=t->instance; argv[5]=NULL;
        if (!attachment_socket(socket)) return false;
        if (socket[0]) { argv[5]=socket; argv[6]=NULL; }
    }
    return true;
}

/* A recorded local interactive head whose tmux session is gone, and that is
 * not being torn down: opening it restarts its terminal. */
bool head_terminal_gone(const struct head *h) {
    return h && !head_remote(h) && !head_headless(h) && h->head_id[0] && h->instance[0] && strcmp(h->instance, "-") &&
        !strcmp(h->liveness, "stopped") && strcmp(h->desired, "stopping") && strcmp(h->desired, "stopped");
}

/* Restarts the terminal through the public CLI, which requires the existing
 * worktree and never creates, resets or cleans it; the head's profile decides
 * what starts in it (its resume recipe, or a shell for none). The pane opens
 * once the next snapshot shows the new instance. */
static bool terminal_restore(struct app *app, const struct head *h) {
    char branch[TEXT], output[8192], title[TEXT + 128];
    char *argv[] = {(char *)app->hydra, (char *)"resume", (char *)"--terminal", branch, NULL};
    copy_text(branch, sizeof(branch), h->branch);
    if (run_captured(app, argv, output, sizeof(output), 60000L)) {
        if (snprintf(title, sizeof(title), "Terminal for %s not restarted; its worktree and files are unchanged", branch) >= (int)sizeof(title))
            copy_text(title, sizeof(title), "Terminal not restarted; its worktree and files are unchanged");
        show_result(app, title, output);
        return false;
    }
    if (snprintf(app->notice, sizeof(app->notice), "Terminal for %s restarted in its worktree; opening it...", branch) >= (int)sizeof(app->notice))
        copy_text(app->notice, sizeof(app->notice), "Terminal restarted in its worktree; opening it...");
    copy_text(app->pending_task, sizeof(app->pending_task), branch);
    app->restart_pending = true;
    native_observations_cancel(app, 0);
    native_observations_tick(app, true);
    return false;
}

/* The user opening the selected head: a gone terminal is restarted first. */
bool native_terminal_attach(struct app *app) {
    const struct head *h = selected_head(app);
    if (head_terminal_gone(h)) return terminal_restore(app, h);
    return native_terminal_attach_head(app, h);
}

static bool terminal_start(struct app *app, const struct head *h, size_t available);

bool native_terminal_attach_head(struct app *app, const struct head *h) {
    size_t available;
    char refusal[TEXT];
    if (h && head_headless(h)) {
        copy_text(app->notice,sizeof(app->notice),"Headless head: it has no terminal to attach; its step output is in the conversation"); return false;
    }
    if (head_terminal_gone(h)) {
        copy_text(app->notice,sizeof(app->notice),"The terminal is gone; open the head from Work (a) to restart it"); return false;
    }
    if (!h || !h->head_id[0] || !h->instance[0] || !strcmp(h->instance,"-") ||
        !strcmp(h->desired,"headless")) {
        copy_text(app->notice,sizeof(app->notice),h && head_remote(h) ? "Select an interactive remote head with a current instance" : "Select a recorded local head to open an interactive pane"); return false;
    }
    if (remote_action_refusal(app, h, refusal, sizeof(refusal))) {
        copy_text(app->notice,sizeof(app->notice),refusal); return false;
    }
    if (!app->terminals) {
        app->terminals=calloc(1,sizeof(*app->terminals));
        if (!app->terminals) return false;
    }
    available = terminal_slot(app, h);
    if (available < NATIVE_TERMINALS && app->terminals->slots[available].screen &&
        !app->terminals->slots[available].client.finished && !app->terminals->slots[available].client.eof) return true;
    if (available==NATIVE_TERMINALS) {
        key_hint(app,app->notice,sizeof(app->notice),"","Four attached panes open; {terminal.close} closes only the selected client~Four attached panes open; close one before opening another");
        return false;
    }
    return terminal_start(app, h, available);
}

/* Starts an attach client for h in the free slot. */
static bool terminal_start(struct app *app, const struct head *h, size_t available) {
    struct native_terminal *t=&app->terminals->slots[available];
    char *argv[12], socket[4096];
    t->client.fd=-1; t->client.pid=-1;
    t->screen=calloc(1,sizeof(*t->screen));
    t->cells=calloc(NATIVE_TERMINAL_CELLS*2,sizeof(*t->cells));
    t->history=calloc(512U*256U,sizeof(*t->history));
    if (!t->screen || !t->cells || !t->history) goto fail;
    if (!kt_term_init(t->screen,t->cells,t->cells+NATIVE_TERMINAL_CELLS,512,256,t->history,256,80,24)) goto fail;
    copy_text(t->head,sizeof(t->head),h->head_id); copy_text(t->instance,sizeof(t->instance),h->instance);
    copy_text(t->label,sizeof(t->label),h->branch);
    if (head_remote(h)) {
        copy_text(t->remote_host,sizeof(t->remote_host),h->remote_host);
        copy_text(t->remote_project,sizeof(t->remote_project),h->remote_project);
    }
    if (!attachment_argv(app, h, t, argv, socket)) goto fail;
    if (!kt_pty_spawn(&t->client,app->hydra,argv,&app->saved,80,24)) goto fail;
    app->terminals->selected=available;
    copy_text(app->notice,sizeof(app->notice),"Attached; keys go to the agent; leaving or closing keeps it running");
    return true;
fail:
    /* screen can be absent when the first allocation failed. */
    kt_pty_close(&t->client); free(t->screen); free(t->cells); free(t->history);
    memset(t,0,sizeof(*t)); t->client.fd=-1; t->client.pid=-1;
    copy_text(app->notice,sizeof(app->notice),"Unable to allocate or start attachment client");
    return false;
}

/* Keeps input the client's queue has no room for, in order. */
static bool backlog_add(struct native_terminal *t, const void *bytes, size_t length) {
    size_t unsent=t->backlog_length-t->backlog_sent;
    char *grown;
    if (length>TERMINAL_BACKLOG-unsent) return false;
    if (t->backlog_sent) memmove(t->backlog,t->backlog+t->backlog_sent,unsent);
    t->backlog_length=unsent; t->backlog_sent=0;
    grown=realloc(t->backlog,unsent+length);
    if (!grown) return false;
    memcpy(grown+unsent,bytes,length);
    t->backlog=grown; t->backlog_length=unsent+length;
    return true;
}

/* Moves backlog into the client's queue as it drains. */
static void backlog_step(struct native_terminal *t) {
    while (!t->held && t->backlog_sent<t->backlog_length && !t->client.finished && t->client.fd>=0) {
        size_t room=sizeof(t->client.pending)-t->client.pending_length, left=t->backlog_length-t->backlog_sent;
        size_t part=left<room ? left : room;
        if (!part || !kt_pty_enqueue(&t->client,t->backlog+t->backlog_sent,part)) break;
        t->backlog_sent+=part;
        if (!kt_pty_flush(&t->client)) break;
    }
    if (t->backlog && t->backlog_sent==t->backlog_length) { free(t->backlog); t->backlog=NULL; t->backlog_length=t->backlog_sent=0; }
}

void native_terminal_send(struct app *app, struct native_terminal *t, const void *bytes, size_t length) {
    bool open=t && t->screen && !t->client.eof && !t->client.finished && t->client.fd>=0;
    if (open && !t->backlog && !t->held && kt_pty_enqueue(&t->client,bytes,length)) return;
    if (!open || !backlog_add(t,bytes,length))
        copy_text(app->notice,sizeof(app->notice),"Input not delivered: client disconnected or input queue full");
}

/* Queues Hydra-authored text for the agent's terminal. Control bytes become
 * spaces, so the text can neither submit itself nor end its paste framing. */
bool native_terminal_deliver(struct app *app, struct native_terminal *t, const char *text, bool submit) {
    char *copy;
    size_t i;
    if (!t || !t->screen || t->client.finished || t->client.eof || t->outbox_count>=4 || !(copy=strdup(text))) {
        copy_text(app->notice,sizeof(app->notice),"Input not delivered: agent client unavailable or busy");
        return false;
    }
    for (i=0;copy[i];i++) if ((unsigned char)copy[i]<32 || copy[i]==127) copy[i]=' ';
    t->outbox[t->outbox_count]=copy; t->outbox_submit[t->outbox_count++]=submit;
    return true;
}

static void outbox_shift(struct app *app, struct native_terminal *t) {
    if (t->notes_entry && !--t->notes_entry) diff_notes_typed(app, t->notes_branch);
    free(t->outbox[0]);
    memmove(t->outbox,t->outbox+1,(t->outbox_count-1)*sizeof(t->outbox[0]));
    memmove(t->outbox_submit,t->outbox_submit+1,(t->outbox_count-1)*sizeof(t->outbox_submit[0]));
    t->outbox_count--;
}

/* One entry per step once the client has drawn: the text goes in as a paste,
 * framed exactly as a user's paste is forwarded, and a submitted entry sends
 * Enter separately so the agent never mistakes it for pasted text. */
static void outbox_step(struct app *app, struct native_terminal *t) {
    if (t->client.finished || t->client.eof) { outbox_lost(app,t); return; }
    if (!t->outbox_count || !t->received || elapsed_ms(&t->outbox_at)<300) return;
    if (t->enter_pending) {
        native_terminal_send(app,t,"\r",1);
        t->enter_pending=false; outbox_shift(app,t);
    } else {
        if (t->screen->bracketed_paste) native_terminal_send(app,t,"\033[200~",6);
        native_terminal_send(app,t,t->outbox[0],strlen(t->outbox[0]));
        if (t->screen->bracketed_paste) native_terminal_send(app,t,"\033[201~",6);
        if (t->outbox_submit[0]) t->enter_pending=true;
        else outbox_shift(app,t);
    }
    (void)clock_gettime(CLOCK_MONOTONIC,&t->outbox_at);
}

/* Reads a bounded burst of client output into the terminal model. */
static void terminal_read(struct native_terminal *t) {
    size_t chunks;
    for (chunks=0; !t->client.eof && t->client.fd>=0 && chunks<8; chunks++) {
        char bytes[4096];
        ssize_t n=kt_pty_read(&t->client,bytes,sizeof(bytes));
        if (n<=0) {
            if (!n) kt_term_finish(t->screen);
            else if (errno!=EAGAIN && errno!=EINTR) kt_pty_close(&t->client);
            return;
        }
        if (!t->received) { t->received=true; (void)clock_gettime(CLOCK_MONOTONIC,&t->outbox_at); }
        kt_term_feed(t->screen,bytes,(size_t)n);
    }
}

/* A client is polled again when it has output, when it can take queued
 * input, and when Hydra-authored input is due. Its exit arrives as a signal. */
static void terminal_wake(const struct native_terminal *t) {
    bool queued=t->client.pending_length || (t->backlog && !t->held);
    if (t->client.fd<0 || t->client.eof) return;
    wake_fd(t->client.fd,(short)(queued && !t->client.finished ? POLLIN|POLLOUT : POLLIN));
    if (t->outbox_count && t->received && !t->client.finished) wake_at(&t->outbox_at,300);
}

/* One client: queued input out, a bounded burst of output in. */
static void terminal_pump(struct app *app, struct native_terminal *t) {
    uint64_t before=t->screen->history_serial;
    if (!kt_pty_flush(&t->client) || !kt_pty_reap(&t->client)) {
        copy_text(app->notice,sizeof(app->notice),"Attachment transport failed; recorded agent outcome is unchanged");
        kt_pty_close(&t->client);
    }
    history_step(app,t);
    backlog_step(t);
    terminal_read(t);
    if (t->scroll>t->screen->history_count) t->scroll=t->screen->history_count;
    if (t->scroll && t->screen->history_serial>before) {
        uint64_t added=t->screen->history_serial-before;
        t->scroll=added>t->screen->history_count-t->scroll ? t->screen->history_count : t->scroll+(size_t)added;
    }
    /* The client is always a tmux attach client, and its input is the
     * agent's input. tmux takes an answer to its terminal queries that
     * arrives after its 5-second query window for typed keys, and Hydra
     * cannot bound when its answer arrives (its own terminal can stall
     * it). The answers the model gives teach tmux nothing: it adds
     * features only for a level 61+ device-attributes answer and reads
     * its size from the PTY. So they are dropped, never typed. */
    if (t->screen->reply_length) {
        char reply[256];
        (void)kt_term_take_reply(t->screen,reply,sizeof(reply));
    }
    outbox_step(app,t);
    (void)kt_pty_flush(&t->client);
    terminal_wake(t);
}

void native_terminals_pump(struct app *app) {
    size_t i;
    if (!app->terminals) return;
    for (i=0;i<NATIVE_TERMINALS;i++)
        if (app->terminals->slots[i].screen) terminal_pump(app,&app->terminals->slots[i]);
}

static bool fill_glyph(uint32_t glyph) { return glyph == 0xb7U || glyph == '.'; }
static bool edge_glyph(uint32_t glyph) { return glyph == 0x2502U || glyph == 0x2518U || glyph == '|' || glyph == '+'; }

/* A row ending in tmux's out-of-window fill: a window edge, then dots to the
 * right margin. tmux draws this when another client set a smaller size. */
static bool fill_row(const struct kt_canvas *c, int y) {
    const struct kt_cell *row = c->cells + (size_t)y * (size_t)c->stride;
    int x = c->width - 1, dots = 0;
    while (x >= 0 && fill_glyph(row[x].glyph)) { x--; dots++; }
    return dots >= 4 && x >= 0 && edge_glyph(row[x].glyph);
}

/* Two such rows identify another client's window size, not agent output. */
static bool foreign_size(const struct kt_canvas *c) {
    int y, rows = 0;
    for (y = 0; y < c->height && rows < 2; y++) rows += fill_row(c, y);
    return rows >= 2;
}

void native_terminal_draw(struct app *app, struct native_terminal *t, struct kt_canvas *c, bool focused) {
    if (!t || !t->screen) return;
    if (c->width!=t->screen->primary.canvas.width || c->height!=t->screen->primary.canvas.height) {
        if (!kt_term_resize(t->screen,c->width,c->height) ||
            (!t->client.finished && !kt_pty_resize(&t->client,c->width,c->height)))
            copy_text(app->notice,sizeof(app->notice),"Attachment resize unavailable");
    }
    kt_term_draw(t->screen,c,t->scroll,focused && !t->scrolling);
    t->foreign_size = !t->scroll && foreign_size(c);
}
