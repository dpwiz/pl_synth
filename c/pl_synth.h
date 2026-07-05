/*

Copyright (c) 2024, Dominic Szablewski - https://phoboslab.org
SPDX-License-Identifier: MIT

Based on Sonant, published under the Creative Commons Public License
(c) 2008-2009 Jake Taylor [ Ferris / Youth Uprising ] 


-- Synopsis

// Define `PL_SYNTH_IMPLEMENTATION` in *one* C/C++ file before including this
// library to create the implementation.

#define PL_SYNTH_IMPLEMENTATION
#include "pl_synth.h"

// Initialize the lookup table for the oscillators
void *synth_tab = malloc(PL_SYNTH_TAB_SIZE);
pl_synth_init(synth_tab);

// A sound is described by an instrument (synth), the row_len in samples and
// a note.
pl_synth_sound_t sound = {
	.synth = {7,0,0,0,192,0,7,0,0,0,192,0,0,200,2000,20000,192}, 
	.row_len = 5168, 
	.note = 135
};

// Determine the number of the samples for a sound effect and allocate the
// sample buffer for both (stereo) channels
int num_samples = pl_synth_sound_len(&sound);
uint16_t *sample_buffer = malloc(num_samples * 2 * sizeof(uint16_t));

// Generate the samples
pl_synth_sound(&sound, sample_buffer);

See below for a documentation of all functions exposed by this library.


*/

#ifndef PL_SYNTH_H
#define PL_SYNTH_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

// Compile-time defaults. Override any of these by defining them before
// including this header (in the same file that defines
// PL_SYNTH_IMPLEMENTATION). Note that env_attack/env_sustain/env_release and
// row_len are specified in samples, so their wall-clock duration follows
// PL_SYNTH_SAMPLERATE; note pitch is samplerate-compensated and stays put.

#ifndef PL_SYNTH_SAMPLERATE
	#define PL_SYNTH_SAMPLERATE 44100
#endif

// Must be a power of two
#ifndef PL_SYNTH_TAB_LEN
	#define PL_SYNTH_TAB_LEN 4096
#endif

#ifndef PL_SYNTH_NUM_SAMPLE_SLOTS
	#define PL_SYNTH_NUM_SAMPLE_SLOTS 32
#endif

// Default (and maximum) number of rows in a pattern; tracks may choose to
// play fewer rows per pattern, see pl_synth_track_t
#ifndef PL_SYNTH_PATTERN_ROWS
	#define PL_SYNTH_PATTERN_ROWS 32
#endif

// Define PL_SYNTH_DETERMINISTIC_NOISE to reseed the noise oscillator per
// note (from the cell and its position): every hit of the same note sounds
// identical, and a track renders the same solo as in the full song. By
// default the noise generator runs freely across notes and tracks, so each
// hit gets different grains but renders depend on the render order.

#define PL_SYNTH_TAB_SIZE (sizeof(float) * PL_SYNTH_TAB_LEN * 4)
#define PL_SYNTH_SAMPLE_FIXED_RATE 1
#define PL_SYNTH_SAMPLE_REVERSE 2

typedef struct {
	uint8_t osc0_oct;
	uint8_t osc0_det;
	uint8_t osc0_detune;
	uint8_t osc0_xenv;
	uint8_t osc0_vol;
	uint8_t osc0_waveform;

	uint8_t osc1_oct;
	uint8_t osc1_det;
	uint8_t osc1_detune;
	uint8_t osc1_xenv;
	uint8_t osc1_vol;
	uint8_t osc1_waveform;

	uint8_t noise_fader;

	uint32_t env_attack;
	uint32_t env_sustain;
	uint32_t env_release;
	uint32_t env_master;

	uint8_t fx_filter;
	uint32_t fx_freq;
	uint8_t fx_resonance;
	uint8_t fx_delay_time;
	uint8_t fx_delay_amt;
	uint8_t fx_pan_freq;
	uint8_t fx_pan_amt;

	uint8_t lfo_osc_freq;
	uint8_t lfo_fx_freq;
	uint8_t lfo_freq;
	uint8_t lfo_amt;
	uint8_t lfo_waveform;
} pl_synth_t;

