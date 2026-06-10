// Breakbeat example: sampled drums and pads playing alongside the classic
// wavetable oscillators, exercising the u32 pattern cells throughout.
//
// Sampled (from samples/, not part of the repository - bring your own):
//   kick, ride        fixed rate one-shots
//   ride, reversed    the same buffer reversed by the caller and registered
//                     to a second slot: a swell into section drops, started
//                     mid-buffer via the cell offset field
//   aah               looped choir pad, held by per-note durations
//   piano             stabs and a breakdown melody, softened via offset
//   guitar            plucked answers behind the lead, breakdown run-up
//   quack             ((=
//
// Synthesized with the wavetable oscillators:
//   snare             xenv sine drop + square + noise through a bandpass
//   hats              filtered noise; the open hats are ordinary closed hat
//                     notes with a longer per-note duration
//   bass              detuned double saw through a lowpass, choked 16ths
//   lead              detuned saw with filter LFO and dotted-8th delay
//
// ~150 BPM, one row per 16th. A I-bVII-bVI walk in A minor, mostly.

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


// WAV loader ------------------------------------------------------------------

static uint32_t read_u32_le(uint8_t *p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(uint8_t *p) {
	return p[0] | (p[1] << 8);
}

// Load a PCM16 mono or stereo WAV at any sample rate, downmix to mono,
// resample to 44100 Hz (linear) and peak-normalize to 0.9. Returns a buffer
// owned by the caller; the frame count is written to out_len.
float *wav_load(const char *path, uint32_t *out_len) {
	FILE *fh = fopen(path, "rb");
	if (!fh) {
		printf("can't open %s - the samples are not part of the repo, see the\n"
			"comment at the top of c/example_breakbeat.c\n", path);
		exit(1);
	}

	uint8_t head[12], chunk[8], fmt[16];
	int read = fread(head, 1, 12, fh);
	assert(read == 12 && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WAVE", 4));

	uint16_t format = 0, channels = 0, bits = 0;
	uint32_t samplerate = 0, data_size = 0;
	int16_t *pcm = NULL;

	while (fread(chunk, 1, 8, fh) == 8) {
		uint32_t size = read_u32_le(chunk + 4);
		if (!memcmp(chunk, "fmt ", 4) && size >= 16) {
			read = fread(fmt, 1, 16, fh);
			assert(read == 16);
			format = read_u16_le(fmt);
			channels = read_u16_le(fmt + 2);
			samplerate = read_u32_le(fmt + 4);
			bits = read_u16_le(fmt + 14);
			fseek(fh, size - 16 + (size & 1), SEEK_CUR);
		}
		else if (!memcmp(chunk, "data", 4)) {
			pcm = malloc(size);
			read = fread(pcm, 1, size, fh);
			assert(read == (int)size);
			data_size = size;
			fseek(fh, size & 1, SEEK_CUR);
		}
		else {
			fseek(fh, size + (size & 1), SEEK_CUR);
		}
	}
	fclose(fh);

	if (!pcm || format != 1 || bits != 16 || channels < 1 || channels > 2) {
		printf("%s: need PCM16 mono or stereo wav\n", path);
		exit(1);
	}

	// Downmix to mono float
	uint32_t src_len = data_size / (channels * sizeof(int16_t));
	float *mono = malloc(src_len * sizeof(float));
	for (uint32_t i = 0; i < src_len; i++) {
		mono[i] = channels == 2
			? (pcm[i * 2] + pcm[i * 2 + 1]) * (0.5f / 32768.0f)
			: pcm[i] * (1.0f / 32768.0f);
	}
	free(pcm);

	// Resample to 44100 Hz
	uint32_t len = (uint64_t)src_len * PL_SYNTH_SAMPLERATE / samplerate;
	float *data = mono;
	if (samplerate != PL_SYNTH_SAMPLERATE) {
		data = malloc(len * sizeof(float));
		double step = (double)samplerate / PL_SYNTH_SAMPLERATE;
		for (uint32_t i = 0; i < len; i++) {
			double pos = i * step;
			uint32_t i0 = (uint32_t)pos;
			uint32_t i1 = i0 + 1 < src_len ? i0 + 1 : src_len - 1;
			data[i] = mono[i0] + (mono[i1] - mono[i0]) * (float)(pos - i0);
		}
		free(mono);
	}

	// Peak-normalize to 0.9
	float peak = 0;
	for (uint32_t i = 0; i < len; i++) {
		float a = data[i] < 0 ? -data[i] : data[i];
		if (a > peak) { peak = a; }
	}
	if (peak > 0) {
		float scale = 0.9f / peak;
		for (uint32_t i = 0; i < len; i++) {
			data[i] *= scale;
		}
	}

	printf("loaded %s: %d frames\n", path, len);
	*out_len = len;
	return data;
}


// Song data -------------------------------------------------------------------

// Note numbers: C3 = 123, C4 = 135, C5 = 147. Waveforms: 4 = aah (looped),
// 5 = piano, 6 = ride (fixed rate), 7 = kick (fixed rate), 8 = quack,
// 9 = guitar, 10 = reversed ride (fixed rate).

#define X PL_SYNTH_CELL

pl_synth_song_t song = {
	.row_len = 4410, // 150 BPM at one row per 16th
	.num_tracks = 11,
	.tracks = (pl_synth_track_t[]){
		{ // kick (sample), pattern 2 has the fill
			.synth = {8,0,0,0,255,7,0,0,0,0,0,0,0,50,3500,6000,352},
			.sequence_len = 10,
			.sequence = (uint8_t[]){1,1,1,1,1,1,2,0,1,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					135,0,0,0,0,0,0,X(135,160,0,0),0,0,135,0,0,0,0,0,
					135,0,0,0,0,0,0,X(135,160,0,0),0,0,135,0,0,0,0,0
				}},
				{.notes = {
					135,0,0,0,0,0,0,X(135,160,0,0),0,0,135,0,0,0,0,0,
					135,0,0,0,135,0,0,0,135,0,X(135,180,0,0),0,135,0,X(135,160,0,0),0
				}}
			}
		},
		{ // snare (synth: xenv sine drop + square + noise, bandpass);
		  // pattern 2 ends in a velocity-ramp roll
			.synth = {8,0,0,1,170,0,8,0,0,1,90,1,235,50,300,6500,315,3,2000,150},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,1,1,1,1,1,2,0,1,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					0,0,0,0,135,0,0,0,0,X(135,80,0,0),0,0,135,0,0,0,
					0,0,0,0,135,0,0,0,0,X(135,90,0,0),0,0,135,0,0,0
				}},
				{.notes = {
					0,0,0,0,135,0,0,0,0,0,0,0,135,0,0,0,
					0,0,0,0,135,0,0,0,
					X(135,70,0,0),X(135,90,0,0),X(135,110,0,0),X(135,130,0,0),
					X(135,160,0,0),X(135,190,0,0),X(135,220,0,0),135
				}}
			}
		},
		{ // hats (synth noise, highpass); 8ths with offbeat accents, 16th
		  // pushes, and open hats as longer per-note durations
			.synth = {8,0,0,0,0,0,8,0,0,0,0,0,150,25,120,2200,225,1,9500,210},
			.sequence_len = 10,
			.sequence = (uint8_t[]){1,1,1,1,1,1,1,0,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					X(135,120,0,0),0,135,0,X(135,120,0,0),0,135,X(135,100,0,0),
					X(135,120,0,0),0,135,0,X(135,120,0,0),0,X(135,0,0,2),0,
					X(135,120,0,0),0,135,0,X(135,120,0,0),0,135,X(135,100,0,0),
					X(135,120,0,0),0,135,0,X(135,120,0,0),0,X(135,0,0,2),0
				}}
			}
		},
		{ // ride (sample, fixed rate), crash-ish section marker
			.synth = {8,0,0,0,120,6,0,0,0,0,0,0,0,50,10000,25000,165},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,0,1,0,1,0,0,1,1,0},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {135}}
			}
		},
		{ // bass (synth: detuned double saw, lowpass), choked 16ths;
		  // pattern 2 holds long notes for the breakdown
			.synth = {7,0,0,0,160,2,7,0,12,0,130,2,0,80,3200,5000,225,2,720,170},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,0,1,1,1,1,1,2,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					120,0,0,X(120,150,0,1),0,0,X(123,0,0,1),0,
					X(120,0,0,1),0,X(120,140,0,1),0,X(118,0,0,1),0,X(115,0,0,1),0,
					120,0,0,X(120,150,0,1),0,0,X(123,0,0,1),0,
					X(125,0,0,1),0,X(123,150,0,1),0,X(118,0,0,1),0,X(115,0,0,1),0
				}},
				{.notes = {
					X(120,0,0,6),0,0,0,0,0,0,0,X(115,0,0,6),0,0,0,0,0,0,0,
					X(116,0,0,6),0,0,0,0,0,0,0,X(118,0,0,6)
				}}
			}
		},
		{ // lead (synth: detuned saws, filter LFO, dotted-8th delay)
			.synth = {8,0,0,0,115,2,8,0,16,0,95,2,0,150,2800,10000,158,2,2800,130,6,55,0,0,0,1,5,45,0},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,0,0,0,1,1,1,0,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					X(144,0,0,3),0,0,0,0,0,X(147,0,0,1),0,
					X(142,0,0,2),0,0,0,0,0,X(139,0,0,1),0,
					X(144,0,0,3),0,0,0,0,0,X(147,0,0,1),0,
					X(149,0,0,2),0,0,0,X(151,0,0,2),0,X(147,150,0,1),0
				}}
			}
		},
		{ // piano (sample): offbeat stabs softened with a sample offset past
		  // the hammer, two alternating variations; pattern 3 is the
		  // breakdown melody
			.synth = {8,0,0,0,170,5,0,0,0,0,0,0,0,50,2500,9000,185,0,0,0,6,50},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,0,0,1,1,2,1,3,1,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					0,0,X(144,0,24,1),0,0,0,0,0,0,0,X(147,150,24,1),0,0,0,0,0,
					0,0,X(142,0,24,1),0,0,0,0,0,0,0,X(144,140,24,1),0,0,0,0,0
				}},
				{.notes = {
					0,0,X(140,0,24,1),0,0,0,X(144,130,24,1),0,0,0,X(147,150,24,1),0,0,0,0,0,
					0,0,X(139,0,24,1),0,0,0,0,0,0,0,X(142,140,24,1),0,0,0,X(144,120,24,1),0
				}},
				{.notes = {
					X(132,0,64,4),0,0,0,0,0,X(135,0,64,2),0,
					X(139,0,64,4),0,0,0,0,0,X(135,150,64,2),0,
					X(132,0,64,4),0,0,0,0,0,X(130,0,64,2),0,
					X(127,0,64,8)
				}}
			}
		},
		{ // guitar (sample): plucked dub answers behind the lead; the
		  // breakdown gets a run-up into the return
			.synth = {8,0,0,0,150,9,0,0,0,0,0,0,0,100,4000,12000,150,0,0,0,6,60},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,0,0,0,1,1,1,2,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					0,0,0,0,0,0,X(132,0,0,2),0,0,0,0,0,0,0,X(130,140,0,2),0,
					0,0,0,0,0,0,X(132,120,0,2),0,0,0,0,0,0,0,X(127,140,0,2),0
				}},
				{.notes = {
					0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
					0,0,X(135,0,0,1),0,X(139,0,0,1),0,X(142,0,0,1),0,
					X(144,0,0,2),0,0,0,X(147,140,0,2),0,0,0
				}}
			}
		},
		{ // reversed ride (sample, fixed rate): one-bar swell into section
		  // drops; the offset skips to the last ~8 rows of the swell
			.synth = {8,0,0,0,140,10,0,0,0,0,0,0,0,100,36000,8000,160},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,1,0,1,0,0,0,1,0,0},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
					0,0,0,0,0,0,0,0,X(135,0,199,8)
				}}
			}
		},
		{ // aah pad (sample, looped), held by durations; pattern 2 holds
		  // one deep F through most of the breakdown
			.synth = {8,0,0,0,140,4,0,0,0,0,0,0,0,6000,30000,20000,210},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,0,0,0,1,1,1,2,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					X(120,0,0,16),0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
					X(118,0,0,16)
				}},
				{.notes = {
					X(116,0,0,24)
				}}
			}
		},
		{ // the duck gets the last word ((=
			.synth = {8,0,0,0,210,8,0,0,0,0,0,0,0,50,5000,9000,255,0,0,0,5,80},
			.sequence_len = 10,
			.sequence = (uint8_t[]){0,0,0,0,0,0,0,0,0,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
					0,0,0,0,0,0,0,0,0,0,0,0,144,0,X(128,0,0,2),0
				}}
			}
		}
	}
};

