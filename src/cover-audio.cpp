/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "cover-audio.hpp"
#include <QFileInfo>
#include <algorithm>

bool CoverAudio::open(const QString &path, bool loop, uint32_t rate, QString &error)
{
	if (path.isEmpty())
		return true;
	if (!QFileInfo(path).isFile() || !QFileInfo(path).isReadable()) {
		error = QStringLiteral("Choose a readable cover audio file or clear the selection.");
		return false;
	}
	const auto *info = audio_output_get_info(obs_get_audio());
	const resample_info input{info->samples_per_sec, info->format, info->speakers};
	const resample_info output{rate, AUDIO_FORMAT_FLOAT, SPEAKERS_STEREO};
	resampler = audio_resampler_create(&output, &input);
	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, "local_file", path.toUtf8().constData());
	obs_data_set_bool(settings, "is_local_file", true);
	obs_data_set_bool(settings, "looping", loop);
	obs_data_set_bool(settings, "restart_on_activate", true);
	source = obs_source_create_private("ffmpeg_source", "Broadcast Cut cover audio", settings);
	if (!source || !resampler) {
		error = QStringLiteral("Could not open cover audio using the OBS Media Source.");
		return false;
	}
	obs_source_set_audio_mixers(source, 0);
	max_bytes = size_t(rate) * 2 * sizeof(float);
	deque_reserve(&samples, max_bytes);
	obs_source_inc_showing(source);
	obs_source_add_audio_capture_callback(source, capture, this);
	return true;
}

void CoverAudio::restart()
{
	if (!source)
		return;
	{
		std::lock_guard<std::mutex> lock(mutex);
		deque_pop_front(&samples, nullptr, samples.size);
		playing = true;
	}
	obs_source_media_restart(source);
}

void CoverAudio::stop()
{
	if (!source)
		return;
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!playing)
			return;
		playing = false;
		deque_pop_front(&samples, nullptr, samples.size);
	}
	obs_source_media_stop(source);
}

void CoverAudio::capture(void *param, obs_source_t *, const audio_data *audio, bool muted)
{
	auto &clip = *static_cast<CoverAudio *>(param);
	std::lock_guard<std::mutex> lock(clip.mutex);
	if (!clip.playing || muted)
		return;
	uint8_t *converted[MAX_AV_PLANES]{};
	uint32_t frames = 0;
	uint64_t offset = 0;
	if (!audio_resampler_resample(clip.resampler, converted, &frames, &offset, audio->data, audio->frames))
		return;
	const size_t bytes = size_t(frames) * 2 * sizeof(float);
	const size_t keep = std::min(bytes, clip.max_bytes);
	if (clip.samples.size + keep > clip.max_bytes)
		deque_pop_front(&clip.samples, nullptr, clip.samples.size + keep - clip.max_bytes);
	if (keep)
		deque_push_back(&clip.samples, converted[0] + bytes - keep, keep);
}

void CoverAudio::render(uint32_t mixes, audio_output_data *out)
{
	if (!source)
		return;
	float stereo[AUDIO_OUTPUT_FRAMES][2];
	size_t frames;
	{
		std::lock_guard<std::mutex> lock(mutex);
		frames = std::min<size_t>(AUDIO_OUTPUT_FRAMES, samples.size / sizeof(stereo[0]));
		if (!frames)
			return;
		deque_pop_front(&samples, stereo, frames * sizeof(stereo[0]));
	}
	for (size_t mix = 0; mix < 2; ++mix) {
		if (!(mixes & (1u << mix)))
			continue;
		for (size_t i = 0; i < frames; ++i) {
			out[mix].data[0][i] = stereo[i][0];
			out[mix].data[1][i] = stereo[i][1];
		}
	}
}

CoverAudio::~CoverAudio()
{
	if (source && max_bytes) {
		obs_source_remove_audio_capture_callback(source, capture, this);
		obs_source_dec_showing(source);
	}
	source = nullptr;
	audio_resampler_destroy(resampler);
	deque_free(&samples);
}
