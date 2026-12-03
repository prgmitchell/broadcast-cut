#pragma once
#include "broadcast-cut.hpp"
#include "cover-scene.hpp"
#include <obs.h>
#include <QString>
#include <deque>
#include <mutex>
#include <vector>

class ProtectedFeed {
public:
	bool open(const SessionOptions &options, QString &error, bool with_video, bool gpu_view, int vod_track);
	~ProtectedFeed();
	ProtectedFeed() = default;
	ProtectedFeed(const ProtectedFeed &) = delete;
	ProtectedFeed &operator=(const ProtectedFeed &) = delete;
	BroadcastCut gate;
	CoverScene cover;
	video_t *video = nullptr;
	video_t *camera_video = nullptr;
	void finishCamera();
	bool bufferReady();
	bool programReady() const;
	audio_t *audio = nullptr;

private:
	uint64_t delay_ns = 0;
	uint64_t capture_start = 0;
	std::atomic<uint64_t> program_video_ts{0}, program_audio_ts{0};
	bool with_audio = false;
	struct AudioBlock {
		uint64_t timestamp;
		uint32_t frames;
		float planes[2][AUDIO_OUTPUT_FRAMES];
	};
	bool openVideo(const SessionOptions &options, bool gpu_view, video_scale_info &conversion, QString &error);
	static void capture_video(void *, video_data *);
	void writeVideo(video_t *target, const uint8_t *content, uint64_t timestamp);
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
	std::mutex video_mutex;
	std::deque<AudioBlock> blocks[2];
	bool connected = false;
};
