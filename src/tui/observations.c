#include "internal.h"
#include "actions.h"
#include "capture.h"
#include "diff.h"
#include "observations.h"
#include "plan_view.h"
#include "remote_view.h"
#include "review.h"
#include "run_text.h"
#include "settings_page.h"
#include "setup.h"
#include "statistics_view.h"
#include "work.h"
#include "epics.h"
#include "wakes.h"
#include "fleet_budget.h"
#include "snapshot.h"
#include "store.h"
#include "wake.h"
#include "attention.h"
#include "inbox.h"
/* One in-flight read per source. Completed snapshots replace whole models;
 * terminal input and output continue while an adapter runs or times out. */


void native_observations_cancel(struct app *app, size_t source) {
    if (!app->observations || source>=OBSERVE_SOURCES) return;
    native_capture_destroy(&app->observations->jobs[source]);
    if (source==OBSERVE_HEADS) snapshot_cancel(app->snapshot);
    app->observations->again[source]=false;
}

void native_observations_destroy(struct app *app) {
    struct native_capture *jobs[OBSERVE_SOURCES+1];
    size_t i;
    native_evidence_destroy(app);
    native_review_destroy(app);
    inbox_destroy(app);
    pulls_destroy(app);
    epics_destroy(app);
    wakes_destroy(app);
    diff_destroy(app);
    settings_destroy(app);
    free(app->links); app->links=NULL;
    native_controls_tick(app); /* Reap finished owners; active owners survive UI exit. */
    if (!app->observations) return;
    for (i=0;i<OBSERVE_SOURCES;i++) jobs[i]=&app->observations->jobs[i];
    jobs[OBSERVE_SOURCES]=&app->observations->preview;
    native_captures_destroy(jobs,OBSERVE_SOURCES+1);
    snapshot_free(app->snapshot); app->snapshot=NULL;
    free(app->observations); app->observations=NULL;
}

static bool observations_ready(struct app *app) {
    size_t i;
    if (app->observations) return true;
    app->observations=calloc(1,sizeof(*app->observations));
    if (!app->observations) return false;
    for (i=0;i<OBSERVE_SOURCES;i++) app->observations->jobs[i].fd=-1;
    app->observations->preview.fd=-1;
    return true;
}

static void complete_snapshot(struct app *app, FILE *input, bool timed_out) {
    bool complete=input!=NULL;
    int result=accept_model_data(app,input);
    record_snapshot(app,result==0);
    if (!result) new_task_attach(app);
    if (!strcmp(app->notice,"Loading snapshot...")) app->notice[0]='\0';
    if (result && (timed_out || !complete)) snprintf(app->snapshot_error,sizeof(app->snapshot_error),"state read %s; showing last good snapshot",
        timed_out ? "timed out" : "failed");
}

/* The remote observation: the fleet stream, read beside the local one. A
 * failure keeps the rows already shown as the last observation and says so. */
static void complete_remote(struct app *app, FILE *input, bool timed_out) {
    bool complete=input!=NULL;
    char error[TEXT], saved[TEXT];
    copy_text(saved,sizeof(saved),app->snapshot_error);
    if (!accept_model_data(app,input)) {
        copy_text(app->snapshot_error,sizeof(app->snapshot_error),saved);
        if (app->fleet && app->statistics) statistics_visible(app);
        if (app->view==6) native_setup_hosts_refresh(app);
        /* The local rows are still those from before a restart. */
        if (!app->restart_pending) new_task_attach(app);
        /* Nothing to follow remotely: look again later rather than every cycle. */
        app->remote_next=time(NULL)+(app->model.host_count ? 0 : HYDRA_TUI_REMOTE_IDLE_SECONDS);
        return;
    }
    copy_text(error,sizeof(error),app->snapshot_error);
    copy_text(app->snapshot_error,sizeof(app->snapshot_error),saved);
    remote_failed(app,timed_out ? "remote observation timed out" : !complete ? "remote observation failed" : error);
    app->remote_next=time(NULL)+HYDRA_TUI_REMOTE_RETRY_SECONDS;
}

static long observation_budget(const struct app *app, size_t source) {
    (void)app;
    if (source==OBSERVE_REMOTE) return HYDRA_FLEET_TUI_CAPTURE_BUDGET_MS;
    return source==OBSERVE_HEADS ? HYDRA_TUI_LOCAL_CAPTURE_BUDGET_MS : 3500L;
}

/* Whether the periodic refresh reads a source. Runs group heads in every
 * local view; outside the graph views the workflow read waits for a first
 * good head snapshot. */
