#ifndef HYDRA_FLEET_PHONE_TAILSCALE_H
#define HYDRA_FLEET_PHONE_TAILSCALE_H
#include "fleet/fleet.h"
#include "hydra_text.h"
#include <stdint.h>

/* What Tailscale says of this computer. Hydra only asks; the user changes it. */
struct tailscale {
    char program[F_PATH];
    char name[300];              /* computer.tailnet.ts.net */
    char login[512];             /* its user; "" when it belongs to a tag */
};
/* False without a Tailscale that is connected. */
HYDRA_MUST_USE bool tailscale_ask(struct tailscale *self);
/* Whether Tailscale Serve passes something on to this port. */
bool tailscale_carries(const struct tailscale *self, int64_t port);
#endif
