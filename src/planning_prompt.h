#ifndef HYDRA_PLANNING_PROMPT_H
#define HYDRA_PLANNING_PROMPT_H
#include <dirent.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The first instruction of an agent that plans before it changes anything:
 * for a task started in the control centre and for a part of an epic. */

/* The project's plan policy authorizes the head's own profile by default, so
 * the agent is told which agent it can give work to. */
static void planning_agent(const char *profile, char *tools, size_t tools_size, const char **step) {
    int a;
    if (!strcmp(profile, "none")) {
        (void)snprintf(tools, tools_size, " (this head has no agent profile, so a plan from it can only run commands)");
        *step = "this head has no agent profile, so use run steps only; ";
        return;
    }
    a = snprintf(tools, tools_size, " and profile:%s", profile[0] ? profile : "<your profile>");
    if (a < 0 || (size_t)a >= tools_size) tools[0] = '\0';
    *step = "an agent step gives the worker agent its complete instructions; ";
}

/* Where Hydra keeps the computers that are set up. */
static DIR *planning_remotes(void) {
    const char *home = getenv("HYDRA_HOME"), *user = getenv("HOME");
    bool own = home && *home;
    char path[4096];
    int n = snprintf(path, sizeof(path), "%s%s/fleet/remotes", own ? home : user ? user : "", own ? "" : "/.hydra");
    return n < 0 || (size_t)n >= sizeof(path) ? NULL : opendir(path);
}
/* The names of the computers set up for Hydra, joined by commas; "" when there
 * are none. */
static void planning_host_names(char *out, size_t size) {
    struct dirent *entry;
    size_t used = 0;
    DIR *all = planning_remotes();
    out[0] = '\0';
    if (!all) return;
    while ((entry = readdir(all))) {
        size_t length = strlen(entry->d_name);
        if (length <= 5 || entry->d_name[0] == '.' || strcmp(entry->d_name + length - 5, ".json") || used + length + 3 > size) continue;
        used += (size_t)snprintf(out + used, size - used, "%s%.*s", used ? ", " : "", (int)(length - 5), entry->d_name);
    }
    closedir(all);
}
/* What an agent that plans has to know about the other computers. Hydra picks
 * the free one when the plan starts; the agent knows what the work needs.
 * several: the agent divides a goal into parts. */
static void planning_hosts(bool several, char *out, size_t size) {
    char names[512];
    planning_host_names(names, sizeof(names));
    out[0] = '\0';
    if (!names[0]) return;
    (void)snprintf(out, size,
        "Plan for the computers there are: besides this one, %s can do whole plans, and Hydra brings the checked commit back. hydra plan hosts says which are free now, what kind of computer they are and which agents they have. "
        "%s"
        "Name a computer only for something that it alone has. Leave host out when the work needs this computer: files that are not in Git, its apps, or a push. ",
        names, several ? "Make parts that can run at the same time, and put \"host\": \"any\" in the plan of each part that can run anywhere, so that they go to free computers. "
                       : "Put \"host\": \"any\" in a plan that can run anywhere, so that it goes to a free one. ");
}

/* divisible: the agent may propose an epic instead of one plan. */
static bool planning_prompt(const char *name, const char *branch, const char *profile, const char *objective, const char *source, bool divisible, char *out, size_t size) {
    const char *divide = divisible ? "If the goal is too big for one plan, divide it with the user into an epic, a graph of plans, instead: hydra epic schema prints its format, and you publish it with hydra epic propose <epic.json>. " : "";
    char tools[256], hosts[1400];
    const char *step;
    int n;
    planning_agent(profile, tools, sizeof(tools), &step);
    planning_hosts(false, hosts, sizeof(hosts));
    n = snprintf(out, size,
        "Task: %s\nBranch: %s\nDiscuss and plan this objective with the user: %s\n\n"
        "Hydra planning handoff: plan only; do not implement or run anything before the user approves the plan in Hydra. "
        "Never commit while planning, and never change the user's checkout at %s or any branch; write only your plan file in this worktree. "
        "Write a short plan; hydra plan schema prints its format on one screen. It states the objective, the steps in order and what counts as done: "
        "%sa run step gives a command such as [\"make\", \"check\"]; each done_when criterion names the run step that checks it. "
        "Steps run in order on one new worker branch; agent steps that change different files can run side by side on branches of their own (branch), which a merge step then brings together. Hydra commits the worker's changes after each agent step, and a check passes when its command exits 0 on that commit. "
        "%s%s"
        "By default the project's plan policy (hydra plan policy) allows tools sh, git, make%s; two steps at a time, at most 120 minutes per plan; no retries. "
        "Publish from this head with hydra plan propose <plan.json>. Hydra checks the plan at once and prints what to fix: fix it and publish again. "
        "Republish when the user asks for changes. "
        "If Hydra reports invalid_source, relay its message and recovery; never tell the user to start Hydra from a .hydra-worktrees directory. "
        "The user reviews the plan with hydra plan show and approves it with hydra plan approve or in the control centre; never approve or run a plan yourself. "
        "Requested changes and run updates arrive in this conversation as lines starting with Hydra:; after approval, follow and report the run but do not execute or modify it. "
        "A saved proposal is not approval or completed work.",
        name, branch, objective[0] ? objective : "Ask the user what they want to achieve, then discuss a plan.", source, step, divide, hosts, tools);
    return n > 0 && (size_t)n < size;
}
#endif
