#ifndef HYDRA_FLEET_PHONE_SERVE_H
#define HYDRA_FLEET_PHONE_SERVE_H
#include "fleet/fleet.h"
#include <sys/types.h>

/* The page for the user's phone. It listens to this computer only; Tailscale
 * or another proxy of the user's carries it to the phone. What a phone can ask
 * for is the list in serve.c, and an answer names the wait it is for.
 *
 * $HYDRA_HOME/phone/page/ holds, beside what phones.h describes:
 *   url      where the user says the page is, else Tailscale is asked at start
 *   address  where phones find it, https://<host>
 *   login    the only Tailscale user it is for, when Tailscale carries it
 *   port     where it listens
 *   lock     locked by the process that serves */

/* hydra phone --serve, with the listening socket as its standard input. */
int page_serve(void);
/* The process that serves, or 0. */
pid_t page_running(void);
/* Where phones find the page; "" while it is off. */
void page_address(char out[F_PATH]);

extern const char *const page_html[], *const page_css[], *const page_js[];
#endif
