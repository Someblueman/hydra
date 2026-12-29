#ifndef HYDRA_FLEET_PHONE_H
#define HYDRA_FLEET_PHONE_H
#include "fleet/waiting/waiting.h"

/* Alerts on the user's phone, for the agents of every project on this computer.
 *
 * $HYDRA_HOME/phone/ holds one value per file, private to the user:
 *   on       there while alerts are on; the rest is kept when they are off
 *   address  the ntfy topic they are sent to, https://<server>/<topic>
 *   token    what the server asks for, when it asks
 *   command  a program of the user's that sends them instead of ntfy
 *   turns    there when a finished turn is worth an alert too
 *   after    how many seconds an agent waits before the phone hears of it
 *   problem  why the last alert was not sent, until one is
 *
 * An alert names the project, the branch and what the agent needs, never the
 * question or the command: it passes through somebody else's server. */

/* An agent began to wait. When alerts are on, a process of its own sends one
 * if the agent still waits after a while: whoever sits at the computer answers
 * sooner and is left alone, and the agent never waits for a server. */
void phone_wait(const struct instance *instance, const struct waiting *wait);

/* hydra notify phone, hydra notify test phone, and that process:
 * hydra notify --phone-wait <project> <head> <instance> <since> <kind> <key> */
int phone_command(int argc, char **argv);
int phone_test(void);
int phone_wait_command(int argc, char **argv);
/* hydra phone: the page to answer agents from, see serve.h. */
int phone_page_command(int argc, char **argv);
/* What alerts are sent to; "" while they are off. */
void phone_target(char out[F_PATH]);
#endif
