// Sampler-only example: all five tracks play sample slots, no wavetable
// oscillators at all. Expects the following files in samples/ (not part of
// the repository, bring your own):
//
//   samples/aah.wav          a sung "aah", keyed C3  -> looped choir pad
//   samples/piano.wav        piano note,   keyed C4  -> one-shot, repitched
//   samples/guitar.wav       guitar pluck, keyed C4  -> one-shot bass (oct 7)
//   samples/ride-cymbal.wav  ride hit, unpitched     -> one-shot, fixed rate
//   samples/kick-drum.wav    kick, unpitched         -> one-shot, fixed rate
//   samples/quack.wav        a duck,  keyed ~F4 (!)  -> one-shot, repitched
//
// Root notes and the aah loop points below were measured offline
// (autocorrelation / spectral harmonic spacing on the 44.1kHz mono
// conversion); the files are nominally "keyed to C4" but the aah is actually
// C3 and the quack is closer to F4.
//
// Any PCM16 mono/stereo WAV at any sample rate works: wav_load() downmixes,
// resamples to 44100 Hz and peak-normalizes to 0.9.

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
			"comment at the top of c/example_sampler.c\n", path);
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

// Note numbers: C3 = 123, C4 = 135, C5 = 147; a I-vi-IV-V in C, with quacks.
// Waveforms: 4 = aah (looped), 5 = piano, 6 = guitar, 7 = ride (fixed rate),
// 8 = quack, 9 = kick (fixed rate).
//
// Pattern cells use PL_SYNTH_CELL(note, velocity, offset, duration) where it
// matters: the aah chords are held by per-note durations (the last one well
// past the instrument envelope), the piano arps have velocity accents and a
// soft hammerless variation via sample offset, the bass is choked staccato
// and the quack fill fades out.

pl_synth_song_t song = {
	.row_len = 6615,
	.num_tracks = 6,
	.tracks = (pl_synth_track_t[]){
		{ // aah choir pad, chord roots, sustained by the sample loop
			.synth = {8,0,0,0,150,4,0,0,0,0,0,0,0,8000,35000,25000,200},
			.sequence_len = 8,
			.sequence = (uint8_t[]){1,1,1,1,1,1,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					PL_SYNTH_CELL(123,0,0,8),0,0,0,0,0,0,0,
					PL_SYNTH_CELL(120,0,0,8),0,0,0,0,0,0,0,
					PL_SYNTH_CELL(116,0,0,8),0,0,0,0,0,0,0,
					PL_SYNTH_CELL(118,0,0,16)
				}}
			}
		},
		{ // piano arpeggios
			.synth = {8,0,0,0,160,5,0,0,0,0,0,0,0,100,4000,20000,220},
			.sequence_len = 8,
			.sequence = (uint8_t[]){0,1,1,1,1,1,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					135,0,PL_SYNTH_CELL(139,150,0,0),0,PL_SYNTH_CELL(142,150,0,0),0,PL_SYNTH_CELL(147,100,0,0),0,
					132,0,PL_SYNTH_CELL(135,150,0,0),0,PL_SYNTH_CELL(139,150,0,0),0,PL_SYNTH_CELL(144,100,0,0),0,
					128,0,PL_SYNTH_CELL(132,150,0,0),0,PL_SYNTH_CELL(135,150,0,0),0,PL_SYNTH_CELL(140,100,0,0),0,
					PL_SYNTH_CELL(130,0,96,0),0,PL_SYNTH_CELL(134,150,96,0),0,PL_SYNTH_CELL(137,150,96,0),0,PL_SYNTH_CELL(142,100,96,0),0
				}}
			}
		},
		{ // guitar bass, one octave down
			.synth = {7,0,0,0,180,6,0,0,0,0,0,0,0,100,20000,15000,210},
			.sequence_len = 8,
			.sequence = (uint8_t[]){1,1,1,1,1,1,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					135,0,0,0,PL_SYNTH_CELL(135,0,0,1),0,0,0,
					132,0,0,0,PL_SYNTH_CELL(132,0,0,1),0,0,0,
					128,0,0,0,PL_SYNTH_CELL(128,0,0,1),0,0,0,
					130,0,0,0,PL_SYNTH_CELL(130,0,0,1),0,PL_SYNTH_CELL(134,180,0,1),0
				}}
			}
		},
		{ // ride cymbal on the offbeats, fixed rate: the note number doesn't
		  // change the pitch
			.synth = {8,0,0,0,130,7,0,0,0,0,0,0,0,50,12000,22000,140},
			.sequence_len = 8,
			.sequence = (uint8_t[]){0,0,1,1,1,1,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0}}
			}
		},
		{ // kick drum, four on the floor, fixed rate
			.synth = {8,0,0,0,230,9,0,0,0,0,0,0,0,50,4000,9000,230},
			.sequence_len = 8,
			.sequence = (uint8_t[]){0,0,1,1,1,1,1,1},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,0,0,135,0,135,0}}
			}
		},
		{ // quack lead with delay; pattern 2 is the finale
			.synth = {8,0,0,0,190,8,0,0,0,0,0,0,0,50,5000,10000,210,0,0,0,3,70},
			.sequence_len = 8,
			.sequence = (uint8_t[]){0,0,0,1,0,1,0,2},
			.patterns = (pl_synth_pattern_t[]){
				{.notes = {
					0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
					140,0,PL_SYNTH_CELL(142,190,0,0),0,PL_SYNTH_CELL(144,140,0,0),0,PL_SYNTH_CELL(147,100,0,0),0
				}},
				{.notes = {
					140,0,144,0,147,0,144,0,140,0,135,0,140,0,0,0,
					PL_SYNTH_CELL(147,0,128,0),0,144,0,142,0,140,0,139,0,137,0,
					PL_SYNTH_CELL(128,0,0,4),0,0,0
				}}
			}
		}
	}
};

