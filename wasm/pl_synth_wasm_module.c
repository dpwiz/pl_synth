/*

Copyright (c) 2024, Dominic Szablewski - https://phoboslab.org
SPDX-License-Identifier: MIT

Based on Sonant, published under the Creative Commons Public License
(c) 2008-2009 Jake Taylor [ Ferris / Youth Uprising ] 

*/

#include <stdint.h>

#define PL_SYNTH_SAMPLERATE 44100
#define PL_SYNTH_NUM_SAMPLE_SLOTS 32
#define PL_SYNTH_SAMPLE_FIXED_RATE 1
#define PL_SYNTH_SAMPLE_REVERSE 2
#define PL_SYNTH_TAB_LEN 4096
#define PL_SYNTH_TAB_MASK (PL_SYNTH_TAB_LEN-1)
#define PL_SYNTH_TAB(WAVEFORM, K) tab[WAVEFORM][((int)((K) * PL_SYNTH_TAB_LEN)) & PL_SYNTH_TAB_MASK]

static uint32_t rand_state = 0xd8f554a5;
static int det_noise = 0;
static float tab[4][PL_SYNTH_TAB_LEN];

typedef struct {
	float *data;
	uint32_t len;
	uint32_t loop_start;
	uint32_t loop_end;
	uint8_t root_note;
	uint8_t flags;
} sample_t;

static sample_t samples[PL_SYNTH_NUM_SAMPLE_SLOTS];

extern float __attribute__((import_module("env"), import_name("sin")))
js_sinf(float v);

extern float __attribute__((import_module("env"), import_name("pow")))
js_powf(float base, float exp);

static inline float note_freq(int n, int oct, int semi, int detune) {
	// 0.00390625 is the phase increment per sample at 44100 hz; scale so the
	// same note yields the same pitch at any samplerate
	return ((0.00390625 * 44100.0 / PL_SYNTH_SAMPLERATE) * js_powf(1.059463094, n - 128 + (oct - 8) * 12 + semi)) * (1.0f + 0.0008f * detune);
}

void set_sample(int idx, float *data, uint32_t len, uint8_t root_note,
	uint32_t loop_start, uint32_t loop_end, uint8_t flags
) {
	if (idx < 0 || idx >= PL_SYNTH_NUM_SAMPLE_SLOTS) { return; }
	if (loop_end > len) { loop_end = len; }
	if (loop_start >= loop_end) { loop_start = loop_end = 0; }
	samples[idx] = (sample_t){data, len, loop_start, loop_end, root_note, flags};
}