typedef struct {
	pl_synth_t synth;
	uint32_t row_len;
	// a plain note number, or a full PL_SYNTH_CELL() to render the sound
	// with velocity, offset/glide and duration applied
	uint32_t note;
} pl_synth_sound_t;

// A pattern cell packs four byte-aligned fields. A plain note number is a
// valid cell: all extension fields at 0 select the default behavior.
//   bits  0- 7  note      0 = empty row
//   bits  8-15  velocity  scales the note volume, 0 = full volume
//   bits 16-23  offset    for sample oscillators: start position in 1/256ths
//                         of the sample length. For wavetable oscillators: a
//                         signed pitch-glide start in quarter-semitones - the
//                         note begins offset/4 semitones away and slides to
//                         its pitch across the attack (303-style portamento)
//   bits 24-31  duration  note gate length in rows, overriding the
//                         instrument's envelope sustain in both directions;
//                         0 = use the instrument envelope as-is
#define PL_SYNTH_CELL(NOTE, VELOCITY, OFFSET, DURATION) \
	((uint32_t)(NOTE) | ((uint32_t)(VELOCITY) << 8) | \
	 ((uint32_t)(OFFSET) << 16) | ((uint32_t)(DURATION) << 24))

typedef struct {
	uint32_t notes[PL_SYNTH_PATTERN_ROWS];
} pl_synth_pattern_t;

typedef struct {
	pl_synth_t synth;
	uint32_t sequence_len;
	uint8_t *sequence;
	pl_synth_pattern_t *patterns;

	// Number of rows played per pattern before advancing to the next sequence
	// position; 0 = PL_SYNTH_PATTERN_ROWS. Values above PL_SYNTH_PATTERN_ROWS
	// are clamped. Tracks with different pattern_rows advance through their
	// sequences at different rates, allowing polymetric arrangements.
	uint32_t pattern_rows;

	// Mixer stage, applied after the track is rendered: volume scales the
	// track (0 = full, like velocity), pan positions it (0 or 128 = center,
	// 1 = hard left, 255 = hard right). Instrument env_master stays the
	// patch's own gain; these are for balancing tracks against each other.
	uint8_t volume;
	uint8_t pan;
} pl_synth_track_t;

typedef struct {
	uint32_t row_len;
	uint8_t num_tracks;
	pl_synth_track_t *tracks;

	// Shuffle: notes on odd rows trigger late by swing/256ths of a row
	// (0 = straight; 85 ~= triplet swing at two rows per beat)
	uint8_t swing;
} pl_synth_song_t;

typedef struct {
	float *data;         // mono float frames in [-1,1], owned by the caller
	uint32_t len;        // number of frames
	uint32_t loop_start; // loop region [loop_start, loop_end), in frames
	uint32_t loop_end;   // loop active if loop_end > loop_start, else one-shot
	uint8_t root_note;   // note at which the sample plays at rate 1.0 (oct 8, det 0)
	uint8_t flags;       // PL_SYNTH_SAMPLE_FIXED_RATE: always rate 1.0 (drums)
} pl_synth_sample_t;

// Initialize the lookup table for all instruments. This needs to be done only
// once. The table will be written to the memory pointed to by tab_buffer, which
// must be PL_SYNTH_TAB_LEN elements long or PL_SYNTH_TAB_SIZE bytes in size.
void pl_synth_init(float *tab_buffer);