int main(int argc, char **argv) {
	// Initialize the instrument lookup table
	void *synth_tab = malloc(PL_SYNTH_TAB_SIZE);
	pl_synth_init(synth_tab);

	// Load the samples and register them; root notes and the aah loop points
	// were measured offline, see the comment at the top of this file.
	uint32_t aah_len, piano_len, guitar_len, ride_len, quack_len, kick_len;
	float *aah    = wav_load("samples/aah.wav", &aah_len);
	float *piano  = wav_load("samples/piano.wav", &piano_len);
	float *guitar = wav_load("samples/guitar.wav", &guitar_len);
	float *ride   = wav_load("samples/ride-cymbal.wav", &ride_len);
	float *quack  = wav_load("samples/quack.wav", &quack_len);
	float *kick   = wav_load("samples/kick-drum.wav", &kick_len);

	pl_synth_set_sample(0, aah,    aah_len,    123, 31000, 62578, 0);
	pl_synth_set_sample(1, piano,  piano_len,  135, 0, 0, 0);
	pl_synth_set_sample(2, guitar, guitar_len, 135, 0, 0, 0);
	pl_synth_set_sample(3, ride,   ride_len,   0,   0, 0, PL_SYNTH_SAMPLE_FIXED_RATE);
	pl_synth_set_sample(4, quack,  quack_len,  140, 0, 0, 0);
	pl_synth_set_sample(5, kick,   kick_len,   0,   0, 0, PL_SYNTH_SAMPLE_FIXED_RATE);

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

	// Write the generated samples to example_sampler.wav
	printf("writing example_sampler.wav\n");
	wav_write("example_sampler.wav", output_samples, num_samples, 2, 44100);

	free(output_samples);
	free(kick);
	free(aah);
	free(piano);
	free(guitar);
	free(ride);
	free(quack);
	free(synth_tab);

	return 0;
}