static bool observation_shown(const struct app *app, size_t source) {
    if (source==OBSERVE_WORKFLOWS) return app->view==7 || app->snapshot_at;
    /* The fleet entry's statistics are the hosts' own (D), from the remote stream. */
    if (source==OBSERVE_STATISTICS) return app->view==8 && !app->fleet;
    return source==OBSERVE_LINKS && app->view==7;
}

/* Takes a finished read; input is NULL when it failed. A complete read is
 * remembered with the stamp of the runs it was started on. */
static void observation_accept(struct app *app, size_t source, FILE *input) {
    bool ok=true;
    if (source==OBSERVE_WORKFLOWS) { ok=accept_workflows(app,input)==0; statistics_graph_arrived(app,ok); }
    else if (source==OBSERVE_STATISTICS) ok=accept_statistics(app,input)==0;
    else ok=native_links_accept(app,input);
    app->observations->kept[source].valid=ok;
    app->observations->kept[source].stamp=app->observations->kept[source].asked;
    app->observations->kept[source].reused=0;
}

/* Do not refresh what has not changed. A look at the runs directory in the
 * state store says what the CLI's workflow readers would print: a
 * project without runs gets the document they print for it, and runs whose
 * records are unchanged keep the read they have. A run that has not ended is
 * always asked for (its state depends on the clock and on a live owner), and
 * an unchanged read of ended runs is asked for again every
 * WORKFLOW_REUSE_LIMIT refreshes, in case a record changed in place. */
#define WORKFLOW_REUSE_LIMIT 15U

static FILE *document(const char *text) {
    FILE *file=tmpfile();
    if (file && (fputs(text,file)==EOF || fseek(file,0,SEEK_SET)!=0)) { fclose(file); file=NULL; }
    return file;
}

/* What the CLI prints for a project that records no run. Outside a project
 * the links reader fails, and so does this. */
static void no_runs_accept(struct app *app, size_t source, const struct store_location *where, const struct store_runs *runs) {
    char text[STORE_PATH+STORE_TEXT+64], root[STORE_PATH];
    size_t i;
    if (source==OBSERVE_WORKFLOWS) { observation_accept(app,source,document("HYDRA_WORKFLOW_TUI\t2\n")); return; }
    if (!runs->project[0] || !where->toplevel[0]) { observation_accept(app,source,NULL); return; }
    copy_text(root,sizeof(root),where->toplevel);
    for (i=0;root[i];i++) if (root[i]=='\t' || root[i]=='\r' || root[i]=='\n') root[i]=' ';
    snprintf(text,sizeof(text),"HYDRA_WORKSPACE_LINKS\t1\nP\t%s\t%s\nZ\n",runs->project,root);
    observation_accept(app,source,document(text));
}

/* True when a workflow source needs no CLI read now. asked: the user asked
 * for a fresh read, which unchanged records do not answer. */
static bool workflow_shortcut(struct app *app, size_t source, bool asked) {
    const struct store_location *where=snapshot_where(app->snapshot);
    struct store_runs runs;
    bool links=source==OBSERVE_LINKS;
    if (!where || (source!=OBSERVE_WORKFLOWS && !links)) return false;
    store_runs(where,&runs);
    if (!runs.count) {
        no_runs_accept(app,source,where,&runs);
        app->observations->kept[source].valid=false;
        return true;
    }
    app->observations->kept[source].asked=links ? runs.graphs : runs.records;
    if (asked || !app->observations->kept[source].valid || app->observations->kept[source].stamp!=app->observations->kept[source].asked) return false;
    if (links) return true;
    if (!runs.settled || ++app->observations->kept[source].reused>WORKFLOW_REUSE_LIMIT) return false;
    app->workflow_at=time(NULL);
    return true;
}

/* What the states of the recorded runs are now; 0 until the repository is found. */
static unsigned long long run_states(const struct app *app) {
    const struct store_location *where=snapshot_where(app->snapshot);
    struct store_runs runs;
    if (!where) return 0;
    store_runs(where,&runs);
    return runs.states;
}

/* The figures of Stats cover days: a good sample is shown for this long, or
 * until a run starts, ends or waits. What the user does (opening the page,
 * its filters, ctrl+r) asks for a new one with statistics_request. */
#define STATISTICS_SECONDS 30
static bool statistics_current(const struct app *app) {
    time_t age=app->statistics ? time(NULL)-app->statistics->received : -1;
    return app->observations->kept[OBSERVE_STATISTICS].valid && age>=0 && age<STATISTICS_SECONDS &&
        app->observations->kept[OBSERVE_STATISTICS].stamp==run_states(app);
}

/* The store answers the workflow sources only once the first refresh has
 * found the repository; until then their reads wait for it. */