// Register sample data for slot idx (0 to PL_SYNTH_NUM_SAMPLE_SLOTS-1). An
// instrument plays this sample by setting osc0_waveform or osc1_waveform to
// 4 + idx. data points to len mono float frames in [-1,1] and must remain
// valid for as long as sounds are generated; pass NULL to clear the slot.
// root_note is the note at which the sample plays back unchanged (assuming
// instrument oct 8, det 0, detune 0). If loop_end > loop_start, the region
// [loop_start, loop_end) repeats for the remainder of the envelope; otherwise
// playback is one-shot and silent past the end. loop_end is clamped to len.
// With PL_SYNTH_SAMPLE_FIXED_RATE in flags, the sample always plays at its
// original rate regardless of note (e.g. for drums); root_note is then
// ignored. PL_SYNTH_SAMPLE_REVERSE plays the sample back-to-front (reversed
// cymbals, risers); loop points then apply in the reversed coordinates.
// For oscillators playing a sample, lfo_osc_freq and osc*_xenv have no
// effect.
void pl_synth_set_sample(int idx, float *data, uint32_t len, uint8_t root_note,
	uint32_t loop_start, uint32_t loop_end, uint8_t flags);

// Determine the number of samples needed for one channel of a particular sound
// effect.
int pl_synth_sound_len(pl_synth_sound_t *sound);

// Generate a stereo sound into the buffer pointed to by samples. The buffer 
// must be at least pl_synth_sound_len() * 2 elements long.
int pl_synth_sound(pl_synth_sound_t *sound, int16_t *samples);

// Determine the number of samples needed for one channel of a particular song.
int pl_synth_song_len(pl_synth_song_t *song);

// Generate a stereo song into the buffer pointed to by samples, with temporary
// storage provided to by temp_samples. The buffers samples and temp_samples 
// must each be at least pl_synth_song_len() * 2 elements long.
int pl_synth_song(pl_synth_song_t *song, int16_t *samples, int16_t *temp_samples);

#ifdef __cplusplus
}
#endif
#endif /* PL_SYNTH_H */



/* -----------------------------------------------------------------------------
	Implementation */

#ifdef PL_SYNTH_IMPLEMENTATION

#include <math.h> // powf, sinf, logf, ceilf, fmod

#define PL_SYNTH_TAB_MASK (PL_SYNTH_TAB_LEN-1)
#define PL_SYNTH_TAB(WAVEFORM, K) pl_synth_tab[WAVEFORM][((int)((K) * PL_SYNTH_TAB_LEN)) & PL_SYNTH_TAB_MASK]

static float *pl_synth_tab[4];
static pl_synth_sample_t pl_synth_samples[PL_SYNTH_NUM_SAMPLE_SLOTS];
static uint32_t pl_synth_rand = 0xd8f554a5;

void pl_synth_init(float *tab_buffer) {
	for (int i = 0; i < 4; i++) {
		pl_synth_tab[i] = tab_buffer + PL_SYNTH_TAB_LEN * i;
	}

	// sin
	for (int i = 0; i < PL_SYNTH_TAB_LEN; i++) { 
		pl_synth_tab[0][i] = sinf(i*(6.283184f/(float)PL_SYNTH_TAB_LEN));
	}
	// square
	for (int i = 0; i < PL_SYNTH_TAB_LEN; i++) {
		pl_synth_tab[1][i] = pl_synth_tab[0][i] < 0 ? -1 : 1;
	}
	// sawtooth
	for (int i = 0; i < PL_SYNTH_TAB_LEN; i++) {
		pl_synth_tab[2][i] = (float)i / PL_SYNTH_TAB_LEN - 0.5;
	}
	// triangle
	for (int i = 0; i < PL_SYNTH_TAB_LEN; i++) {
		pl_synth_tab[3][i] = i < PL_SYNTH_TAB_LEN/2 
			? (i/(PL_SYNTH_TAB_LEN/4.0)) - 1.0 
			: 3.0 - (i/(PL_SYNTH_TAB_LEN/4.0));
	} 
}

void pl_synth_set_sample(int idx, float *data, uint32_t len, uint8_t root_note,
	uint32_t loop_start, uint32_t loop_end, uint8_t flags
) {
	if (idx < 0 || idx >= PL_SYNTH_NUM_SAMPLE_SLOTS) { return; }
	if (loop_end > len) { loop_end = len; }
	if (loop_start >= loop_end) { loop_start = loop_end = 0; }
	pl_synth_samples[idx] = (pl_synth_sample_t){data, len, loop_start, loop_end, root_note, flags};
}

