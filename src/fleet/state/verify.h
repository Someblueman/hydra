#ifndef HYDRA_FLEET_STATE_VERIFY_H
#define HYDRA_FLEET_STATE_VERIFY_H

/* hydra state verify: reads every record of state v2 and changes nothing.
 * state_v2_verify in lib/state_v2.sh checks the same for a snapshot without a
 * native helper; tests/test_state_verify.sh holds the two together. */
int state_verify_command(int argc, char **argv);
#endif
