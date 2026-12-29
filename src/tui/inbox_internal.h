#ifndef HYDRA_TUI_INBOX_INTERNAL_H
#define HYDRA_TUI_INBOX_INTERNAL_H
#include "observations.h"
#include "attention.h"
#include "inbox.h"

/* What Inbox's list (inbox_list.c) and its actions (inbox.c) share. */

struct native_inbox *inbox_of(struct app *app);
void inbox_toggle_wait(struct native_inbox *in, const struct head *h);
bool inbox_user_finding(const struct recovery *r);
bool inbox_row_selectable(size_t row);
void inbox_entry_key(const struct app *app, const struct native_inbox *in, size_t row, char *out, size_t size);

#endif