static inline float pl_synth_note_freq(int n, int oct, int semi, int detune) {
	// 0.00390625 is the reference phase increment per sample at 44100 hz;
	// scale it so the same note yields the same pitch at any samplerate
	return ((0.00390625 * 44100.0 / PL_SYNTH_SAMPLERATE) * powf(1.059463094, n - 128 + (oct - 8) * 12 + semi)) * (1.0f + 0.0008f * detune);
}

static inline float pl_synth_sample_read(pl_synth_sample_t *smp, double pos) {
	if (smp->flags & PL_SYNTH_SAMPLE_REVERSE) {
		// play back-to-front; loop points are interpreted in the reversed
		// coordinate space
		pos = (double)smp->len - 1.0 - pos;
		if (pos < 0) { return 0; }
	}
	uint32_t end = smp->loop_end > smp->loop_start ? smp->loop_end : smp->len;
	if (smp->loop_end > smp->loop_start && pos >= smp->loop_end) {
		pos = smp->loop_start + fmod(pos - smp->loop_start, (double)(smp->loop_end - smp->loop_start));
	}
	uint32_t i0 = (uint32_t)pos;
	if (i0 >= smp->len) { return 0; }
	uint32_t i1 = i0 + 1;
	if (i1 >= end) { i1 = smp->loop_end > smp->loop_start ? smp->loop_start : i0; }
	float v = smp->data[i0] + (smp->data[i1] - smp->data[i0]) * (float)(pos - i0);

	// crossfade the tail of the loop region with the material leading into
	// loop_start, so arbitrary loop points wrap without a click. Fades up to
	// 64 samples, limited by what exists before loop_start.
	if (smp->loop_end > smp->loop_start) {
		uint32_t span = smp->loop_end - smp->loop_start;
		uint32_t xf = span >> 2;
		if (xf > 64) { xf = 64; }
		if (xf > smp->loop_start) { xf = smp->loop_start; }
		if (xf && pos >= (double)(smp->loop_end - xf)) {
			float t = (float)((pos - (smp->loop_end - xf)) / xf);
			double ppos = pos - span;
			uint32_t p0 = (uint32_t)ppos;
			float pv = smp->data[p0] + (smp->data[p0 + 1] - smp->data[p0]) * (float)(ppos - p0);
			v += (pv - v) * t;
		}
	}
	return v;
}

static inline int pl_synth_clamp_s16(int v) {
	if ((unsigned int)(v + 32768) > 65535) {
		if (v < -32768) { return -32768; }
		if (v >  32767) { return  32767; }
	}
	return v;
}

