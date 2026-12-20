# third_party/umeframe

UmeFrame (https://github.com/Minty245/UmeFrame), MIT licence (third_party/umeframe/LICENSE). Its own third-party
parts keep their licences (third_party/umeframe/third_party/*). The engine uses its hand tracking daemon
(fht-trackerd) to find and follow the hands.

`third_party/umeframe` is a git submodule: the `handpeek` branch of our fork, https://github.com/ppeau/UmeFrame.
That branch is UmeFrame at commit 622600e0eaac58442793bc451a52db519e30b9c7 plus one commit per change, so each can go back
to UmeFrame as a pull request (2 and 3 are off by default; 4 is on, with settings to turn it off):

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

Sent to UmeFrame: #22 (4), #23 (3), #24 (2), https://github.com/Minty245/UmeFrame/pulls.

To take a newer UmeFrame: in the fork, rebase `handpeek` onto UmeFrame's `main`, build and test on the headset,
push, then point this submodule at the new commit.
