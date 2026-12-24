# third_party/umeframe

UmeFrame (https://github.com/Minty245/UmeFrame), MIT licence (third_party/umeframe/LICENSE). Its own third-party
parts keep their licences (third_party/umeframe/third_party/*). The engine uses its hand tracking daemon
(fht-trackerd) to find and follow the hands.

`third_party/umeframe` is a git submodule: the `handpeek` branch of our fork, https://github.com/ppeau/UmeFrame.
That branch is UmeFrame at commit 622600e0eaac58442793bc451a52db519e30b9c7 plus one commit per change, so each can go back
to UmeFrame as a pull request (2, 3, 6 and 7 are off by default; 4 and 5 are on, with settings to turn them off):

1. Name the tracker after the app that ships it (`PEEK_APP`: logs as `<app>-tracker`; messages describe the
   models instead of naming them). No behaviour change.
2. `record_det_scale` (1, 2 or 4, default 4 as upstream): record frames at a larger size, for tuning the hand
   search on our own recordings.
3. `mediapipe_search_zones` (default 0 = upstream): the palm search walks square zones of each lower camera's
   image at set quarter turns, in an order learned on Steam Frame recordings (2: the one we use). Tuned with
   `tools/ume-replay`.
4. Not-a-hand vote and contrast-equalised check (`umetrack_skeleton_*`, `umetrack_not_a_hand_s`,
   `umetrack_check_equalize`): drops tracks that follow objects, light patches or reflections, and keeps a resting
   hand in front of a bright background. Offline on two labelled sessions (318 s of real hands): no real hand
   dropped; resting right hand's failed checks 22% -> 8%; a static object 91% and a window-light patch 58% removed.
   Same check time on the Frame (36 ms).
5. Room calibration (`room_calibration_file`, `user_config`): the app writes a phase to a file ("hidden": the hands
   are out of view, "visible": the user shows them, "done"); the tracker measures the detector's and the check's
   scores and the hand's size, and writes the settings for this room to `user_config`, read after the main settings
   and kept across updates. Off unless `room_calibration_file` is set.
   While "hidden" runs, `<file>.live` says how many searches ran and what looked like a hand (only finds the landmark
   check accepts), and the search runs at full rate; the app can pause it.
6. Hand search options, off by default (`umetrack_lost_search_s`, `umetrack_duplicate_max_m`,
   `umetrack_side_swap_m`, `mediapipe_zone_order_<camera>`), plus counters in the log of why a find was skipped.
   Tried on a Frame recording (17 hands coming back, `tools/ume-replay --calib-visible`): none found hands sooner
   than the defaults, so they stay off.
7. `peek_share_frames` (default 0 = upstream; only built inside peekengine): the lower cameras' pictures with their
   poses, 5 sets a second, written for the apps while one asks for them (`src/tracker/frames_shm.h`). Hands are
   tracked only while an app wants hands. No picture is saved.

Sent to UmeFrame: #22 (4), #23 (3), #24 (2), https://github.com/Minty245/UmeFrame/pulls.

To take a newer UmeFrame: in the fork, rebase `handpeek` onto UmeFrame's `main`, build and test on the headset,
push, then point this submodule at the new commit.
