/*

Copyright (c) 2024, Dominic Szablewski - https://phoboslab.org
SPDX-License-Identifier: MIT

Based on Sonant, published under the Creative Commons Public License
(c) 2008-2009 Jake Taylor [ Ferris / Youth Uprising ] 

*/

let pl_synth_init = (ctx) => {
	let
	samplerate = 44100,
	
	tab_size = 4096,
	tab_mask = tab_size-1,
	tab = new Float32Array(tab_size * 4),
	rand_state = 0xd8f554a5,
	det_noise = 0,
	samples = [],

	// Register sample data (a Float32Array of mono frames in [-1,1]) for slot
	// idx (0..31); instruments play it with osc waveform 4 + idx. root_note is
	// the note at which it plays at original rate. flags: 1 = fixed rate (e.g.
	// drums; root_note is then ignored), 2 = reversed playback. If loop_end >
	// loop_start that region repeats for the length of the envelope, otherwise
	// playback is one-shot.
	set_sample = (idx, data, root_note = 128, loop_start = 0, loop_end = 0, flags = 0) => {
		loop_end = Math.min(loop_end, data.length);
		if (loop_start >= loop_end) { loop_start = loop_end = 0; }
		samples[idx] = {data, loop_start, loop_end, root_note, flags: flags | 0};
	},

	note_freq = (n, oct, semi, detune) =>
		(0.00390625 * 44100 / samplerate) *
		Math.pow(1.059463094, n - 128 + (oct - 8) * 12 + semi) * (1 + 0.0008 * detune),

	sample_read = (smp, pos) => {
		let len = smp.data.length;
		if (smp.flags & 2) {
			// play back-to-front; loop points are interpreted in the reversed
			// coordinate space
			pos = len - 1 - pos;
			if (pos < 0) { return 0; }
		}
		let end = smp.loop_end > smp.loop_start ? smp.loop_end : len;
		if (smp.loop_end > smp.loop_start && pos >= smp.loop_end) {
			pos = smp.loop_start + (pos - smp.loop_start) % (smp.loop_end - smp.loop_start);
		}
		let i0 = pos | 0;
		if (i0 >= len) { return 0; }
		let i1 = i0 + 1;
		if (i1 >= end) { i1 = smp.loop_end > smp.loop_start ? smp.loop_start : i0; }
		let v = smp.data[i0] + (smp.data[i1] - smp.data[i0]) * (pos - i0);

		// crossfade the tail of the loop region with the material leading into
		// loop_start, so arbitrary loop points wrap without a click. Fades up
		// to 64 samples, limited by what exists before loop_start.
		if (smp.loop_end > smp.loop_start) {
			let span = smp.loop_end - smp.loop_start;
			let xf = Math.min(span >> 2, 64, smp.loop_start);
			if (xf && pos >= smp.loop_end - xf) {
				let t = (pos - (smp.loop_end - xf)) / xf;
				let ppos = pos - span;
				let p0 = ppos | 0;
				let pv = smp.data[p0] + (smp.data[p0 + 1] - smp.data[p0]) * (ppos - p0);
				v += (pv - v) * t;
			}
		}
		return v;
	},

	generate = (
		row_len, cell, buf_l, buf_r, write_pos = 0,
		osc1_oct = 0, osc1_det = 0, osc1_detune = 0, osc1_xenv = 0, osc1_vol = 0, osc1_waveform = 0, 
		osc2_oct = 0, osc2_det = 0, osc2_detune = 0, osc2_xenv = 0, osc2_vol = 0, osc2_waveform = 0, 
		noise_fader = 0, 
		attack = 0, sustain = 0, release = 0, master = 0, 
		fx_filter = 0, fx_freq = 0, fx_resonance_p = 0, fx_delay_time = 0, fx_delay_amt = 0, fx_pan_freq_p = 0, fx_pan_amt_p = 0, 
		lfo_osc1_freq = 0, lfo_fx_freq = 0, lfo_freq_p = 0, lfo_amt_p = 0, lfo_waveform = 0
	) => {
		// Optionally reseed the noise generator per note (from the cell and
		// its position) so every render of the same note is identical
		if (det_noise) {
			rand_state = (0xd8f554a5 ^ Math.imul(cell, 2654435761) ^ Math.imul(write_pos, 40503)) || 0xd8f554a5;
		}

		// A pattern cell packs note | velocity << 8 | offset << 16 | duration
		// << 24; a plain note number is a valid cell
		let
			note = cell & 0xff,
			velocity = (cell >> 8) & 0xff,
			offset = (cell >> 16) & 0xff,
			duration = (cell >> 24) & 0xff,
			vel_amt = velocity ? velocity / 255 : 1;
		if (duration) {
			sustain = Math.max(0, duration * row_len - attack);
		}
		let 
			uint8_norm = 1 / 255,
			osc_lfo_offset = lfo_waveform * tab_size,
			osc1_offset = osc1_waveform * tab_size,
			osc2_offset = osc2_waveform * tab_size,
			fx_pan_freq = Math.pow(2, fx_pan_freq_p - 8) / row_len,
			fx_pan_amt = fx_pan_amt_p / 512,
			fx_osc_m = 0.5 / samplerate * tab_size,
			lfo_amt = lfo_amt_p / 512,
			lfo_freq = (Math.pow(2, lfo_freq_p - 8) / row_len) * tab_size,
			
			c1 = 0,
			c2 = 0,

			fx_resonance = fx_resonance_p * uint8_norm,
			noise_vol = noise_fader * 4.6566e-010, /* 1/(2**31) */
			low = 0,
			band = 0,
			high = 0,

			inv_attack = 1 / attack,
			// release = 1 would yield 0 * inf = NaN on the first release
			// sample; treat it as instantaneous instead
			inv_release = release > 1 ? 1 / release : 1,

			osc1_freq = note_freq(note, osc1_oct, osc1_det, osc1_detune),
			osc2_freq = note_freq(note, osc2_oct, osc2_det, osc2_detune),

			osc1_smp = osc1_waveform >= 4 ? samples[osc1_waveform - 4] : null,
			osc2_smp = osc2_waveform >= 4 ? samples[osc2_waveform - 4] : null,
			osc1_rate = osc1_smp ? ((osc1_smp.flags & 1) ? 1 : osc1_freq / note_freq(osc1_smp.root_note, 8, 0, 0)) : 0,
			osc2_rate = osc2_smp ? ((osc2_smp.flags & 1) ? 1 : osc2_freq / note_freq(osc2_smp.root_note, 8, 0, 0)) : 0,
			osc1_off = osc1_smp ? offset * osc1_smp.data.length / 256 : 0,
			osc2_off = osc2_smp ? offset * osc2_smp.data.length / 256 : 0,

			// wavetable pitch glide: start offset/4 semitones away, slide to
			// the note across the attack. The loop below runs backwards in
			// time, so the glide factor multiplies up from 1 (post-attack) to
			// its start value at j = 0
			glide = 1,
			glide_step = offset && attack && (osc1_waveform < 4 || osc2_waveform < 4)
				? Math.pow(Math.pow(1.059463094, (offset << 24 >> 24) * 0.25), 1 / attack)
				: 1,

			num_samples = attack + sustain + release - 1;
		
		for (let j = num_samples; j >= 0; --j) {
			let 
				k = j + write_pos,
				lfor = tab[osc_lfo_offset + ((k * lfo_freq) & tab_mask)] * lfo_amt + 0.5,

				sample = 0,
				filter_f = fx_freq,
				temp_f,
				envelope = 1;

			// Envelope
			if (j < attack) {
				envelope = j * inv_attack;
				glide *= glide_step;
			}
			else if (j >= attack + sustain) {
				envelope -= (j - attack - sustain) * inv_release;
			}

			// Oscillator 1
			if (osc1_waveform >= 4) {
				if (osc1_smp) {
					sample += sample_read(osc1_smp, j * osc1_rate + osc1_off) * osc1_vol;
				}
			}
			else {
				temp_f = osc1_freq * glide;
				if (lfo_osc1_freq) {
					temp_f *= lfor;
				}
				if (osc1_xenv) {
					temp_f *= envelope * envelope;
				}
				c1 += temp_f;
				sample += tab[osc1_offset + ((c1 * tab_size) & tab_mask)] * osc1_vol;
			}

			// Oscillator 2
			if (osc2_waveform >= 4) {
				if (osc2_smp) {
					sample += sample_read(osc2_smp, j * osc2_rate + osc2_off) * osc2_vol;
				}
			}
			else {
				temp_f = osc2_freq * glide;
				if (osc2_xenv) {
					temp_f *= envelope * envelope;
				}
				c2 += temp_f;
				sample += tab[osc2_offset + ((c2 * tab_size) & tab_mask)] * osc2_vol;
			}

			// Noise oscillator
			if (noise_fader) {
				rand_state ^= rand_state << 13;
				rand_state ^= rand_state >> 17;
				rand_state ^= rand_state << 5;
				sample += rand_state * noise_vol * envelope;
			}

			sample *= envelope * uint8_norm;

			// State variable filter
			if (fx_filter) {
				if (lfo_fx_freq) {
					filter_f *= lfor;
				}
				filter_f = 1.5 * tab[(filter_f * fx_osc_m) & tab_mask];
				low += filter_f * band;
				high = fx_resonance * (sample - band) - low;
				band += filter_f * high;
				sample = [sample, high, low, band, low + high][fx_filter];
			}

			// Panning & master volume
			temp_f = tab[(k * fx_pan_freq * tab_size) & tab_mask] * fx_pan_amt + 0.5;
			sample *= 0.00238 * master * vel_amt;

			buf_l[k] += sample * (1-temp_f);
			buf_r[k] += sample * temp_f;
		}
	},

	unundefine = (data) => {
		for (let i = 0; i < data.length; i++) {
			data[i] = Array.isArray(data[i]) ? unundefine(data[i]) : (data[i] ?? 0);
		}
		return data;
	},

	instrumentLen = (instrument, row_len) => {
		let
			delay_shift = (instrument[20/*fx_delay_time*/] * row_len) >> 1,
			// fx_delay_amt = 255 is unity feedback; clamp so the estimated
			// decay to -20 dB stays finite instead of dividing by log(1) = 0
			delay_amount = Math.min(instrument[21/*fx_delay_amt*/], 254) / 255,
			delay_iter = Math.ceil(Math.log(0.1) / Math.log(delay_amount));
		return instrument[13/*env_attack*/] + 
			instrument[14/*env.sustain*/] + 
			instrument[15/*env.release*/] +
			delay_iter * delay_shift;
	},

	apply_delay = (left, right, start, row_len, instrument) => {
		if (!instrument[21/*fx_delay_amt*/]) {
			return;
		}
		let 
			delay_shift = (instrument[20/*fx_delay_time*/] * row_len) >> 1,
			delay_amount = instrument[21/*fx_delay_amt*/] / 255,
			len = left.length - delay_shift;
		for (let i = start, j = start + delay_shift; i < len; i++, j++) {
			left[j] += right[i] * delay_amount;
			right[j] += left[i] * delay_amount;
		}
	},

	// note may be a plain note number or a full pattern cell, to render the
	// sound with velocity, offset/glide and duration applied
	sound = (instrument, note = 147 /* C-5 */, row_len = 5513 /* 120 BPM */) => {
		instrument = unundefine(instrument);

		let
			num_samples = instrumentLen(instrument, row_len),
			duration = (note >>> 24) & 0xff;
		if (duration) {
			num_samples += Math.max(0, duration * row_len - instrument[13/*env_attack*/])
				- instrument[14/*env_sustain*/];
		}

		let
			audio_buffer = ctx.createBuffer(2, num_samples, samplerate),
			samples_l = audio_buffer.getChannelData(0),
			samples_r = audio_buffer.getChannelData(1);

		generate(row_len, note, samples_l, samples_r, 0, ...instrument);
		apply_delay(samples_l, samples_r, 0, row_len, instrument);
		return audio_buffer;
	},

	song = (songData) => {
		songData = unundefine(songData);

		let
			row_len = songData[0/*row_len*/],
			tracks = songData[1/*track*/],
			// shuffle: notes on odd rows trigger late by swing/256ths of a row
			// (0 = straight; 85 ~= triplet swing at two rows per beat)
			swing_shift = ((songData[2/*swing*/] || 0) * row_len) >> 8,
			num_samples = 0;
		for (let track of tracks) {
			let rows = track[3/*pattern_rows*/] || 32;

			// per-cell durations may extend a note's sustain beyond the
			// instrument envelope; account for the longest one used
			let max_gate = 0;
			for (let pi of track[1/*sequence*/]) {
				if (pi > 0) {
					for (let row = 0; row < rows; row++) {
						max_gate = Math.max(max_gate, track[2/*patterns*/][pi-1]?.[row] >>> 24);
					}
				}
			}
			let
				max_sustain = Math.max(0, max_gate * row_len - track[0/*instrument*/][13/*env_attack*/]),
				sustain_ext = Math.max(0, max_sustain - track[0/*instrument*/][14/*env_sustain*/]);

			let track_samples = track[1/*sequence*/].length * row_len * rows +
				instrumentLen(track[0/*instrument*/], row_len) + sustain_ext + swing_shift;

			if (track_samples > num_samples) {
				num_samples = track_samples;
			}
		}

		let 
			audio_buffer = ctx.createBuffer(2, num_samples, samplerate),
			song_samples_l = audio_buffer.getChannelData(0),
			song_samples_r = audio_buffer.getChannelData(1),
			track_samples_l = new Float32Array(num_samples),
			track_samples_r = new Float32Array(num_samples);

		for (let track of tracks) {
			let
				instrument = track[0/*instrument*/],
				sequence = track[1/*sequence*/],
				rows = track[3/*pattern_rows*/] || 32,
				write_pos = 0,
				ri = 0,
				first = num_samples;

			track_samples_l.fill(0);
			track_samples_r.fill(0);

			for (let pi of sequence) {
				for (let row = 0; row < rows; row++, ri++) {
					// a cell is note | velocity << 8 | offset << 16 |
					// duration << 24; a plain note number is a valid cell
					let cell = track[2/*patterns*/][pi-1]?.[row];
					if (cell & 0xff) {
						first = Math.min(first, write_pos);
						generate(row_len, cell, track_samples_l, track_samples_r,
							write_pos + ((ri & 1) ? swing_shift : 0), ...instrument);
					}
					write_pos += row_len;
				}
			}

			apply_delay(track_samples_l, track_samples_r, first, row_len, instrument);

			// mixer stage: volume scales the track (0 = full, like velocity),
			// pan positions it (0 or 128 = center, 1 = hard left, 255 = hard
			// right). The instrument's env_master stays the patch's own gain;
			// these balance tracks against each other.
			let
				vol = track[4/*volume*/] || 255,
				pan = track[5/*pan*/] || 128,
				gain_l = (((pan <= 128 ? 256 : (256 - pan) * 2) * vol / 255) | 0) / 256,
				gain_r = (((pan >= 128 ? 256 : pan * 2) * vol / 255) | 0) / 256;
			for (let i = first; i < num_samples; i++) {
				song_samples_l[i] += track_samples_l[i] * gain_l;
				song_samples_r[i] += track_samples_r[i] * gain_r;
			}
		}
		return audio_buffer;
	};

	// Generate the lookup tab with 4 oscilators: sin, square, saw, tri
	for (let i = 0; i < tab_size; i++) {
		tab[i               ] = Math.sin(i*6.283184/tab_size);
		tab[i + tab_size    ] = tab[i] < 0 ? -1 : 1;
		tab[i + tab_size * 2] = i / tab_size - 0.5;
		tab[i + tab_size * 3] = i < tab_size/2 ? (i/(tab_size/4)) - 1 : 3 - (i/(tab_size/4));
	}

	// det_noise(1) reseeds the noise oscillator per note (from the cell and
	// its position): every hit of the same note sounds identical, and a track
	// renders the same solo as in the full song. Off by default: the noise
	// generator runs freely across notes and tracks, so each hit gets
	// different grains but renders depend on the render order.
	return {sound, song, set_sample, det_noise: (on = 1) => det_noise = on};
};
