#include "component_internal.h"
#include <string.h>

/* One clock for everything that moves on a screen; see components.h. */

void kt_motion_init(struct kt_motion *m, uint64_t tag) {
    memset(m, 0, sizeof(*m));
    m->tag = tag;
    m->interval_ms = 80;
    m->enabled = true;
}

static void sync(struct kt_motion *m, struct kt_cmds *cmds) {
    bool wanted = m->enabled && m->wanted;
    if (wanted && !m->timer) m->timer = kt_cmd_timer(cmds, m->tag, m->interval_ms, m->interval_ms);
    if (!wanted && m->timer) {
        kt_cmd_cancel(cmds, m->timer);
        m->timer = 0;
    }
}

void kt_motion_want(struct kt_motion *m, bool wanted, struct kt_cmds *cmds) { m->wanted = wanted; sync(m, cmds); }
void kt_motion_enable(struct kt_motion *m, bool enabled, struct kt_cmds *cmds) { m->enabled = enabled; sync(m, cmds); }

bool kt_motion_update(struct kt_motion *m, const struct kt_msg *msg) {
    if (msg->type != KT_MSG_TIMER || msg->tag != m->tag || !m->timer || msg->u.timer.id != m->timer) return false;
    m->elapsed_ms += m->interval_ms;
    return true;
}

double kt_motion_phase(const struct kt_motion *m, unsigned period_ms) {
    if (!m->timer || !period_ms) return 0;
    return (double)(m->elapsed_ms % period_ms) / period_ms;
}

size_t kt_motion_frame(const struct kt_motion *m, size_t count, unsigned frame_ms) {
    return m->timer && count && frame_ms ? (size_t)(m->elapsed_ms / frame_ms % count) : 0;
}
