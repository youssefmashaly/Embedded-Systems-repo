# Action request to Claude Code

Audit the actual native model and generator in this folder against current repo firmware. Do not infer behavior from previews alone. Compare 15 real FSM states, all 30 chart transitions, temporal guards, safe fault recovery, camera validation ID/session handling, nine completed drops and counter increment timing, prevention of fourth column drop, HOMING/unknown-position behavior, and allowed Start Over states. Review output signals for repeated command hazards (entry/during actions vs firmware messages).

Read: `src/logic/fsm.c`, `src/logic/fsm.h`, `supervisor_logic.c/.h`, `rtos_msgs.h`, `task_supervisor.c`, motor/safety/servo/camera related sources, and `docs/STATEFLOW_CROSSCHECK.md` at their **current** paths. Run `tests/host/test_stateflow_contract.c` and relevant tests if the environment allows. Record exact commands, pass counts, current branch and commit hash. Explicitly distinguish host-test/Pico-build from real hardware testing.

Provide a verdict and a table with: model Stateflow path; actual firmware state/guard/action; PASS/MISMATCH/NOT VERIFIED; file:line evidence; minimal change needed, if any. Do not edit firmware without agreement. If model changes needed, suggest precise generator edits and send findings to Ahmed.

The `MS_03` project deliverable must ultimately be named `MS_03_Team_71_Diagram.slx`, kept in `MS_03/`, separate from these supporting audit materials.