static void pl_synth_gen(int16_t *samples, int write_pos, int row_len, uint32_t cell, pl_synth_t *s) {
	#ifdef PL_SYNTH_DETERMINISTIC_NOISE
		pl_synth_rand = 0xd8f554a5u ^ (cell * 2654435761u) ^ ((uint32_t)write_pos * 40503u);
		if (!pl_synth_rand) { pl_synth_rand = 0xd8f554a5u; }
	#endif
	int note = cell & 0xff;
	int velocity = (cell >> 8) & 0xff;
	int offset = (cell >> 16) & 0xff;
	int duration = (cell >> 24) & 0xff;

	float vel_amt = velocity ? velocity * (1.0f / 255.0f) : 1;
	uint32_t env_sustain = duration
		? ((uint32_t)duration * row_len > s->env_attack
			? duration * row_len - s->env_attack
			: 0)
		: s->env_sustain;

	float fx_pan_freq = powf(2, s->fx_pan_freq - 8) / row_len;
	float lfo_freq = powf(2, s->lfo_freq - 8) / row_len;
	
	// We need higher precision here, because the oscilator positions may be 
	// advanced by tiny values and error accumulates over time
	double osc0_pos = 0;
	double osc1_pos = 0;

	float fx_resonance = s->fx_resonance / 255.0f;
	float noise_vol = s->noise_fader * 4.6566129e-010f;
	float low = 0;
	float band = 0;
	float high = 0;

	float inv_attack = 1.0f / s->env_attack;
	// env_release = 1 would yield 0 * inf = NaN on the first release sample;
	// treat it as instantaneous instead
	float inv_release = s->env_release > 1 ? 1.0f / s->env_release : 1.0f;
	float lfo_amt = s->lfo_amt / 512.0f;
	float pan_amt = s->fx_pan_amt / 512.0f;

	float osc0_freq = pl_synth_note_freq(note, s->osc0_oct, s->osc0_det, s->osc0_detune);
	float osc1_freq = pl_synth_note_freq(note, s->osc1_oct, s->osc1_det, s->osc1_detune);

	int osc0_is_smp = s->osc0_waveform >= 4;
	int osc1_is_smp = s->osc1_waveform >= 4;
	pl_synth_sample_t *osc0_smp = osc0_is_smp && s->osc0_waveform - 4 < PL_SYNTH_NUM_SAMPLE_SLOTS
		? &pl_synth_samples[s->osc0_waveform - 4] : NULL;
	pl_synth_sample_t *osc1_smp = osc1_is_smp && s->osc1_waveform - 4 < PL_SYNTH_NUM_SAMPLE_SLOTS
		? &pl_synth_samples[s->osc1_waveform - 4] : NULL;
	if (osc0_smp && !osc0_smp->data) { osc0_smp = NULL; }
	if (osc1_smp && !osc1_smp->data) { osc1_smp = NULL; }
	double osc0_rate = osc0_smp ? ((osc0_smp->flags & PL_SYNTH_SAMPLE_FIXED_RATE)
		? 1.0 : osc0_freq / pl_synth_note_freq(osc0_smp->root_note, 8, 0, 0)) : 0;
	double osc1_rate = osc1_smp ? ((osc1_smp->flags & PL_SYNTH_SAMPLE_FIXED_RATE)
		? 1.0 : osc1_freq / pl_synth_note_freq(osc1_smp->root_note, 8, 0, 0)) : 0;
	double osc0_off = osc0_smp ? offset * (double)osc0_smp->len * (1.0 / 256.0) : 0;
	double osc1_off = osc1_smp ? offset * (double)osc1_smp->len * (1.0 / 256.0) : 0;

	// wavetable pitch glide: start offset/4 semitones away, slide to the note
	// across the attack. The loop below runs backwards in time, so the glide
	// factor multiplies up from 1 (post-attack) to its start value at j = 0.
	float glide = 1;
	float glide_step = 1;
	if (offset && s->env_attack && (!osc0_is_smp || !osc1_is_smp)) {
		float glide_start = powf(1.059463094f, (int8_t)offset * 0.25f);
		glide_step = powf(glide_start, 1.0f / (float)s->env_attack);
	}

	int num_samples = s->env_attack + env_sustain + s->env_release - 1;
	
	for (int j = num_samples; j >= 0; j--) {
		int k = j + write_pos;

		// LFO
		float lfor = PL_SYNTH_TAB(s->lfo_waveform, k * lfo_freq) * lfo_amt + 0.5f;

		float sample = 0;
		float filter_f = s->fx_freq;
		float temp_f;
		float envelope = 1;

		// Envelope
		if (j < s->env_attack) {
			envelope = (float)j * inv_attack;
			glide *= glide_step;
		}
		else if (j >= s->env_attack + env_sustain) {
			envelope -= (float)(j - s->env_attack - env_sustain) * inv_release;
		}

		// Oscillator 1
		if (osc0_is_smp) {
			if (osc0_smp) {
				sample += pl_synth_sample_read(osc0_smp, j * osc0_rate + osc0_off) * s->osc0_vol;
			}
		}
		else {
			temp_f = osc0_freq * glide;
			if (s->lfo_osc_freq) {
				temp_f *= lfor;
			}
			if (s->osc0_xenv) {
				temp_f *= envelope * envelope;
			}
			osc0_pos += temp_f;
			sample += PL_SYNTH_TAB(s->osc0_waveform, osc0_pos) * s->osc0_vol;
		}

		// Oscillator 2
		if (osc1_is_smp) {
			if (osc1_smp) {
				sample += pl_synth_sample_read(osc1_smp, j * osc1_rate + osc1_off) * s->osc1_vol;
			}
		}
		else {
			temp_f = osc1_freq * glide;
			if (s->osc1_xenv) {
				temp_f *= envelope * envelope;
			}
			osc1_pos += temp_f;
			sample += PL_SYNTH_TAB(s->osc1_waveform, osc1_pos) * s->osc1_vol;
		}

		// Noise oscillator
		if (noise_vol) {
			int32_t r = (int32_t)pl_synth_rand;
			sample += (float)r * noise_vol * envelope;
			pl_synth_rand ^= pl_synth_rand << 13;
			pl_synth_rand ^= pl_synth_rand >> 17;
			pl_synth_rand ^= pl_synth_rand << 5;
		}

		sample *= envelope * (1.0f / 255.0f);

		// State variable filter
		if (s->fx_filter) {
			if (s->lfo_fx_freq) {
				filter_f *= lfor;
			}

			filter_f = PL_SYNTH_TAB(0, filter_f * (0.5f / PL_SYNTH_SAMPLERATE)) * 1.5f;
			low += filter_f * band;
			high = fx_resonance * (sample - band) - low;
			band += filter_f * high;
			sample = (float[5]){sample, high, low, band, low + high}[s->fx_filter];
		}

		// Panning & master volume
		temp_f = PL_SYNTH_TAB(0, k * fx_pan_freq) * pan_amt + 0.5f;
		sample *= 78 * s->env_master * vel_amt;


		samples[k * 2 + 0] += sample * (1-temp_f);
		samples[k * 2 + 1] += sample * temp_f;
	}
}