int main(int argc, char **argv) {
	// Initialize the instrument lookup table
	void *synth_tab = malloc(PL_SYNTH_TAB_SIZE);
	pl_synth_init(synth_tab);

	// Load and register the samples (root notes measured offline, see
	// c/example_sampler.c)
	uint32_t aah_len, piano_len, ride_len, kick_len, quack_len, guitar_len;
	float *aah    = wav_load("samples/aah.wav", &aah_len);
	float *piano  = wav_load("samples/piano.wav", &piano_len);
	float *ride   = wav_load("samples/ride-cymbal.wav", &ride_len);
	float *kick   = wav_load("samples/kick-drum.wav", &kick_len);
	float *quack  = wav_load("samples/quack.wav", &quack_len);
	float *guitar = wav_load("samples/guitar.wav", &guitar_len);

	// A reversed cymbal is just the same buffer registered backwards
	float *ride_rev = malloc(ride_len * sizeof(float));
	for (uint32_t i = 0; i < ride_len; i++) {
		ride_rev[i] = ride[ride_len - 1 - i];
	}

	pl_synth_set_sample(0, aah,      aah_len,    123, 31000, 62578, 0);
	pl_synth_set_sample(1, piano,    piano_len,  135, 0, 0, 0);
	pl_synth_set_sample(2, ride,     ride_len,   0,   0, 0, PL_SYNTH_SAMPLE_FIXED_RATE);
	pl_synth_set_sample(3, kick,     kick_len,   0,   0, 0, PL_SYNTH_SAMPLE_FIXED_RATE);
	pl_synth_set_sample(4, quack,    quack_len,  140, 0, 0, 0);
	pl_synth_set_sample(5, guitar,   guitar_len, 135, 0, 0, 0);
	pl_synth_set_sample(6, ride_rev, ride_len,   0,   0, 0, PL_SYNTH_SAMPLE_FIXED_RATE);

	// Determine the number of samples needed for the song
	int num_samples = pl_synth_song_len(&song);
	printf("generating %d samples\n", num_samples);

	// Allocate buffers
	int buffer_size = num_samples * 2 * sizeof(int16_t);
	int16_t *output_samples = malloc(buffer_size);
	int16_t *temp_samples = malloc(buffer_size);

	// Generate
	pl_synth_song(&song, output_samples, temp_samples);

	// Temp buffer not needed anymore
	free(temp_samples);

	// Write the generated samples to example_breakbeat.wav
	printf("writing example_breakbeat.wav\n");
	wav_write("example_breakbeat.wav", output_samples, num_samples, 2, 44100);

	free(output_samples);
	free(aah);
	free(piano);
	free(ride);
	free(ride_rev);
	free(kick);
	free(quack);
	free(guitar);
	free(synth_tab);

	return 0;
}
