# Fix the intro-to-main-menu transition on Linux

The target is a normal `tod_native --engine` launch in which the intro finishes or the player skips it, the authored front end handles any language prompt, and the player reaches a readable, interactive title menu. Use the title menu accepting a selection as the completion test. Movie completion, a visible language flag, and successful loading of `Overdose.scene` are intermediate observations.

## Starting evidence

At commit `7850e22`, natural movie completion and the skip path both loaded the gameplay scene and survived 60 collision passes. A screen capture after natural completion showed the speed HUD. Down and Return produced identical captures. A comparison run with `TOD_NO_TRANSITION=1` kept the intro scene alive and revealed overlapping, partly inverted language-selection artwork. The trace showed six language labels and two calls to `IntroMain::Proc_725920`. That local procedure currently logs and pops its frame. Its intended behavior and its role in reaching the title menu still need verification.

## 1. Reproduce both outcomes

Run these commands from the research repo in a graphical session. Set `game_dir` to the installed game directory. Start each run with the same language/save settings. Keep screenshots and game-derived logs outside Git.

```bash
game_dir=/tmp/tod-game
out=$(mktemp -d /tmp/tod-menu.XXXXXX)
engine=../build-linux/tod_native
env -u TOD_SCENE -u TOD_NO_MOVIE -u TOD_SKIP_INTRO -u TOD_NO_TRANSITION \
    TOD_SCRIPT_TRACE=1 TOD_TEXT_TRACE=1 \
    "$engine" --engine --game-dir "$game_dir" >"$out/default.log" 2>&1
# After closing the first run, repeat with the intro scene retained.
env -u TOD_SCENE -u TOD_NO_MOVIE -u TOD_SKIP_INTRO TOD_NO_TRANSITION=1 \
    TOD_SCRIPT_TRACE=1 TOD_TEXT_TRACE=1 \
    "$engine" --engine --game-dir "$game_dir" >"$out/stay.log" 2>&1
rg -n 'cutscene finished|skipped by user|Scene instantiate all completed|\[IntroMain\]|\[text\]' "$out"/*.log
```

Capture the window just after the movie ends, after one Down press, and after Return. Record the active scene, selected row, and resulting screen at each point. The Linux completion message says “transitioning” even when the override suppresses the scene request. Confirm the actual scene at `OpenScene` or from the blocks loaded afterward. Use `TOD_UPDATE_TRACE=1` separately if thread counts are needed. One diagnostic run with update tracing crashed after the transition. Capture its backtrace if it recurs.

## 2. Identify who owns movie completion

Trace the normal path from `Scene::Start` through `StartFirstMovieInScene`, `PlayNativeMovie`, `MoviePlayer::Update`, and `KapowEngineClass::UpdateGame`. Compare it with the scripted path through `PlayWithStopEventAllocated`. At natural completion and again on a real skip key, record the movie node, registered stop-event ID, receiving script, active scene, and requested scene name immediately before and after `StopAndClear`. Check whether the stop event is delivered, lost, or delivered twice. The direct-play helper does not itself register a stop event.

The Linux fallback currently assigns the gameplay scene path when playback ends. Once the intended front-end handler is identified, route completion and skip through the verified handoff. Preserve any legitimate scene request made by a script. Verify that the movie and its music stop, the menu controller survives, and releasing the skip key does not also confirm the first menu item.

## 3. Follow the menu controller to its first missing operation

Start at `TOD1/scripts/IntroMain.h`. Trace method `0x161`, `State_727210`, the result of `MenuBuilder`, and the saved continuation `Proc_725920`. Record the node, stack depth, state, wait condition, and next handler before and after the continuation. Do this both before playback and after completion. The observed calls to the stub happened during setup, so their presence alone does not identify the movie-finished handler.

Compare the first missing operation with the reference checkout and the unpacked executable using the repository's REA workflow. Record its evidence ID in the port notes. Implement the smallest verified handler or event delivery needed to reach the next state. Repeat until the trace shows language confirmation leading to the title-menu state, or identifies a different authored route. Avoid making Return open a guessed scene or using a timer to bypass an unfinished state.

## 4. Diagnose the visible menu and its input

With the controller active, trace one language row from its TextBox and Sprite nodes through visibility, parent transform, screen coordinates, texture coordinates, and render layer. Compare it with a correctly oriented element on the same screen. Check the movie overlay and the frame immediately after it is removed. Correct the first stage that inverts or overlaps the row. Verify the movie still displays upright.

Give the game window focus. Trace one Down press from the SDL event through the keyboard edge, the bound `ControlSetup` action, `IntroInputCtrl`, the selected index, and the highlight draw. A changed index with a stationary highlight points to the UI update or render path. An unchanged index calls for checking the binding and script dispatch. Repeat with Return, observing the selected language and the next active menu state.

## 5. Accept the fix on the normal entry point

| Test | Required observation |
| --- | --- |
| Let the intro finish with all diagnostic overrides unset | Movie and intro audio end once. The expected front-end screen appears and remains visible. |
| Skip during playback with a supported key | The same front-end state appears. One skip produces one transition. |
| Exercise the language prompt when applicable | Labels are upright and legible. Up and Down move the highlight. Confirming the selection reaches the title menu. |
| Exercise the title menu | Move between two options, open one, and return. Record screenshots and the corresponding state changes. The gameplay scene opens only when the selected action calls for it. |
| Run regressions | Clean-configure and build, run the platform smoke and the script self-test with the game directory supplied, then repeat both movie paths. Check CI after pushing. |

Record the commit, commands, scene names, inputs, and observed results in the port notes. Update the dashboard and port plan after runtime verification. The earlier collision fix and build checks are documented in [PORT_NOTES.md, sections 177–190 and 201](PORT_NOTES.md). The build and milestone criteria are in [LINUX_PORT_STEPS.md](LINUX_PORT_STEPS.md).

## Retail PC flow correction (user-provided, 2026-12-08)

The retail Windows build does not present a language selector or a main menu
after the intro. The movie order is `sci_vignette`, `deadline_vignette`,
`intro_vignette`, then the first-mission video, after which it enters the first
jungle mission (`mm092_escapejungle`). The title-menu completion test in the
introduction therefore does not apply to this build; the equivalent test is
reaching the first jungle mission.
