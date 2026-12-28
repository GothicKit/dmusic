// Copyright © 2026. GothicKit Contributors
// SPDX-License-Identifier: MIT-Modern-Variant
#include "_Internal.h"

#include <math.h>

// The lengths of the delay lines in milliseconds. They share no common period, so their echoes do not pile up.
static float const DmInt_REVERB_DELAYS[DmInt_REVERB_LINES] = {31.3f, 36.7f, 41.1f, 46.9f, 53.3f, 59.9f, 67.1f, 73.7f};

// How much faster high frequencies decay, and how loud the reverberation is. Both match the decay and the level of
// noise bursts recorded from DirectMusic.
static float const DmInt_REVERB_DAMPING = 0.00234f;
static float const DmInt_REVERB_GAIN = 0.157f;

// The longest time DirectMusic accepts, in milliseconds.
static float const DmInt_REVERB_TIME_MAX = 3000000.f;

DmResult DmReverb_set(DmReverb* slf, uint32_t rate, float mix, float time) {
	if (!(mix <= 0) || !(time >= 0 && time <= DmInt_REVERB_TIME_MAX)) {
		return DmResult_INVALID_ARGUMENT;
	}

	if (time == 0) {
		DmReverb_free(slf);
		return DmResult_SUCCESS;
	}

	if (slf->memory == NULL) {
		size_t total = 0;
		for (size_t i = 0; i < DmInt_REVERB_LINES; ++i) {
			slf->length[i] = (uint32_t) (DmInt_REVERB_DELAYS[i] * (float) rate / 1000.f) + 1;
			total += slf->length[i];
		}

		slf->memory = Dm_alloc(total * sizeof *slf->memory);
		if (slf->memory == NULL) {
			return DmResult_MEMORY_EXHAUSTED;
		}

		float* line = slf->memory;
		for (size_t i = 0; i < DmInt_REVERB_LINES; ++i) {
			slf->lines[i] = line;
			line += slf->length[i];
		}
	}

	for (size_t i = 0; i < DmInt_REVERB_LINES; ++i) {
		slf->feedback[i] = powf(10.f, -3.f * DmInt_REVERB_DELAYS[i] / time);
		slf->damping[i] = powf(DmInt_REVERB_DAMPING * DmInt_REVERB_DELAYS[i], 44100.f / (float) rate);
	}

	// The mix distributes the power between both parts. A longer reverberation adds up to more power, so it is
	// turned down by an exponent matched to the same recordings.
	slf->dry = sqrtf(1.f - powf(10.f, mix / 10.f));
	slf->wet = powf(10.f, mix / 20.f) * DmInt_REVERB_GAIN * powf(time / 8500.f, -0.24f);
	return DmResult_SUCCESS;
}

void DmReverb_free(DmReverb* slf) {
	Dm_free(slf->memory);
	memset(slf, 0, sizeof *slf);
}

static void DmReverb_step(DmReverb* slf, float* left, float* right) {
	float out[DmInt_REVERB_LINES];
	float sum = 0;

	for (size_t i = 0; i < DmInt_REVERB_LINES; ++i) {
		float value = slf->lines[i][slf->position[i]];
		slf->state[i] = value + slf->damping[i] * (slf->state[i] - value);
		out[i] = slf->state[i] * slf->feedback[i];
		sum += out[i];
	}

	// The small offset keeps a decayed tail out of the slow denormal range.
	float const input = *left + *right + 1e-18f;
	float wet_left = 0;
	float wet_right = 0;

	for (size_t i = 0; i < DmInt_REVERB_LINES; ++i) {
		// A Householder matrix mixes the lines without changing their total power.
		slf->lines[i][slf->position[i]] = input + out[i] - sum * (2.f / DmInt_REVERB_LINES);
		slf->position[i] = slf->position[i] + 1 == slf->length[i] ? 0 : slf->position[i] + 1;

		wet_left += (i & 1) ? -out[i] : out[i];
		wet_right += (i & 2) ? -out[i] : out[i];
	}

	*left = *left * slf->dry + wet_left * slf->wet;
	*right = *right * slf->dry + wet_right * slf->wet;
}

static int16_t DmReverb_toShort(float value) {
	return (int16_t) (value >= 1.f ? INT16_MAX : value <= -1.f ? INT16_MIN : value * 32767.f);
}

void DmReverb_process(DmReverb* slf, void* buf, size_t len, DmRenderOptions opts) {
	if (slf->memory == NULL) {
		return;
	}

	size_t const channels = opts & DmRender_STEREO ? 2 : 1;
	float* const pcm_float = buf;
	int16_t* const pcm_short = buf;

	for (size_t i = 0; i + channels <= len; i += channels) {
		size_t const r = i + channels - 1;
		float left = opts & DmRender_FLOAT ? pcm_float[i] : (float) pcm_short[i] / 32767.f;
		float right = opts & DmRender_FLOAT ? pcm_float[r] : (float) pcm_short[r] / 32767.f;

		if (channels == 1) {
			left = right = left * 0.5f;
			DmReverb_step(slf, &left, &right);
			left += right;
		} else {
			DmReverb_step(slf, &left, &right);
		}

		if (opts & DmRender_FLOAT) {
			pcm_float[i] = left;
			pcm_float[r] = channels == 1 ? left : right;
		} else {
			pcm_short[i] = DmReverb_toShort(left);
			pcm_short[r] = DmReverb_toShort(channels == 1 ? left : right);
		}
	}
}
