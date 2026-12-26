#ifndef HYDRA_FLEET_TRANSPORT_SHARED_H
#define HYDRA_FLEET_TRANSPORT_SHARED_H
#include "fleet/transport/remote.h"

/* One OpenSSH master per alias, shared by every call to that alias. It is
 * used only by an alias that f_remote_load marked `share`; setup, enrollment
 * and discovery build their own f_remote and always log in afresh, because a
 * shared connection does not check the host key again. Sharing is never
 * required: whenever the master cannot be used the call logs in by itself. */
enum f_shared_mode { F_SHARED_NONE, F_SHARED_USE, F_SHARED_OPEN };
struct f_shared { enum f_shared_mode mode; int lock; char path[F_PATH], peer[256]; };
/* Decides how one call connects. With may_open a call that finds no master
 * becomes it (F_SHARED_OPEN) and holds the alias's lock until f_shared_end.
 * With F_SHARED_USE peer is the host key the master checked. It is read
 * before the call, because the master can be replaced while the call runs. */
void f_shared_begin(const struct f_remote *remote, bool may_open, struct f_shared *shared);
/* Records the host key a new master checked, and sets aside a master whose
 * call timed out, so that the next call logs in again. */
void f_shared_end(const struct f_remote *remote, struct f_shared *shared, const struct f_capture *cap);
/* Stops the master of remote from taking new calls. Those already running
 * finish, and the connection closes with the last of them. */
void f_shared_close(const struct f_remote *remote);
#endif