static bool location_pending(const struct app *app, size_t source) {
    return (source==OBSERVE_WORKFLOWS || source==OBSERVE_LINKS) &&
        !snapshot_where(app->snapshot) && snapshot_active(app->snapshot);
}

/* Starts the CLI read of a workflow source. */
static void observation_start(struct app *app, size_t source) {
    static const char *const commands[]={[OBSERVE_WORKFLOWS]="tui-data",[OBSERVE_STATISTICS]="statistics-data",[OBSERVE_LINKS]="--workspace-links"};
    char *argv[]={(char *)app->hydra,"workflow",(char *)commands[source],NULL};
    app->observations->again[source]=false;
    if (source==OBSERVE_STATISTICS) app->observations->kept[source].asked=run_states(app);
    if (!native_capture_start(&app->observations->jobs[source],argv,observation_budget(app,source))) observation_accept(app,source,NULL);
}

/* The local head whose uncommitted-file count is on screen; "" for none. */
static const char *counted_branch(struct app *app) {
    const struct head *h=app->view==7 ? work_output_head(app) : NULL;
    return h && !head_remote(h) ? h->branch : "";
}

/* Starts the read of the head snapshot from the state store; it advances on
 * later ticks. fresh: the user asked for it, or did something, so the count on
 * screen is read whatever is known. A head that was not counted last always
 * is. */
static void store_start(struct app *app, bool fresh) {
    const char *shown=counted_branch(app);
    if (strcmp(app->observations->counted,shown)) fresh=true;
    copy_text(app->observations->counted,sizeof(app->observations->counted),shown);
    app->observations->again[OBSERVE_HEADS]=false;
    if (!app->snapshot) app->snapshot=snapshot_new(app->hydra);
    if (app->snapshot) { snapshot_begin(app->snapshot,shown,fresh,observation_budget(app,OBSERVE_HEADS)); return; }
    record_snapshot(app,false); app->notice[0]='\0';
    copy_text(app->snapshot_error,sizeof(app->snapshot_error),"Unable to start snapshot observation");
}

static bool observation_running(const struct app *app, size_t source) {
    if (source==OBSERVE_HEADS && snapshot_active(app->snapshot)) return true;
    return app->observations->jobs[source].pid!=0;
}

void native_observations_request(struct app *app, size_t source) {
    if (source>=OBSERVE_ATTENTION || (app->fleet && source==OBSERVE_STATISTICS) || !observations_ready(app)) return;
    if (observation_running(app,source) || location_pending(app,source)) app->observations->again[source]=true;
    else if (source==OBSERVE_HEADS) store_start(app,true);
    else if (!workflow_shortcut(app,source,true)) observation_start(app,source);
}

bool native_observations_loading(const struct app *app, size_t source) {
    return app->observations && source<OBSERVE_SOURCES && observation_running(app,source);
}

/* Another head came on screen than the one counted last: it is counted now
 * rather than at the next refresh. Moving on from a head waits until the
 * selection rests, so that a held key does not start a refresh per row. */
#define SHOWN_REST_MS 150L
static bool head_uncounted(struct app *app) {
    struct native_observations *o=app->observations;
    const char *shown=app->snapshot_at ? counted_branch(app) : "";
    if (strcmp(o->shown,shown)) {
        copy_text(o->shown,sizeof(o->shown),shown);
        (void)clock_gettime(CLOCK_MONOTONIC,&o->shown_at);
    }
    if (!shown[0] || !strcmp(o->counted,shown)) return false;
    if (!o->counted[0] || elapsed_ms(&o->shown_at)>=SHOWN_REST_MS) return true;
    wake_at(&o->shown_at,SHOWN_REST_MS);
    return false;
}

/* The head snapshot read from the store: take a finished refresh, then start
 * the next one when it is due or was asked for meanwhile. Only the timer's
 * refresh (app->periodic) may reuse the count on screen. */
static void store_tick(struct app *app, bool request) {
    FILE *rows;
    bool timed_out;
    if (snapshot_active(app->snapshot) && snapshot_step(app->snapshot,&rows,&timed_out)) complete_snapshot(app,rows,timed_out);
    if (request && !app->periodic) app->observations->again[OBSERVE_HEADS]=true;
    if (snapshot_active(app->snapshot)) return;
    if (request || app->observations->again[OBSERVE_HEADS] || head_uncounted(app)) store_start(app,app->observations->again[OBSERVE_HEADS]);
    /* A refresh with nothing to wait for has already ended. */
    if (snapshot_active(app->snapshot) && snapshot_step(app->snapshot,&rows,&timed_out)) complete_snapshot(app,rows,timed_out);
}

