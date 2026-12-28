// Pure C real-time 24 kHz 16-bit mono polyphonic DSP synthesizer.
// Zero external WAV assets, zero DC offset, exact 0 output when idle.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SYNTH_SAMPLE_RATE_HZ  24000u
#define SYNTH_MAX_VOICES      8u

typedef enum {
    SFX_NONE = 0,
    SFX_RATCHET_TICK,  // Mechanical pawl tick synced with reel crossings (param = speed [0..1])
    SFX_LOCK_NORMAL,   // Bright bell chime (1-6)
    SFX_LOCK_HIGH,     // Rising cyber fifth chime (7-11)
    SFX_LOCK_JACKPOT,  // Sparkling triad arpeggio (12 / max)
    SFX_LOCK_ZERO,     // Playful downward pitch-bend boop (0)
    SFX_UI_CLICK,      // Subtle selection / volume confirmation tick
    SFX_HUB_ENTER,     // Rising dual cyber blip (C6 -> G6)
    SFX_HUB_EXIT,      // Descending dual cyber blip (G6 -> C6)
    SFX_DIAG_SCALE,    // 4-note acoustic check arpeggio (C5 -> E5 -> G5 -> C6)
    SFX_MODE_SWITCH,   // Mechanical cartridge detent click + bell pip
    SFX_VOL_STEP       // Pitch-scaled volume pip (speed < 0 => mute/boundary thump)
} sfx_id_t;

typedef struct {
    bool active;
    uint8_t kind;
    uint32_t age;
    uint32_t delay;
    uint32_t dur;
    uint32_t phase;
    uint32_t phase_inc;
    int32_t phase_inc_step;
    uint32_t env_q30;
    uint32_t env_mul_q31;
    uint32_t harm_q30;
    uint32_t harm_mul_q31;
    int32_t noise_amp_q15;
    uint32_t noise_state;
} synth_voice_t;

typedef struct {
    synth_voice_t voices[SYNTH_MAX_VOICES];
    int32_t volume_target_q15;
    int32_t volume_current_q15;
    uint32_t seed;
} synth_t;

void synth_init(synth_t *syn, uint8_t initial_volume_pct);
void synth_set_volume(synth_t *syn, uint8_t volume_pct);
void synth_trigger(synth_t *syn, sfx_id_t id, float speed_0_to_1);
bool synth_has_active_voices(const synth_t *syn);
void synth_render(synth_t *syn, int16_t *out, uint32_t frames);

#ifdef __cplusplus
}
#endif
