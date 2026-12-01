#pragma once
#include <obs.hpp>
#include <media-io/audio-resampler.h>
#include <util/deque.h>
#include <QString>
#include <mutex>

class CoverAudio {
public:
	bool open(const QString &path, bool loop, uint32_t rate, QString &error);
	void restart();
	void stop();
	void render(uint32_t mixes, audio_output_data *out);
	~CoverAudio();

private:
	static void capture(void *param, obs_source_t *, const audio_data *audio, bool muted);
	OBSSourceAutoRelease source;
	audio_resampler_t *resampler = nullptr;
	std::mutex mutex;
	deque samples{};
	size_t max_bytes = 0;
	bool playing = false;
};
