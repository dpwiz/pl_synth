// Demo tune for the "wide note" feature set. Exercises, in one short piece:
//
//   - full pattern cells: velocity accents, note durations (gating the
//     envelope in both directions), sample start offsets and pitch glides
//   - song-level swing (shuffled 16th ghost notes)
//   - per-track volume/pan mixing
//   - polymeter: the bass runs 24-row patterns against the 32-row bars
//   - sampler slots: a looped pluck (loop-boundary crossfade), a fixed-rate
//     noise drum, and a reversed fixed-rate riser
//   - deterministic per-note noise (compiled with
//     PL_SYNTH_DETERMINISTIC_NOISE; the kick's noise fader hits identically
//     every time)
//
// All sample data is generated procedurally - no external files needed.
// example_extras.html renders the identical tune with the wasm synth.
//
// Compile with:
//   clang example_extras.c -O3 -DPL_SYNTH_DETERMINISTIC_NOISE -lm -o example_extras

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <assert.h>
#include <string.h>

#define PL_SYNTH_IMPLEMENTATION
#include "pl_synth.h"


// WAV writer ------------------------------------------------------------------

void fwrite_u32_le(unsigned int v, FILE *fh) {
	uint8_t buf[sizeof(unsigned int)];
	buf[0] = 0xff & (v      );
	buf[1] = 0xff & (v >>  8);
	buf[2] = 0xff & (v >> 16);
	buf[3] = 0xff & (v >> 24);
	int wrote = fwrite(buf, sizeof(unsigned int), 1, fh);
	assert(wrote);
}

void fwrite_u16_le(unsigned short v, FILE *fh) {
	uint8_t buf[sizeof(unsigned short)];
	buf[0] = 0xff & (v      );
	buf[1] = 0xff & (v >>  8);
	int wrote = fwrite(buf, sizeof(unsigned short), 1, fh);
	assert(wrote);
}

int wav_write(const char *path, short *samples, int samples_len, short channels, int samplerate) {
	unsigned int data_size = samples_len * channels * sizeof(short);
	short bits_per_sample = 16;

	/* Lifted from https://www.jonolick.com/code.html - public domain
	Made endian agnostic using fwrite() */
	FILE *fh = fopen(path, "wb");
	assert(fh);
	fwrite("RIFF", 1, 4, fh);
	fwrite_u32_le(data_size + 44 - 8, fh);
	fwrite("WAVEfmt \x10\x00\x00\x00\x01\x00", 1, 14, fh);
	fwrite_u16_le(channels, fh);
	fwrite_u32_le(samplerate, fh);
	fwrite_u32_le(channels * samplerate * bits_per_sample/8, fh);
	fwrite_u16_le(channels * bits_per_sample/8, fh);
	fwrite_u16_le(bits_per_sample, fh);
	fwrite("data", 1, 4, fh);
	fwrite_u32_le(data_size, fh);
	fwrite((void*)samples, data_size, 1, fh);
	fclose(fh);
	return data_size  + 44 - 8;
}


// Song data -------------------------------------------------------------------

#define C PL_SYNTH_CELL

pl_synth_song_t song = {
	.row_len = 5513, // 16ths at 120 BPM
	.swing = 70,     // shuffle: odd 16ths trigger 70/256 of a row late
	.num_tracks = 6,
	.tracks = (pl_synth_track_t[]){
		{ // kick: xenv square drum; the noise fader is deterministic per hit
			.synth = {8,0,0,1,200,0,7,0,0,0,211,3,210,50,200,6800,153,4,11025,254,6,32,5,61,0,1,4,60},
			.sequence_len = 6,
			.sequence = (uint8_t[]){1,1,1,2,1,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {135,0,0,0,0,0,0,0,C(135,210,0,0),0,0,0,0,0,0,0,
				           135,0,0,0,0,0,0,0,C(135,210,0,0)}},
				{.notes = {135,0,0,0,0,0,0,0,C(135,210,0,0),0,0,0,0,0,0,0,
				           135,0,0,0,0,0,0,0,C(135,210,0,0),0,0,0,C(135,150,0,0),0,C(135,120,0,0)}},
			},
		},
		{ // hats + snare: fixed-rate noise drum (slot 1); the odd-row 16th
		  // ghosts pick up the swing shift
			.synth = {8,0,0,0,255,5,0,0,0,0,0,0,0,50,2500,2500,170},
			.sequence_len = 6,
			.sequence = (uint8_t[]){0,1,1,1,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {C(140,70,0,0),0,C(140,70,0,0),0,C(140,70,0,0),C(140,35,0,0),C(140,70,0,0),0,
				           140,0,C(140,70,0,0),0,C(140,70,0,0),C(140,35,0,0),C(140,70,0,0),0,
				           C(140,70,0,0),0,C(140,70,0,0),0,C(140,70,0,0),C(140,35,0,0),C(140,70,0,0),0,
				           140,0,C(140,70,0,0),0,C(140,70,0,0),C(140,35,0,0),C(140,70,0,0),0}},
			},
			.volume = 170, .pan = 145,
		},
		{ // bass: 24-row patterns - a 3-against-4 polymeter over the 32-row
		  // bars; held notes via duration cells, 303-style glides via the
		  // offset byte (248 = slide up from -2 semitones, 8 = down from +2)
			.synth = {6,0,0,0,190,2,6,5,0,0,120,1,0,2756,1000,8000,200,2,600,180},
			.sequence_len = 8,
			.sequence = (uint8_t[]){1,1,2,1,1,2,1,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {C(135,0,0,2),0,0,C(135,140,0,1),0,0,C(133,0,248,2),0,0,0,0,0,
				           C(135,0,0,2),0,0,0,C(138,0,0,2),0,0,0,C(140,0,8,3)}},
				{.notes = {C(135,0,0,2),0,0,C(135,140,0,1),0,0,C(142,0,248,2),0,0,0,0,0,
				           C(140,0,0,2),0,0,0,C(138,120,0,1),0,C(136,120,0,1),0,C(135,0,0,4)}},
			},
			.pattern_rows = 24,
			.volume = 220,
		},
		{ // lead: triangle + octave sine, long attack so the cell glides
		  // (240 = from -4 semitones, 224 = from -8) sweep audibly
			.synth = {8,0,0,0,140,3,8,12,0,0,90,0,0,5513,2757,11026,160,0,0,0,6,70,3,60},
			.sequence_len = 6,
			.sequence = (uint8_t[]){0,1,0,2,1,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {C(147,0,240,0),0,0,0,0,0,C(150,90,0,0),0,C(147,120,0,0),0,0,0,0,0,C(145,0,8,0),0,
				           0,0,0,0,C(142,100,0,2),0,0,0,0,0,C(140,80,0,0)}},
				{.notes = {C(154,0,240,4),0,0,0,0,0,0,0,0,0,C(150,80,0,0),0,0,0,0,0,
				           C(152,0,4,0),0,0,0,0,0,C(147,90,0,3)}},
			},
			.volume = 160, .pan = 170,
		},
		{ // pluck: looped sample (slot 0) with a crossfaded loop; offset
		  // cells (64, 128) start playback past the transient, duration-1
		  // cells cut the long envelope short
			.synth = {8,0,0,0,160,4,0,0,0,0,0,0,0,200,20000,15000,150,0,0,0,4,40},
			.sequence_len = 6,
			.sequence = (uint8_t[]){1,1,2,1,2,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {140,0,0,0,C(147,70,0,0),0,0,0,C(145,0,0,1),0,0,0,C(140,0,64,0),0,0,0,
				           138,0,0,0,C(145,80,64,0),0,0,0,C(143,0,0,1),0,0,0,C(138,60,128,0)}},
				{.notes = {145,0,0,0,C(150,70,0,0),0,0,0,C(147,0,0,1),0,0,0,C(145,0,64,0),0,0,0,
				           143,0,0,0,C(150,80,64,0),0,0,0,C(147,0,0,1),0,0,0,C(142,60,128,0)}},
			},
			.volume = 150, .pan = 90,
		},
		{ // riser: reversed fixed-rate noise swell (slot 2), four rows
		  // before every other bar line
			.synth = {8,0,0,0,255,6,0,0,0,0,0,0,0,50,22000,5000,140},
			.sequence_len = 6,
			.sequence = (uint8_t[]){1,0,1,0,1,0},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,140}},
			},
			.volume = 130,
		},
	},
};

