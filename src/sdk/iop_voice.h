/* ==========================================================================
 *  iop_voice.h  (SPU2 voice engine — PC-port implementation)
 *
 *  The synthesiser half of the SPU2 model.  iop_libsd.cpp owns the registers
 *  and the 2 MB of SPU RAM; this owns the 48 voices that actually read that
 *  RAM, decode its ADPCM, run the ADSR envelope, mix them into one stereo
 *  stream and put it on an audio device.  iop_reverb.cpp is the wet half of
 *  that mix.
 *
 *  The split follows the hardware: everything here is driven *from* register
 *  writes (iop_libsd.cpp calls in on key-on, key-off and parameter changes)
 *  and reports back *through* two callbacks -- RosePan_SdVoiceReachedAddress()
 *  for SD_A_IRQA and RosePan_SdSetVoiceEnd() for SD_S_ENDX -- so the ROM's own
 *  polling loops observe real playback rather than the placeholders that stood
 *  in before there was any audio.
 *
 *  Started from MikuPan's src/iop/se/voice.cpp, and has since diverged in four
 *  ways worth knowing:
 *
 *    - Addresses are BYTES here, not half-word indices.  MikuPan's spuRam is
 *      s16[], so its nax/lsa/irqa count half-words; RosePan's sd_ram is u_char[]
 *      and every address the game hands us (0x5050, 0x26ad0, ...) is a byte
 *      offset.  An ADPCM block is 16 bytes / 28 samples.
 *    - There is a real mixer.  MikuPan gives every voice its own SDL audio
 *      stream and lets SDL sum them, resampling inside SDL; that cannot carry
 *      an effect send, because a shared bus needs its contributors aligned in
 *      output time and SDL will not say where a voice's samples landed.  So the
 *      resampler is ours and every voice is summed here.  See iop_voice.cpp.
 *    - No fixed stereo voice pairing.  MikuPan hard-codes voices 0/1 and 46/47
 *      as its music pair; Fatal Frame's iop_stream.c allocates its channels
 *      dynamically.  With one mixer the pairing no longer has to align them at
 *      all -- it only ties their lifetimes together.
 *    - Voice ownership stays in the ROM (iop_snd.c's own tables).  There is no
 *      GetFreeVoice() equivalent here.
 * ======================================================================== */

#ifndef _SDK_IOP_VOICE_H
#define _SDK_IOP_VOICE_H

#include "scetypes.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IOP_VOICE_CORES     2
#define IOP_VOICE_PER_CORE  24
#define IOP_VOICE_NUM       (IOP_VOICE_CORES * IOP_VOICE_PER_CORE)

/* Brings up the audio device, the per-voice streams and the decode thread.
 * Idempotent, and safe to call when there is no audio device at all -- every
 * entry point below degrades to a no-op rather than failing, so a machine with
 * no sound card still runs the game. */
void RosePan_VoiceInit(void);
void RosePan_VoiceShutdown(void);

/* Holds the whole sound output, or lets it go again (the PS5 pauses it while
 * the home screen has the controller). */
void RosePan_VoiceSetPaused(int paused);

/* Key on / off, one bit per voice, exactly as SD_S_KON / SD_S_KOFF carry it. */
void RosePan_VoiceKeyOn(int core, u_int mask);
void RosePan_VoiceKeyOff(int core, u_int mask);

/* Register mirrors.  `reg` is the SD_VP_* index (SD_VP_VOLL >> 8 == 0). */
void RosePan_VoiceSetStartAddr(int core, int voice, u_int adrs);
void RosePan_VoiceSetLoopAddr(int core, int voice, u_int adrs);
void RosePan_VoiceSetParam(int core, int voice, int reg, u_short value);
void RosePan_VoiceSetMasterVolume(int core, u_short voll, u_short volr);

/* SD_S_VMIXL / VMIXR / VMIXEL / VMIXER for one core: which voices reach the
 * output, and which are additionally sent to that core's reverb. */
void RosePan_VoiceSetMixMasks(int core, u_int dry_l, u_int dry_r,
                             u_int wet_l, u_int wet_r);

/* Two voices that are channels of one multi-channel stream.  The mixer keeps
 * them sample-aligned on its own; what this still buys is a shared lifetime, so
 * one channel cannot outlive the other and pin SD_VA_NAX.  Retired at the next
 * key-on. */
void RosePan_VoiceSetStereoPair(int core0, int voice0, int core1, int voice1);

/* Real play position, in bytes.  0 when the voice is not sounding, which is
 * what a stopped SPU2 voice reports. */
u_int RosePan_VoiceGetNowAddr(int core, int voice);
int   RosePan_VoiceIsPlaying(int core, int voice);

/* SD_VP_ENVX: the envelope's current level, 0..0x7fff; 0 once the voice has
 * ended or its release has run out, as on the SPU2. */
u_short RosePan_VoiceGetEnvx(int core, int voice);

/* ---- the player's volume ----------------------------------------------
 *
 * RosePan's own setting ([audio] in rosepan.ini), on top of everything the
 * game asks for: a master gain on the finished mix, and a gain per group.
 * RXSNDDRV tags each voice with its group as it takes it -- BGM notes and
 * ADPCM streams (music, but also speech and ambience: the game streams all
 * three) are MUSIC, SE notes are EFFECTS -- and the auto-DMA input, which
 * carries movie and PCM audio, counts as MUSIC.  Gains are linear amplitude,
 * 0..1; a change is heard within the mixer's ~42 ms lead. */
enum
{
    ROSEPAN_VOICE_GROUP_MUSIC   = 0,
    ROSEPAN_VOICE_GROUP_EFFECTS = 1,
    ROSEPAN_VOICE_GROUPS
};

void RosePan_VoiceSetGroup(int core, int voice, int group);
void RosePan_VoiceSetUserVolume(float master, float music, float effects);

/* ---- auto-DMA ("external input") --------------------------------------
 *
 * The other way sound reaches a core.  A voice reads ADPCM out of SPU RAM; the
 * auto-DMA streams 16-bit PCM straight from IOP memory into the core's external
 * input mixer, looping over a ring the writer keeps ahead of it.  The movie
 * player is the only user: audiodec.c fills the ring and sceSdBlockTrans()
 * arms it.
 *
 * `ring` is host memory (the IOP arena), `size` its length, `start_off` where
 * to begin.  Stereo is carried as alternating 512-byte blocks, left first --
 * that is the SPU2's own transfer granularity, and it is what the stream's
 * SShd header reports as interSize.
 *
 * GetOffset() answers where playback actually *is*, not where it has been
 * pushed to: audiodec.c subtracts it from its write cursor to decide how far
 * ahead it may fill, so reporting the write position would let it run away. */
void  RosePan_VoiceAutoDmaStart(int core, void *ring, u_int size, u_int start_off);
void  RosePan_VoiceAutoDmaStop(int core);
u_int RosePan_VoiceAutoDmaGetOffset(int core);
void  RosePan_VoiceAutoDmaSetVolume(int core, u_short voll, u_short volr);

#ifdef __cplusplus
}
#endif

#endif /* _SDK_IOP_VOICE_H */