static inline float sample_read(sample_t *smp, double pos) {
	if (smp->flags & PL_SYNTH_SAMPLE_REVERSE) {
		// play back-to-front; loop points are interpreted in the reversed
		// coordinate space
		pos = (double)smp->len - 1.0 - pos;
		if (pos < 0) { return 0; }
	}
	uint32_t end = smp->loop_end > smp->loop_start ? smp->loop_end : smp->len;
	if (smp->loop_end > smp->loop_start && pos >= smp->loop_end) {
		double span = (double)(smp->loop_end - smp->loop_start);
		double rel = pos - smp->loop_start;
		pos = smp->loop_start + (rel - span * (double)(uint64_t)(rel / span));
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

// Reseed the noise oscillator per note (from the cell and its position) so
// every render of the same note is identical; see c/pl_synth.h
// PL_SYNTH_DETERMINISTIC_NOISE
void set_det_noise(int on) {
	det_noise = on;
}

void init() {
	for (int i = 0; i < PL_SYNTH_TAB_LEN; i++) { 
		tab[0][i] = js_sinf(i*(float)(6.283184/PL_SYNTH_TAB_LEN));
		tab[1][i] = tab[0][i] < 0 ? -1 : 1;
		tab[2][i] = (float)i / PL_SYNTH_TAB_LEN - 0.5;
		tab[3][i] = i < PL_SYNTH_TAB_LEN/2 
			? (i/(PL_SYNTH_TAB_LEN/4.0)) - 1.0 
			: 3.0 - (i/(PL_SYNTH_TAB_LEN/4.0));
	} 
}

void gen(
	float *samples_l,
	float *samples_r,
	int write_pos,

	int row_len,
	uint32_t cell,

	uint8_t osc0_oct,
	uint8_t osc0_det,
	uint8_t osc0_detune,
	uint8_t osc0_xenv,
	uint8_t osc0_vol,
	uint8_t osc0_waveform,

	uint8_t osc1_oct,
	uint8_t osc1_det,
	uint8_t osc1_detune,
	uint8_t osc1_xenv,
	uint8_t osc1_vol,
	uint8_t osc1_waveform,

	uint8_t noise_fader,

	uint32_t env_attack,
	uint32_t env_sustain,
	uint32_t env_release,
	uint32_t env_master,

	uint8_t fx_filter,
	uint32_t fx_freq,
	uint8_t fx_resonance_p,
	uint8_t fx_delay_time,
	uint8_t fx_delay_amt,
	uint8_t fx_pan_freq_p,
	uint8_t fx_pan_amt_p,

	uint8_t lfo_osc0_freq,
	uint8_t lfo_fx_freq,
	uint8_t lfo_freq_p,
	uint8_t lfo_amt_p,
	uint8_t lfo_waveform
) {
	if (det_noise) {
		rand_state = 0xd8f554a5u ^ (cell * 2654435761u) ^ ((uint32_t)write_pos * 40503u);
		if (!rand_state) { rand_state = 0xd8f554a5u; }
	}

	// A pattern cell packs note | velocity << 8 | offset << 16 | duration << 24;
	// a plain note number is a valid cell (see c/pl_synth.h)
	int note = cell & 0xff;
	int velocity = (cell >> 8) & 0xff;
	int offset = (cell >> 16) & 0xff;
	int duration = (cell >> 24) & 0xff;

	float vel_amt = velocity ? velocity * (1.0f / 255.0f) : 1;
	if (duration) {
		env_sustain = (uint32_t)duration * row_len > env_attack
			? duration * row_len - env_attack
			: 0;
	}

	float fx_pan_freq = js_powf(2, fx_pan_freq_p - 8) / row_len;
	float lfo_freq = js_powf(2, lfo_freq_p - 8) / row_len;
	
	// We need higher precision here, because the oscilator positions may be 
	// advanced by tiny values and error accumulates over time
	double osc0_pos = 0;
	double osc1_pos = 0;

	float fx_resonance = fx_resonance_p / 255.0f;
	float noise_vol = noise_fader * 4.6566129e-010f;
	float low = 0;
	float band = 0;
	float high = 0;

	float inv_attack = 1.0f / env_attack;
	// env_release = 1 would yield 0 * inf = NaN on the first release sample;
	// treat it as instantaneous instead
	float inv_release = env_release > 1 ? 1.0f / env_release : 1.0f;
	float lfo_amt = lfo_amt_p / 512.0f;
	float pan_amt = fx_pan_amt_p / 512.0f;

	float osc0_freq = note_freq(note, osc0_oct, osc0_det, osc0_detune);
	float osc1_freq = note_freq(note, osc1_oct, osc1_det, osc1_detune);

	int osc0_is_smp = osc0_waveform >= 4;
	int osc1_is_smp = osc1_waveform >= 4;
	sample_t *osc0_smp = osc0_is_smp && osc0_waveform - 4 < PL_SYNTH_NUM_SAMPLE_SLOTS
		? &samples[osc0_waveform - 4] : 0;
	sample_t *osc1_smp = osc1_is_smp && osc1_waveform - 4 < PL_SYNTH_NUM_SAMPLE_SLOTS
		? &samples[osc1_waveform - 4] : 0;
	if (osc0_smp && !osc0_smp->data) { osc0_smp = 0; }
	if (osc1_smp && !osc1_smp->data) { osc1_smp = 0; }
	double osc0_rate = osc0_smp ? ((osc0_smp->flags & PL_SYNTH_SAMPLE_FIXED_RATE)
		? 1.0 : osc0_freq / note_freq(osc0_smp->root_note, 8, 0, 0)) : 0;
	double osc1_rate = osc1_smp ? ((osc1_smp->flags & PL_SYNTH_SAMPLE_FIXED_RATE)
		? 1.0 : osc1_freq / note_freq(osc1_smp->root_note, 8, 0, 0)) : 0;
	double osc0_off = osc0_smp ? offset * (double)osc0_smp->len * (1.0 / 256.0) : 0;
	double osc1_off = osc1_smp ? offset * (double)osc1_smp->len * (1.0 / 256.0) : 0;

	// wavetable pitch glide: start offset/4 semitones away, slide to the note
	// across the attack. The loop below runs backwards in time, so the glide
	// factor multiplies up from 1 (post-attack) to its start value at j = 0.
	float glide = 1;
	float glide_step = 1;
	if (offset && env_attack && (!osc0_is_smp || !osc1_is_smp)) {
		float glide_start = js_powf(1.059463094f, (int8_t)offset * 0.25f);
		glide_step = js_powf(glide_start, 1.0f / (float)env_attack);
	}

	int num_samples = env_attack + env_sustain + env_release - 1;
	
	for (int j = num_samples; j >= 0; j--) {
		int k = j + write_pos;

		// LFO
		float lfor = PL_SYNTH_TAB(lfo_waveform, k * lfo_freq) * lfo_amt + 0.5f;

		float sample = 0;
		float filter_f = fx_freq;
		float temp_f;
		float envelope = 1;

		// Envelope
		if (j < env_attack) {
			envelope = (float)j * inv_attack;
			glide *= glide_step;
		}
		else if (j >= env_attack + env_sustain) {
			envelope -= (float)(j - env_attack - env_sustain) * inv_release;
		}

		// Oscillator 1
		if (osc0_is_smp) {
			if (osc0_smp) {
				sample += sample_read(osc0_smp, j * osc0_rate + osc0_off) * osc0_vol;
			}
		}
		else {
			temp_f = osc0_freq * glide;
			if (lfo_osc0_freq) {
				temp_f *= lfor;
			}
			if (osc0_xenv) {
				temp_f *= envelope * envelope;
			}
			osc0_pos += temp_f;
			sample += PL_SYNTH_TAB(osc0_waveform, osc0_pos) * osc0_vol;
		}

		// Oscillator 2
		if (osc1_is_smp) {
			if (osc1_smp) {
				sample += sample_read(osc1_smp, j * osc1_rate + osc1_off) * osc1_vol;
			}
		}
		else {
			temp_f = osc1_freq * glide;
			if (osc1_xenv) {
				temp_f *= envelope * envelope;
			}
			osc1_pos += temp_f;
			sample += PL_SYNTH_TAB(osc1_waveform, osc1_pos) * osc1_vol;
		}

		// Noise oscillator
		if (noise_vol) {
			int32_t r = (int32_t)rand_state;
			sample += (float)r * noise_vol * envelope;
			rand_state ^= rand_state << 13;
			rand_state ^= rand_state >> 17;
			rand_state ^= rand_state << 5;
		}

		sample *= envelope * (1.0f / 255.0f);

		// State variable filter
		if (fx_filter) {
			if (lfo_fx_freq) {
				filter_f *= lfor;
			}

			filter_f = PL_SYNTH_TAB(0, filter_f * (0.5f / PL_SYNTH_SAMPLERATE)) * 1.5f;
			low += filter_f * band;
			high = fx_resonance * (sample - band) - low;
			band += filter_f * high;
			sample = (float[5]){sample, high, low, band, low + high}[fx_filter];
		}

		// Panning & master volume
		temp_f = PL_SYNTH_TAB(0, k * fx_pan_freq) * pan_amt + 0.5f;
		sample *= 0.00238f * env_master * vel_amt;

		samples_l[k] += (sample * (1-temp_f));
		samples_r[k] += (sample * temp_f);
	}
}

void clear(float *samples, int len) {
	for (int i = 0; i < len; i++) {
		samples[i] = 0;
	}
}

void delay(float *samples_l, float *samples_r, int len, int shift, float amount) {
	for (int i = 0, j = shift; j < len; i ++, j ++) {
		samples_l[j] += samples_r[i] * amount;
		samples_r[j] += samples_l[i] * amount;
	}
}