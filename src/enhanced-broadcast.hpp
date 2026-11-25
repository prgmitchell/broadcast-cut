/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "golive/models/multitrack-video.hpp"
#include <obs.hpp>
#include <util/config-file.h>
#include <QThreadPool>
#include <QString>
#include <functional>
#include <memory>

struct EnhancedPlan {
	GoLiveApi::Config config;
	OBSServiceAutoRelease service;
	int vod_track = -1;
};

bool enhanced_enabled(config_t *profile, obs_service_t *service);
using PlanResult = std::function<void(std::shared_ptr<EnhancedPlan>, QString)>;
void prepare_enhanced(config_t *profile, obs_service_t *service, QString key, size_t live_track, QThreadPool &worker,
		      QObject *context, PlanResult done);

class EnhancedEncoders {
public:
	bool attach(const EnhancedPlan &plan, video_t *video, audio_t *audio, obs_output_t *stream,
		    obs_output_t *recording, QString &error);

private:
	std::unique_ptr<obs_encoder_group_t, decltype(&obs_encoder_group_destroy)> group{nullptr,
											 obs_encoder_group_destroy};
	std::vector<OBSEncoderAutoRelease> videos, audios;
};