static void pl_synth_apply_delay(int16_t *samples, int len, int shift, float amount) {
	int len_2 = len * 2;
	int shift_2 = shift * 2;
	for (int i = 0, j = shift_2; j < len_2; i += 2, j += 2) {
		samples[j + 0] += samples[i + 1] * amount;
		samples[j + 1] += samples[i + 0] * amount;
	}
}

static int pl_synth_instrument_len(pl_synth_t *synth, int row_len) {
	int delay_shift = (synth->fx_delay_time * row_len) / 2;
	// fx_delay_amt = 255 is unity feedback; clamp so the estimated decay
	// to -20 dB stays finite instead of dividing by log(1) = 0
	int delay_amt = synth->fx_delay_amt > 254 ? 254 : synth->fx_delay_amt;
	float delay_amount = delay_amt / 255.0;
	float delay_iter = ceilf(logf(0.1) / logf(delay_amount));
	return synth->env_attack + 
		synth->env_sustain + 
		synth->env_release + 
		delay_iter * delay_shift;
}

int pl_synth_sound_len(pl_synth_sound_t *sound) {
	int len = pl_synth_instrument_len(&sound->synth, sound->row_len);
	uint32_t duration = (sound->note >> 24) & 0xff;
	if (duration) {
		uint32_t sustain = duration * sound->row_len > sound->synth.env_attack
			? duration * sound->row_len - sound->synth.env_attack
			: 0;
		len += (int)sustain - (int)sound->synth.env_sustain;
	}
	return len;
}

int pl_synth_sound(pl_synth_sound_t *sound, int16_t *samples) {
	int len = pl_synth_sound_len(sound);
	pl_synth_gen(samples, 0, sound->row_len, sound->note, &sound->synth);

	if (sound->synth.fx_delay_amt) {
		int delay_shift = (sound->synth.fx_delay_time * sound->row_len) / 2;
		float delay_amount = sound->synth.fx_delay_amt / 256.0;
		pl_synth_apply_delay(samples, len, delay_shift, delay_amount);
	}

	return len;
}

