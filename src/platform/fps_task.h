#pragma once

// Per-user, on-demand scheduled task ("LightAPM FPS") that starts the current
// executable with highest privileges. Created once from the elevated instance
// so later launches can start the FPS counter without asking for UAC again.
bool fps_task_ensure_installed();
bool fps_task_matches_current_exe();
bool fps_task_run();
