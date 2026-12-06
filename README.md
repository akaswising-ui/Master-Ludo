# Master Ludo

Master Ludo is a native Android Ludo game with a split Rust/C++ implementation.

## Runtime architecture

- **Rust** (`src/lib.rs`): deterministic Ludo rules engine, state ownership, legal moves, captures, safe squares, six handling, exact-home completion, winner detection, and a small C ABI.
- **C++17** (`android/native/ludo_native.cpp`): Android NativeActivity lifecycle, input queue, touch handling, OpenGL ES 2 rendering, board drawing, menu, dice display, and token interaction.
- **No Java source or Java gameplay layer** is included. The APK is packaged and signed with Rust tooling.

## Build and test

```sh
cargo test --workspace
```

The GitHub Actions workflow cross-compiles Rust for ARM64 and ARMv7, compiles the C++ NativeActivity with the Android NDK, and packages/signs the APK with the Rust `rust-apk` crate.

## Gameplay

- 2, 3, or 4 local players (pass-and-play)
- Four tokens per player
- Classic 15×15 board matching the supplied reference layout: blue top-left, red top-right, green bottom-right, yellow bottom-left
- Four square home pads in each base, full-colour home lanes, a four-colour centre, and directional arrows
- Roll six to leave the yard
- Safe squares and captures
- Extra turns for six, captures, and reaching home
- Exact roll to finish
- Three consecutive sixes pass the turn
- Automatic move when only one token is legal
- Restart and return to menu
- Smooth token movement along the board path, animated dice rolls, and sliding/fading menu transitions
- EGL vertical-sync pacing so rendering follows the display refresh instead of adding a fixed 16 ms sleep after every frame

## Crash diagnostics

This replaces the previous Macroquad Activity path with Android NativeActivity and a C++ OpenGL ES frontend. A successful compile is not proof of device compatibility. Validate on physical ARM64 and ARMv7 devices and collect `adb logcat` if a device-specific native crash remains.