#undef C


// Procedural sample data --------------------------------------------------------
// A Lehmer LCG keeps the noise reproducible and identical to the JS version
// in example_extras.html (all math stays below 2^53).

static uint32_t lcg_state = 1;
static float frand(void) {
	lcg_state = (uint32_t)(((uint64_t)lcg_state * 48271u) % 2147483647u);
	return lcg_state / 2147483647.0f * 2 - 1;
}

#define PLUCK_LEN 32768
#define DRUM_LEN 4096
#define RISER_LEN 22050

int main(int argc, char **argv) {
	void *synth_tab = malloc(PL_SYNTH_TAB_SIZE);
	pl_synth_init(synth_tab);

	// Slot 0: a pluck with a decaying 2nd harmonic. Note 140 has a period of
	// exactly 128 frames; the loop region is deliberately NOT aligned to it,
	// to let the loop-boundary crossfade do the smoothing.
	float *pluck = malloc(PLUCK_LEN * sizeof(float));
	float pluck_freq = pl_synth_note_freq(140, 8, 0, 0);
	for (int i = 0; i < PLUCK_LEN; i++) {
		float env = expf(-i / 6000.0f);
		if (env < 0.3f) {
			env = 0.3f;
		}
		pluck[i] = sinf(i * pluck_freq * 6.2831853f) * env
			+ sinf(i * pluck_freq * 2 * 6.2831853f) * env * env * 0.4f;
	}
	pl_synth_set_sample(0, pluck, PLUCK_LEN, 140, 16384, 17493, 0);

	// Slot 1: a one-shot noise drum, played at a fixed rate regardless of note
	float *drum = malloc(DRUM_LEN * sizeof(float));
	for (int i = 0; i < DRUM_LEN; i++) {
		drum[i] = frand() * expf(-i / 500.0f);
	}
	pl_synth_set_sample(1, drum, DRUM_LEN, 128, 0, 0, PL_SYNTH_SAMPLE_FIXED_RATE);

	// Slot 2: half a second of decaying noise - played reversed, it becomes
	// a swell into the next bar
	float *riser = malloc(RISER_LEN * sizeof(float));
	for (int i = 0; i < RISER_LEN; i++) {
		riser[i] = frand() * expf(-i / 8000.0f) * 0.8f;
	}
	pl_synth_set_sample(2, riser, RISER_LEN, 128, 0, 0,
		PL_SYNTH_SAMPLE_FIXED_RATE | PL_SYNTH_SAMPLE_REVERSE);

	int num_samples = pl_synth_song_len(&song);
	printf("generating %d samples\n", num_samples);

	int buffer_size = num_samples * 2 * sizeof(int16_t);
	int16_t *output_samples = malloc(buffer_size);
	int16_t *temp_samples = malloc(buffer_size);

	pl_synth_song(&song, output_samples, temp_samples);

	printf("writing example_extras.wav\n");
	wav_write("example_extras.wav", output_samples, num_samples, 2, 44100);

	free(temp_samples);
	free(output_samples);
	free(pluck);
	free(drum);
	free(riser);
	free(synth_tab);

	return 0;
}
