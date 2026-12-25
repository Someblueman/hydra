# Good tests

Tests that failed for a real defect in CI, in a pull request or on a developer's
machine, or that were written with the fix for one. Do not delete or weaken one
to save time; make it faster instead. Add a row when a test catches a mistake.
Run numbers are GitHub Actions run ids (13 to 30 November 2026).

| Test | What it caught |
| --- | --- |
| `c/test_fleet.c`, `c/test_fleet_capture.inc` | A command that filled its capture was not killed (six pull request runs, 43680741843 to 43701642003; fixed in 8c33616) |
| `test_fleet_install.sh`, `test_fleet_review.sh` | Hosts on 4.x were refused after the version bump (43712336142; 8c678cb) |
| `test_placement.sh`, `placement_transfer_cases.sh` | The same, admission output misread under macOS bash 3.2 (43713854043; 91dcad6) and launched work withdrawn from its claim (0ffed82) |
| `test_t2_headless.sh`, `test_t3_distributed.sh`, `test_task_acceptance.sh` and the `t2_headless_*`, `t3_distributed_*` and `task_*` cases they source | The 4.x refusal and the macOS admission defect (43712336142, 43713854043) |
| `test_workflow_approval.sh` | Two conflicting decisions were both recorded (43727922347, 43730055781; 76fd7c3) |
| `test_pool_recovery.sh`, `test_parallel.sh`, `test_locks.sh` | Locks that did not exclude with Rust coreutils: overlapping worker loops, one port given out twice (43730055781, 43732858892; 1d53457) |
| `test_remote_setup.sh`, `test_agent_locate.sh` | A broken tmux wrapper in PR 102 (45407153830) |
| `test_leftover_1x_files.sh` | Every command exited 1 while files left by Hydra 1.x existed (6f1dc33; fixed in 5116e40) |
| `test_remote_agents.sh` | The Find agents summary counted the wrong things (13c0ebd) |
| `test_workflow_runtime.sh` | A step kept the pid of a command it had already reaped (c2e1641) |
| `c/test_tui_mouse.inc`, `c/test_tui_attention.inc` | The Inbox dropped its notice while the seen store failed (08191de) |
| `kettle/test_plan_launch.c` | Plan keys dropped without a word (44839159295, 44848058601; bc05149, e4ba266) |
| `c/test_tui_setup.c` | A finished setup counted as unfinished (7a5930e) |
| `c/test_agent_profile.c` | A diagnostic excerpt longer than its limit (43578631356) |
