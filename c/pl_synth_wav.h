/*

Copyright (c) 2026, pl_synth contributors
SPDX-License-Identifier: MIT

Companion header for pl_synth.h: load WAV files into sample slots.

Define `PL_SYNTH_WAV_IMPLEMENTATION` in *one* C/C++ file before including
this library to create the implementation. pl_synth.h must be included
first (this header uses PL_SYNTH_SAMPLERATE).

	#define PL_SYNTH_IMPLEMENTATION
	#include "pl_synth.h"
	#define PL_SYNTH_WAV_IMPLEMENTATION
	#include "pl_synth_wav.h"

	// Load a wav (any samplerate, PCM16 mono or stereo), get mono float
	// frames at PL_SYNTH_SAMPLERATE, peak-normalized:
	uint32_t len;
	float *data = pl_synth_wav_load("kick.wav", &len);
	if (data) {
		pl_synth_set_sample(0, data, len, 128, 0, 0, PL_SYNTH_SAMPLE_FIXED_RATE);
	}

	// The buffer is malloc'd and owned by the caller; it must stay alive
	// for as long as sounds are generated from it.

*/

#ifndef PL_SYNTH_WAV_H
#define PL_SYNTH_WAV_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

// Peak level that pl_synth_wav_load normalizes to; define as 0 to disable
// normalization
#ifndef PL_SYNTH_WAV_NORMALIZE
	#define PL_SYNTH_WAV_NORMALIZE 0.9f
#endif

// Load a PCM16 mono or stereo WAV at any sample rate, downmix to mono,
// resample to PL_SYNTH_SAMPLERATE (linear) and peak-normalize to
// PL_SYNTH_WAV_NORMALIZE. Returns a malloc'd buffer owned by the caller
// (free() when done) and writes the frame count to out_len; returns NULL
// with *out_len = 0 if the file can't be opened or isn't PCM16.
float *pl_synth_wav_load(const char *path, uint32_t *out_len);

#ifdef __cplusplus
}
#endif
#endif /* PL_SYNTH_WAV_H */



/* -----------------------------------------------------------------------------
	Implementation */

#ifdef PL_SYNTH_WAV_IMPLEMENTATION

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t pl_synth_wav__u32(uint8_t *p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t pl_synth_wav__u16(uint8_t *p) {
	return p[0] | (p[1] << 8);
}

float *pl_synth_wav_load(const char *path, uint32_t *out_len) {
	*out_len = 0;

	FILE *fh = fopen(path, "rb");
	if (!fh) {
		return NULL;
	}

	uint8_t head[12], chunk[8], fmt[16];
	if (fread(head, 1, 12, fh) != 12 ||
		memcmp(head, "RIFF", 4) || memcmp(head + 8, "WAVE", 4)
	) {
		fclose(fh);
		return NULL;
	}

	uint16_t format = 0, channels = 0, bits = 0;
	uint32_t samplerate = 0, data_size = 0;
	int16_t *pcm = NULL;

	while (fread(chunk, 1, 8, fh) == 8) {
		uint32_t size = pl_synth_wav__u32(chunk + 4);
		if (!memcmp(chunk, "fmt ", 4) && size >= 16) {
			if (fread(fmt, 1, 16, fh) != 16) { break; }
			format = pl_synth_wav__u16(fmt);
			channels = pl_synth_wav__u16(fmt + 2);
			samplerate = pl_synth_wav__u32(fmt + 4);
			bits = pl_synth_wav__u16(fmt + 14);
			fseek(fh, size - 16 + (size & 1), SEEK_CUR);
		}
		else if (!memcmp(chunk, "data", 4)) {
			pcm = malloc(size);
			if (fread(pcm, 1, size, fh) != size) { free(pcm); pcm = NULL; break; }
			data_size = size;
			fseek(fh, size & 1, SEEK_CUR);
		}
		else {
			fseek(fh, size + (size & 1), SEEK_CUR);
		}
	}
	fclose(fh);

	if (!pcm || format != 1 || bits != 16 || channels < 1 || channels > 2 ||
		!samplerate
	) {
		free(pcm);
		return NULL;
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

	// Resample to the synth samplerate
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

	// Peak-normalize
	if (PL_SYNTH_WAV_NORMALIZE > 0) {
		float peak = 0;
		for (uint32_t i = 0; i < len; i++) {
			float a = data[i] < 0 ? -data[i] : data[i];
			if (a > peak) { peak = a; }
		}
		if (peak > 0) {
			float scale = PL_SYNTH_WAV_NORMALIZE / peak;
			for (uint32_t i = 0; i < len; i++) {
				data[i] *= scale;
			}
		}
	}

	*out_len = len;
	return data;
}

#endif /* PL_SYNTH_WAV_IMPLEMENTATION */
