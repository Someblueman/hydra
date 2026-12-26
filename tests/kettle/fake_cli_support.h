#ifndef HYDRA_TEST_FAKE_CLI_SUPPORT_H
#define HYDRA_TEST_FAKE_CLI_SUPPORT_H
/* Journeys against a scripted `hydra` that reads flags from a state directory
 * and logs the commands it was given in calls.log there. */
#include "pty_support.h"

extern char state[4096], evidence[4096], label[64];
/* An empty state directory and a HYDRA_HOME of its own that holds no record. */
void fresh_state(void);
void flag(const char *name);
/* The 64 digits that follow "KEY":" in a recorded envelope. */
void recorded_digest(const char *path, const char *key, char *out, size_t size);
bool called(const char *text);
/* Calls whose line starts with prefix. */
int calls(const char *prefix);
/* Saves the screen as evidence/LABEL-NAME.html and .txt. */
void capture(struct kt_session *s, const char *name);
#endif
