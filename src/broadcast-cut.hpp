// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QString>
#include <array>
#include <atomic>
#include <cstdint>

inline constexpr std::array safety_delays_ms{500, 1000, 2000, 3000, 5000, 10000};

struct SessionOptions {
	int delay_ms = 0;
	size_t track = 0;
	int bitrate = 0;
	QString recording_path, image, cover_audio;
	bool loop_audio = false;
	bool virtual_camera = false;
	bool monitor_audio = false;
};

class BroadcastCut {
public:
	void cut() { clean_since.store(covered); }
	void resume(uint64_t now) { clean_since.store(now); }
	bool is_cut() const { return clean_since.load() == covered; }
	bool allows(uint64_t captured) const { return captured >= clean_since.load() && captured != covered; }

private:
	static constexpr uint64_t covered = UINT64_MAX;
	std::atomic<uint64_t> clean_since{covered};
};
