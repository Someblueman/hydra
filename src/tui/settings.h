#ifndef HYDRA_TUI_SETTINGS_H
#define HYDRA_TUI_SETTINGS_H
#include "internal.h"
#include "capture.h"
/* The Settings screen: what `hydra tui --settings-data` says is set
 * (settings_model.c), drawn as one list with the selected setting beside it
 * (settings_draw.c), and changed through the same commands a user would type
 * (settings.c). The control centre writes no setting itself. */

enum setting_group { GROUP_AGENTS, GROUP_LIMITS, GROUP_SCREEN, GROUP_PHONE, GROUP_PROJECT, GROUP_NOTIFY, GROUP_PLANS };
/* AGENT: one of the agents that can do it, or none chosen. SWITCH: Enter
 * turns it on or off. CHOICE: fixed values. NUMBER: least to most. LIST: adds
 * and removes entries. TEXT: a line. */
enum setting_kind { SET_AGENT, SET_SWITCH, SET_CHOICE, SET_NUMBER, SET_LIST, SET_TEXT };
enum setting_id {
    SETTING_HEADS, SETTING_STEPS, SETTING_HOST_LIMIT, SETTING_PROJECT_LIMIT, SETTING_DISK,
    SETTING_THEME, SETTING_MOTION, SETTING_PULLS, SETTING_PHONE, SETTING_PHONE_PAGE,
    SETTING_PROJECT_HEADS, SETTING_PROJECT_STEPS, SETTING_WAITING, SETTING_TURN,
    SETTING_REVIEW, SETTING_ROUNDS, SETTING_PLAN_STEPS, SETTING_PLAN_MINUTES, SETTING_PLAN_HEADS,
    SETTING_TOOLS, SETTING_PROTECTED, SETTING_PUSH, SETTINGS
};
struct setting {
    const char *key;        /* its name in the data */
    enum setting_group group;
    enum setting_kind kind;
    const char *name, *help;
    const char *command;    /* what sets it in a terminal */
    const char *fallback;   /* the value nobody chose */
    long least, most;       /* NUMBER */
};
extern const struct setting settings_table[SETTINGS];

/* The most text a read of the settings takes. */
#define SETTINGS_BYTES 65536
#define SETTINGS_AGENTS 24
#define SETTINGS_ITEMS 64
enum { AGENTS_HEADS, AGENTS_STEPS, AGENT_LISTS };
struct settings_list { char item[SETTINGS_ITEMS][204]; size_t count; };
struct settings_agents { char name[SETTINGS_AGENTS][65]; size_t count; };
struct settings_model {
    bool project, registered;   /* started in a repository; Hydra knows it */
    char project_name[128];
    char value[SETTINGS][256];
    struct settings_list tools, protect;
    struct settings_agents agents[AGENT_LISTS];
    char queue[16], labels[2100];   /* of the run limits, kept as they are */
};
/* False unless text is a whole settings document. */
bool settings_parse(struct settings_model *m, const char *text);
/* A setting as the list shows it. */
void settings_value(const struct settings_model *m, enum setting_id id, char *out, size_t size);
/* Whether it is still what Hydra does when nobody chose. */
bool settings_untouched(const struct settings_model *m, enum setting_id id);
/* The list a LIST setting holds. */
const struct settings_list *settings_items(const struct settings_model *m, enum setting_id id);
/* The environment variable that goes before a saved setting, when it is set. */
const char *settings_override(enum setting_id id);
#define SETTINGS_ARGV 12
struct settings_command { char *argv[SETTINGS_ARGV]; char text[4][32]; };
/* The command that gives a setting a value ("" goes back to its fallback);
 * for a LIST, adds the value or removes it. Borrows value and m. */
void settings_command(struct settings_command *c, const char *hydra, const struct settings_model *m, enum setting_id id,
                      const char *value, bool remove);
/* The choices of a CHOICE setting: value i, and its words, or NULL. */
const char *settings_choice(enum setting_id id, size_t i, const char **words);

struct native_settings {
    struct settings_model model;
    struct native_capture job;
    size_t selected, top;
    int page_rows;
    bool read, failed;
};
/* The settings listed now, in order. */
size_t settings_rows(const struct settings_model *m, enum setting_id out[SETTINGS]);
enum setting_id settings_selected(const struct native_settings *s);
#endif
