#ifndef HYDRA_TUI_ONBOARDING_FLOW_H
#define HYDRA_TUI_ONBOARDING_FLOW_H
#include "onboarding.h"
#include <time.h>
/* The onboarding operator view as a layer over the Hosts tab (like remote
 * setup): it owns input while open, runs one CLI child at a time and shows
 * that child's envelope. Review (discover, qualify, status, the lists) and
 * mutation (`enroll apply`, only after a confirmation that names the intent
 * digest and the command) are separate screens and separate commands. */
enum onb_screen { ONB_SCREEN_LIST, ONB_SCREEN_DETAIL, ONB_SCREEN_CHANGES, ONB_SCREEN_SELECT, ONB_SCREEN_REVIEW, ONB_SCREEN_INTENT, ONB_SCREEN_RUNNING, ONB_SCREEN_ERROR };
enum onb_job { ONB_JOB_NONE, ONB_JOB_HOME, ONB_JOB_DISCOVER, ONB_JOB_QUALIFY, ONB_JOB_REVIEW, ONB_JOB_STATUS, ONB_JOB_APPLY };
#define ONB_FORM_FIELDS 5
enum { ONB_SELECT_ALIASES, ONB_SELECT_SOURCE, ONB_SELECT_NAMES, ONB_SELECT_INVENTORY, ONB_SELECT_CONFIG };
enum { ONB_REVIEW_PROJECT, ONB_REVIEW_ALIAS, ONB_REVIEW_PACKAGE, ONB_REVIEW_SHA256, ONB_REVIEW_PREFIX };
struct onb_field { char text[ONB_SELECTION_TEXT]; struct kt_textinput input; };

struct native_onboarding {
    struct onb_model *model;
    struct onb_argv argv;
    struct setup_capture job;
    struct onb_filter filter;
    struct onb_field select_fields[ONB_FORM_FIELDS], review_fields[ONB_FORM_FIELDS];
    time_t job_started;
    size_t selected, scroll, scroll_limit, detail_index;
    enum onb_screen screen, back;
    enum onb_job job_kind;
    int focus;
    /* detail_record: the detail screen shows a source record, not a candidate.
     * loaded: the records of the onboarding directory were read once.
 * form_qualify: the selection form was opened by Q and submits a qualify. */
    /* unseen: a command finished while the view was closed; opening it again
     * shows the screen and notice it ended on. */
    bool unseen;
    bool open, more, detail_record, directory_known, loaded, form_qualify;
    char directory[ONB_PATH], intent_path[ONB_PATH], candidate[80], job_label[96], notice[256], problem[200], text[256];
};

struct native_onboarding *native_onboarding_state(struct app *app);
/* Form editing (onboarding_form.c). */
void onb_form_init(struct native_onboarding *s);
struct onb_field *onb_form_fields(struct native_onboarding *s);
bool onb_form_key(struct native_onboarding *s, const struct kt_event *e);
void onb_form_insert(struct native_onboarding *s, const char *bytes, size_t length);
/* The job a screen leads to, for the running label. */
void onb_job_label(enum onb_job kind, char *out, size_t size);
/* Opens the detail screen of the selected row (a candidate or a source record). */
void onb_open_detail(struct native_onboarding *s);
#endif
