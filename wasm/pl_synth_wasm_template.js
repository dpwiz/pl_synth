/*

Copyright (c) 2024, Dominic Szablewski - https://phoboslab.org
SPDX-License-Identifier: MIT

Based on Sonant, published under the Creative Commons Public License
(c) 2008-2009 Jake Taylor [ Ferris / Youth Uprising ] 

*/

let pl_synth_wasm_init = (ctx, callback) => {
	let
	samplerate = 44100,

	wasm = null,
	wasm_page_size = 64 * 1024,
	wasm_mem_base = 0,
	sample_top = 0,
	wasm_source = '{{WASM_MODULE_EMBEDDED_HERE_AS_BASE64}}',

	grow = (req_size) => {
		let req_pages = Math.ceil(req_size / wasm_page_size);
		let pages = Math.ceil(wasm.memory.buffer.byteLength / wasm_page_size);
		if (req_pages > pages) {
			wasm.memory.grow(req_pages - pages);
		}
	},

	alloc = (num_samples) => {
		// Ensures the WASM instance has enough memory for backing two channels 
		// of num_samples of audio data, after any registered sample data. This
		// "overwrites" previously allocated Float32Arrays, if any.
		grow(sample_top + num_samples * 2 * 4);
		return [
			new Float32Array(wasm.memory.buffer, sample_top,                   num_samples),
			new Float32Array(wasm.memory.buffer, sample_top + num_samples * 4, num_samples)
		];
	},

	// Register sample data (a Float32Array of mono frames in [-1,1]) for slot
	// idx; instruments play it with osc waveform 4 + idx. root_note is the
	// note at which it plays at original rate. flags: 1 = fixed rate (e.g.
	// drums; root_note is then ignored), 2 = reversed playback. Samples
	// persist in wasm memory; register them before rendering.
	set_sample = (idx, data, root_note = 128, loop_start = 0, loop_end = 0, flags = 0) => {
		grow(sample_top + data.length * 4);
		new Float32Array(wasm.memory.buffer, sample_top, data.length).set(data);
		wasm.set_sample(idx, sample_top, data.length, root_note, loop_start, loop_end, flags | 0);
		sample_top += data.length * 4;
	},

	unundefine = (data) => {
		for (let i = 0; i < data.length; i++) {
			data[i] = Array.isArray(data[i]) ? unundefine(data[i]) : (data[i] ?? 0);
		}
		return data;
	},

	instrumentLen = (instrument, row_len) => {
		let delay_shift = (instrument[20/*fx_delay_time*/] * row_len) >> 1,
			// fx_delay_amt = 255 is unity feedback; clamp so the estimated
			// decay to -20 dB stays finite instead of dividing by log(1) = 0
			delay_amount = Math.min(instrument[21/*fx_delay_amt*/], 254) / 255,
			delay_iter = Math.ceil(Math.log(0.1) / Math.log(delay_amount));
		return instrument[13/*env_attack*/] + 
			instrument[14/*env.sustain*/] + 
			instrument[15/*env.release*/] +
			delay_iter * delay_shift;
	},

	apply_delay = (left, right, row_len, instrument) => {
		let 
			delay_shift = (instrument[20/*fx_delay_time*/] * row_len) >> 1,
			delay_amount = instrument[21/*fx_delay_amt*/] / 255;
		if (delay_amount) {
			wasm.delay(left.byteOffset, right.byteOffset, left.length, delay_shift, delay_amount);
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
			sound_left = audio_buffer.getChannelData(0),
			sound_right = audio_buffer.getChannelData(1),
			[left, right] = alloc(num_samples);

		wasm.clear(left.byteOffset, left.length);
		wasm.clear(right.byteOffset, right.length);

		wasm.gen(left.byteOffset, right.byteOffset, 0, row_len, note, ...instrument);
		apply_delay(left, right, row_len, instrument);

		sound_left.set(left);
		sound_right.set(right);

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
			song_left = audio_buffer.getChannelData(0),
			song_right = audio_buffer.getChannelData(1),
			[left, right] = alloc(num_samples);

		for (let track of tracks) {
			let
				instrument = track[0/*instrument*/],
				sequence = track[1/*sequence*/],
				rows = track[3/*pattern_rows*/] || 32,
				write_pos = 0,
				ri = 0,
				first = num_samples;

			wasm.clear(left.byteOffset, left.length);
			wasm.clear(right.byteOffset, right.length);

			for (let pi of sequence) {
				for (let row = 0; row < rows; row++, ri++) {
					// a cell is note | velocity << 8 | offset << 16 | duration << 24;
					// a plain note number is a valid cell
					let cell = track[2/*patterns*/][pi-1]?.[row];
					if (cell & 0xff) {
						first = Math.min(first, write_pos);
						wasm.gen(left.byteOffset, right.byteOffset,
							write_pos + ((ri & 1) ? swing_shift : 0), row_len, cell, ...instrument);
					}
					write_pos += row_len;
				}
			}

			apply_delay(left, right, row_len, instrument);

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
				song_left[i] += left[i] * gain_l;
				song_right[i] += right[i] * gain_r;
			}
		}
		return audio_buffer;
	};

	let wasm_bin = atob(wasm_source);
	let wasm_bytes = new Uint8Array(wasm_bin.length);
	for (let i = 0; i < wasm_bin.length; i++) {
		wasm_bytes[i] = wasm_bin.charCodeAt(i);
	}

	WebAssembly.instantiate(wasm_bytes, {env: {pow: Math.pow, sin: Math.sin}}).then(r => {
		wasm = r.instance.exports;
		wasm.init();
		wasm_mem_base = wasm.memory.buffer.byteLength;
		sample_top = wasm_mem_base;
		// det_noise(1) reseeds the noise oscillator per note (from the cell
		// and its position): every hit of the same note sounds identical, and
		// a track renders the same solo as in the full song. Off by default:
		// the noise generator runs freely across notes and tracks, so each
		// hit gets different grains but renders depend on the render order.
		callback && callback({sound, song, set_sample, det_noise: (on = 1) => wasm.set_det_noise(on ? 1 : 0)});
	});
};