/* One source: take its finished read, then start the next one when the
 * refresh is due or one was asked for meanwhile. */
static void observation_tick(struct app *app, size_t source, bool request) {
    struct native_capture *job=&app->observations->jobs[source];
    if (job->pid && native_capture_step(job)) observation_accept(app,source,native_capture_take(job));
    if (job->pid) return;
    if (!request && !app->observations->again[source]) return;
    if (location_pending(app,source)) { app->observations->again[source]=true; return; }
    if (source==OBSERVE_STATISTICS && !app->observations->again[source] && statistics_current(app)) return;
    if (observation_shown(app,source) && !workflow_shortcut(app,source,app->observations->again[source])) observation_start(app,source);
    app->observations->again[source]=false;
}

/* `hydra fleet tui` (the compatibility entry) reads the fleet helper's own
 * stream; `hydra tui` reads it through the hydra command, which answers with an empty
 * stream when no host is registered or the helper is not built. */
static void remote_source_tick(struct app *app, bool request) {
    struct native_capture *p=&app->observations->jobs[OBSERVE_REMOTE];
    char *argv[]={(char *)app->hydra,app->fleet ? "fleet" : "tui",app->fleet ? "tui-visual-data" : "--remote-data",
        app->remote_asked ? "--now" : NULL,NULL};
    if (p->pid && native_capture_step(p)) {
        bool timed_out=p->timed_out;
        FILE *input=native_capture_take(p);
        complete_remote(app,input,timed_out);
    }
    if (!request || p->pid || time(NULL)<app->remote_next) return;
    app->remote_asked=false;
    if (!native_capture_start(p,argv,observation_budget(app,OBSERVE_REMOTE))) {
        remote_failed(app,"unable to start the remote observation");
        app->remote_next=time(NULL)+HYDRA_TUI_REMOTE_RETRY_SECONDS;
    }
}

/* What waits for the user in workflow runs: the stream Inbox and its badge
 * show. A run that has not ended can ask something at any time, so while one
 * exists it is read at every refresh while Inbox is shown and every
 * ATTENTION_BADGE_SECONDS otherwise, once a head snapshot arrived, so other
 * screens do not start a CLI read per refresh. Runs that have all ended ask
 * nothing new before their records change: until then they are not read off
 * Inbox, and on it every ATTENTION_REUSE_SECONDS, together with the marks
 * other windows made. A failed read is repeated at the next refresh. */
#define ATTENTION_BADGE_SECONDS 15
#define ATTENTION_REUSE_SECONDS 30
static unsigned long long attention_stamp;
/* Whether the last read said what the runs ask: one whose producer failed is
 * partial and has no item. */
static bool attention_answered(const struct native_attention *a) {
    return a->have_good && !a->stale && (!a->partial || a->count);
}

bool native_observations_attention_due(struct app *app, time_t last) {
    const struct store_location *where=snapshot_where(app->snapshot);
    struct store_runs runs;
    bool shown=app->view==9, current;
    if (!shown && (!app->snapshot_at || (last && time(NULL)-last<ATTENTION_BADGE_SECONDS))) return false;
    if (!shown && attention_no_runs(app)) return false;
    /* Remote items come with the same stream; the local store says nothing about them. */
    if (app->fleet || app->model.host_count || app->remote_stale || !where) return true;
    store_runs(where,&runs);
    current=runs.settled && last && runs.records==attention_stamp;
    if (!shown && (!runs.count || current)) return false;
    if (shown && current && app->periodic && attention_answered(app->attention) &&
        time(NULL)-last<ATTENTION_REUSE_SECONDS) return false;
    /* A read in flight may have begun before the records it is asked for. */
    if (!app->observations->jobs[OBSERVE_ATTENTION].pid) attention_stamp=runs.records;
    return true;
}

void native_observations_tick(struct app *app, bool request) {
    size_t source;
    native_plan_tick(app,request);
    native_plan_launch_tick(app,request);
    native_controls_tick(app);
    if (!app->observations && (!request || !observations_ready(app))) return;
    store_tick(app,request);
    for (source=OBSERVE_WORKFLOWS;source<OBSERVE_ATTENTION;source++) observation_tick(app,source,request);
    remote_source_tick(app,request);
    preview_tick(app);
    native_evidence_tick(app,request);
    native_attention_tick(app,request);
    pulls_tick(app,request);
    epics_tick(app,request);
    wakes_tick(app,request);
    diff_tick(app,request);
    settings_tick(app);
    if (request) inbox_refresh(app);
    native_review_tick(app);
}
