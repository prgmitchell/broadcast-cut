#pragma once
#include <obs.hpp>
#include <media-io/video-scaler.h>
#include <media-io/audio-resampler.h>
#include <util/deque.h>
#include <QString>
#include <atomic>
#include <mutex>
#include <vector>

class CoverScene {
public:
	bool open(const QString &uuid, const video_scale_info *format, uint32_t audio_rate, size_t live_track,
		  int vod_track, QString &error);
	void setActive(bool enabled);
	uint8_t *videoFrame();
	bool unavailable() const;
	void invalidate();
	void renderAudio(uint32_t mixes, audio_output_data *out);
	~CoverScene();

private:
	struct Mix {
		audio_resampler_t *resampler = nullptr;
		deque samples{};
	};
	static void captureVideo(void *);
	static void captureAudio(void *, size_t track, audio_data *);
	OBSWeakSource selected;
	OBSSourceAutoRelease active_scene;
	bool invalidated = false;
	gs_texrender_t *render = nullptr;
	gs_stagesurf_t *surfaces[2]{};
	video_scaler_t *scaler = nullptr;
	uint32_t width = 0, height = 0;
	size_t next_surface = 0;
	uint64_t staged_ts = 0;
	std::atomic<uint64_t> active_since{0};
	std::mutex frame_mutex, audio_mutex;
	std::vector<uint8_t> frame, delivered;
	uint64_t frame_ts = 0, delivered_ts = 0;
	Mix audio[2];
	size_t channels = 0, track = 0;
	int vod = -1;
	uint32_t sample_rate = 0;
};
