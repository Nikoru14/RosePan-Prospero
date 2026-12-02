#ifndef ROSEPAN_PS5_H
#define ROSEPAN_PS5_H

/*
 * The PlayStation 5 build's own support (src/rosepan/rosepan_ps5.cpp), ported
 * from MikuPan's: where the title keeps its files, the console's
 * notifications, the crash report, leaving the title, and the pause while the
 * home screen has the controller.  Everything here exists only when building
 * for the console (cmake/ps5.cmake).
 */

#ifdef __PROSPERO__

#ifdef __cplusplus
extern "C" {
#endif

/* The writable folder for rosepan.ini, the memory card, the log and the crash
 * report, with a trailing separator: /data/RosePan/ when the title can write
 * there, like other homebrew, otherwise the title's own /download0/RosePan/.
 * It is also where the game's own files are looked for first.  Never NULL. */
const char *RosePan_Ps5UserDir(void);

/* The title's read-only folder (eboot.bin and resources/): "/app0/". */
const char *RosePan_Ps5AppDir(void);

/* Whether a file or folder exists, found by opening it (fopen, then opendir):
 * a title has no working directory, and its stat is not relied on. */
int RosePan_Ps5PathExists(const char *path);

/* Whether `path` is a file that opens (and not a folder). */
int RosePan_Ps5IsFile(const char *path);

/* `path` with each part spelt as its folder spells it, ignoring case: the
 * console's /data is case-sensitive, and a disc's files are often copied in
 * lower case (data/cmntex).  A part that matches nothing keeps its own spelling.  Writes
 * the result to `out`; returns 1 if the path (so spelt) exists. */
int RosePan_Ps5ResolveCase(const char *path, char *out, unsigned long out_size);

/* Shows a system notification (the pop-up in the corner of the screen) and
 * writes the same text to the log. */
void RosePan_Ps5Notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Leaves the title: a title that calls exit() gets SIGSYS and a crash
 * dialog, so the shell is asked to close it instead.  Never returns. */
[[noreturn]] void RosePan_Ps5Exit(int status);

/* Whether the game should stay paused this frame: true while the console's
 * home screen or a system menu has the controller.  Pauses the sound on the
 * way in and resumes it on the way out; sleeps a little while paused. */
int RosePan_Ps5ShouldPause(void);

/* Once a game frame, from WaitVBlank: counts the frame, and holds the game
 * while the home screen has the controller. */
void RosePan_Ps5FrameTick(void);

/* From main, once the log is open: a thread that writes the log out once a
 * second, with the console layer's own reports and, while anything looks
 * wrong, how the controllers and the game's frames are doing. */
void RosePan_Ps5StartWatch(void);

/* Logs which CPU the calling thread is on and the CPUs it may run on. */
void RosePan_Ps5ThreadReport(const char *name);

/* Walks through what SDL_GPU's Vulkan backend needs from RADV and logs each
 * answer, to say why SDL_GPU refused Vulkan. */
void RosePan_Ps5VulkanReport(void);

/* Speaker test (diagnostic): beeps the slots of an 8-channel AudioOut port
 * in the given AudioOut format (2 or 6), slot N with N+1 beeps: every slot in
 * turn when slot is -1, else that slot over and over, until stopped.  A start
 * while one is playing replaces it.  Status returns whether it is running,
 * with the format, the slot playing (-1 before the first), the slot it is
 * held on (-1 for every slot) and sceAudioOutOpen's result. */
void RosePan_Ps5SpeakerTestStart(int format, int slot);
void RosePan_Ps5SpeakerTestStop(void);
int RosePan_Ps5SpeakerTestStatus(int *format, int *slot, int *solo, int *open_result);

#ifdef __cplusplus
}
#endif

#endif /* __PROSPERO__ */

#endif /* ROSEPAN_PS5_H */
