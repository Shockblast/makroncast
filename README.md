# Makroncast

**Makroncast** is a fork of **Yamagi Quake II** tailored for the **Sega Dreamcast**.
The goal of this project is to bring the stability, bug fixes, and improvements of Yamagi Quake II to the Dreamcast platform while adapting the codebase for the console's specific constraints.

## Credits & Acknowledgments

This project stands on the shoulders of giants. We gratefully acknowledge the hard work and dedication of the following projects and teams, whose efforts have made Makroncast possible:

*   **id Software**: Creators of Quake II.
*   **Yamagi Quake II**: [Website](https://www.yamagi.org/quake2/) | [GitHub](https://github.com/yquake2/yquake2)
*   **KallistiOS**: The Independent Dreamcast Development Environment used as the SDK for this project. [Website](https://gamedev.allusion.net/softprj/kos/) | [GitHub](https://github.com/KallistiOS/KallistiOS)
*   **Flycast**: A multi-platform Sega Dreamcast emulator used for testing and debugging. [GitHub](https://github.com/flyinghead/flycast)

## About Yamagi Quake II

Yamagi Quake II is an enhanced client for id Software's Quake II with a focus on offline and coop gameplay. It features many bug fixes, reliable support for high framerates, and a 64-bit clean codebase. Makroncast adapts this robust foundation for the Dreamcast hardware.

## Development Strategy: The 4 Tiers of Adaptation

To maintain synchronization with Yamagi Quake II while optimizing for Dreamcast hardware, we follow a tiered approach to modifications. **Crucially, the `yquake2/` directory should remain unmodified.**

### Tier 1: Global Overrides (C-Flags)
Used for redefining constants (RAM savings) or standard macros across the entire engine.
- **Mechanism:** `-include src/common/header/common.h` in `WRAP_CFLAGS`.
- **Use case:** Changing `MAX_EDICTS`, optimizing syscalls, or forcing SH-4 floating point math.

### Tier 2: Linker Wrappers (`--wrap`)
Used for replacing specific global functions without replacing the whole file.
- **Mechanism:** Implement `__wrap_function_name` in a dedicated `.c` file and add `-Wl,--wrap=...` to `WRAP_LDFLAGS`.
- **Use case:** Isolated logic like `SV_PrepWorldFrame` or `Key_SetBinding`.

### Tier 3: Proxy Includes (Virtual Forking)
Used for files with complex internal logic and many `static` functions that need partial overrides.
- **Mechanism:** Create a file in `src/` that `#defines` original function names, `#includes` the Yamagi `.c` file, and then `#undefs` and implements the new logic.
- **Use case:** `cl_screen`, `cl_console`, or modules where we need to override internal behaviors while keeping the rest of Yamagi's logic.

### Tier 4: Full Module Replacement
The last resort when the original architecture is incompatible with Dreamcast.
- **Mechanism:** Completely replacing the Yamagi `.o` with a Makroncast `.o` in `objs.mk`.
- **Use case:** Renderer cores or heavily Dreamcast-specific modules like `cl_main.c`.

## License

This project is released under the **GPL version 2**, same as Yamagi Quake II.
See the [LICENSE](LICENSE) file for more information.
