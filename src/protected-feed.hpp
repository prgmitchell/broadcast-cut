#pragma once
#include "broadcast-cut.hpp"
#include <obs.h>
#include <QString>
#include <deque>
#include <mutex>
#include <vector>

class ProtectedFeed {
public:
	bool open(int delay_ms, size_t track, const QString &image, QString &error, bool gpu_view = false,
		  int vod_track = -1);
	~ProtectedFeed();
	ProtectedFeed() = default;
	ProtectedFeed(const ProtectedFeed &) = delete;
	ProtectedFeed &operator=(const ProtectedFeed &) = delete;
	BroadcastCut gate;
	video_t *video = nullptr;
	audio_t *audio = nullptr;
	uint64_t delay_ns = 0;

private:
	struct AudioBlock {
		uint64_t timestamp;
		uint32_t frames;
		float planes[2][AUDIO_OUTPUT_FRAMES];
	};
	static void capture_video(void *, video_data *);
	static void capture_audio(void *, size_t, audio_data *);
	static bool play_audio(void *, uint64_t, uint64_t, uint64_t *, uint32_t, audio_output_data *);
	size_t track = 0;
	int vod_track = -1;
	obs_view_t *view = nullptr;
	obs_source_t *source = nullptr;
	obs_source_frame source_frame{};
	uint32_t width = 0, height = 0;
	size_t frame_bytes = 0, slots = 0, next = 0, oldest = 0, count = 0;
	uint64_t last_video_ts = 0;
	std::vector<uint8_t> pixels, slate;
	std::vector<uint64_t> timestamps;
	std::mutex audio_mutex;
	std::deque<AudioBlock> blocks[2];
	bool connected = false;
};