static inline int pl_synth_track_rows(pl_synth_track_t *track) {
	return track->pattern_rows == 0 || track->pattern_rows > PL_SYNTH_PATTERN_ROWS
		? PL_SYNTH_PATTERN_ROWS
		: track->pattern_rows;
}

int pl_synth_song_len(pl_synth_song_t *song) {
	int num_samples = 0;
	for (int t = 0; t < song->num_tracks; t++) {
		pl_synth_track_t *track = &song->tracks[t];
		int rows = pl_synth_track_rows(track);

		// Per-cell durations may extend a note's sustain beyond the
		// instrument envelope; account for the longest one used
		uint32_t max_gate = 0;
		for (int si = 0; si < track->sequence_len; si++) {
			int pi = track->sequence[si];
			if (pi > 0) {
				for (int row = 0; row < rows; row++) {
					uint32_t gate = (track->patterns[pi-1].notes[row] >> 24) * song->row_len;
					if (gate > max_gate) {
						max_gate = gate;
					}
				}
			}
		}
		uint32_t max_sustain = max_gate > track->synth.env_attack
			? max_gate - track->synth.env_attack
			: 0;
		int sustain_ext = max_sustain > track->synth.env_sustain
			? max_sustain - track->synth.env_sustain
			: 0;

		int track_samples = track->sequence_len * song->row_len * rows +
			pl_synth_instrument_len(&track->synth, song->row_len) + sustain_ext +
			((song->swing * song->row_len) >> 8);

		if (track_samples > num_samples) {
			num_samples = track_samples;
		}
	}

	return num_samples;
}

int pl_synth_song(pl_synth_song_t *song, int16_t *samples, int16_t *temp_samples) {
	int len = pl_synth_song_len(song);
	int len_2 = len * 2;
	memset(samples, 0, sizeof(int16_t) * len_2);

	for (int t = 0; t < song->num_tracks; t++) {
		pl_synth_track_t *track = &song->tracks[t];
		int rows = pl_synth_track_rows(track);
		memset(temp_samples, 0, sizeof(int16_t) * len_2);

		int swing_shift = (song->swing * song->row_len) >> 8;
		for (int si = 0; si < track->sequence_len; si++) {
			int write_pos = song->row_len * si * rows;
			int pi = track->sequence[si];
			if (pi > 0) {
				uint32_t *pattern = track->patterns[pi-1].notes;
				for (int row = 0; row < rows; row++) {
					uint32_t cell = pattern[row];
					if (cell & 0xff) {
						int late = ((si * rows + row) & 1) ? swing_shift : 0;
						pl_synth_gen(temp_samples, write_pos + late, song->row_len, cell, &track->synth);
					}
					write_pos += song->row_len;
				}
			}
		}
		
		if (track->synth.fx_delay_amt) {
			int delay_shift = (track->synth.fx_delay_time * song->row_len) / 2;
			float delay_amount = track->synth.fx_delay_amt / 255.0;
			pl_synth_apply_delay(temp_samples, len, delay_shift, delay_amount);
		}

		int vol = track->volume ? track->volume : 255;
		int pan = track->pan ? track->pan : 128;
		int gain_l = ((pan <= 128 ? 256 : (256 - pan) * 2) * vol) / 255;
		int gain_r = ((pan >= 128 ? 256 : pan * 2) * vol) / 255;
		for (int i = 0; i < len_2; i += 2) {
			samples[i]     = pl_synth_clamp_s16(samples[i]     + ((temp_samples[i]     * gain_l) >> 8));
			samples[i + 1] = pl_synth_clamp_s16(samples[i + 1] + ((temp_samples[i + 1] * gain_r) >> 8));
		}
	}
	return len;
}


#endif /* PL_SYNTH_IMPLEMENTATION */
