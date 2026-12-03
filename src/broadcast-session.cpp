/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "broadcast-session.hpp"
#include <obs-frontend-api.h>
#include <QFile>
#include <QFileInfo>
#include <QThread>

void Destination::attach(obs_output_t *handle)
{
	output = handle;
	if (!output)
		return;
	auto *signals = obs_output_get_signal_handler(output);
	signal_handler_connect(
		signals, "start", [](void *data, calldata_t *) { static_cast<Destination *>(data)->started = true; },
		this);
	signal_handler_connect(
		signals, "stop",
		[](void *data, calldata_t *info) {
			auto &dest = *static_cast<Destination *>(data);
			dest.code = int(calldata_int(info, "code"));
			dest.ended = true;
		},
		this);
}

bool Destination::start(const QString &label, QString &error)
{
	if (!output)
		return true;
	requested = obs_output_start(output);
	if (!requested) {
		error = label;
		const char *detail = obs_output_get_last_error(output);
		if (detail && *detail)
			error += " " + QString::fromUtf8(detail);
	}
	return requested;
}

void Destination::stop(bool force)
{
	if (!requested || ended)
		return;

	if (force || !obs_output_active(output))
		obs_output_force_stop(output);
	else
		obs_output_stop(output);
}

bool BroadcastSession::prepare(const SessionOptions &options, obs_service_t *destination, QString &error,
			       const EnhancedPlan *enhanced)
{
	path = options.recording_path;
	const bool with_video = destination || !path.isEmpty() || options.virtual_camera;
	if (!with_video && !options.monitor_audio) {
		error = QStringLiteral("Choose at least one output.");
		return false;
	}
	if (options.virtual_camera) {
		camera = obs_frontend_get_virtualcam_output();
		if (!camera || obs_output_active(camera)) {
			error = camera ? QStringLiteral("Stop the regular OBS Virtual Camera first.")
				       : QStringLiteral(
						 "OBS Virtual Camera is unavailable. Check the OBS camera installation.");
			return false;
		}
	}
	if (destination && !enhanced) {
		const char *protocol = obs_service_get_protocol(destination);
		if (!protocol || (strcmp(protocol, "RTMP") && strcmp(protocol, "RTMPS"))) {
			error = QStringLiteral("Choose an RTMP or RTMPS service under OBS Settings → Stream.");
			return false;
		}
		OBSDataAutoRelease settings = obs_service_get_settings(destination);
		service =
			obs_service_create_private(obs_service_get_id(destination), "Broadcast Cut service", settings);
		if (!service) {
			error = QStringLiteral("Could not open the streaming service from this OBS profile.");
			return false;
		}
	}
	if (!feed.open(options, error, with_video, enhanced != nullptr, enhanced ? enhanced->vod_track : -1))
		return false;
	monitor_requested = options.monitor_audio;
	if (!path.isEmpty()) {
		QFile reservation(path);
		if (!reservation.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
			error = QFileInfo::exists(path)
					? QStringLiteral(
						  "A recording with that timestamp already exists. Start again for a new timestamp.")
					: reservation.errorString();
			return false;
		}
		reserved = true;
		reservation.close();
		OBSDataAutoRelease rc = obs_data_create();
		obs_data_set_string(rc, "path", path.toUtf8().constData());
		recording.attach(obs_output_create("mp4_output", "Broadcast Cut recording", rc, nullptr));
	}
	if (destination)
		streaming.attach(obs_output_create("rtmp_output", "Broadcast Cut stream", nullptr, nullptr));
	if ((!path.isEmpty() && !recording.output) || (destination && !streaming.output)) {
		error = QStringLiteral("Could not create the protected OBS outputs.");
		return false;
	}
	if (enhanced) {
		service = obs_service_get_ref(enhanced->service);
		if (!enhanced_encoders.attach(*enhanced, feed.video, feed.audio, streaming.output, recording.output,
					      error))
			return false;
		qualities = enhanced->config.encoder_configurations.size();
	} else if (destination || recording.output) {
		OBSDataAutoRelease vc = obs_data_create(), ac = obs_data_create();
		obs_data_set_int(vc, "bitrate", options.bitrate);
		obs_data_set_int(vc, "keyint_sec", 2);
		obs_data_set_string(vc, "rate_control", "CBR");
		obs_data_set_string(vc, "preset", "veryfast");
		obs_data_set_int(ac, "bitrate", 160);
		if (service)
			obs_service_apply_encoder_settings(service, vc, ac);
		video_encoder = obs_video_encoder_create("obs_x264", "Broadcast Cut H.264", vc, nullptr);
		audio_encoder = obs_audio_encoder_create("ffmpeg_aac", "Broadcast Cut AAC", ac, 0, nullptr);
		if (!video_encoder || !audio_encoder) {
			error = QStringLiteral("The OBS x264 and FFmpeg AAC encoders are required.");
			return false;
		}
		obs_encoder_set_video(video_encoder, feed.video);
		obs_encoder_set_audio(audio_encoder, feed.audio);
		for (Destination *d : {&recording, &streaming}) {
			if (!d->output)
				continue;
			obs_output_set_video_encoder(d->output, video_encoder);
			obs_output_set_audio_encoder(d->output, audio_encoder, 0);
		}
		if (streaming.output)
			obs_output_set_service(streaming.output, service);
	}

	return true;
}

bool BroadcastSession::startOutputs(QString &error)
{
	if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
		error = QStringLiteral("Stop the regular OBS output before starting a protected session.");
		return false;
	}
	if (monitor_requested && !monitor.open(feed.audio, error))
		return false;
	if (camera) {
		if (obs_output_active(camera)) {
			error = QStringLiteral("Stop the regular OBS Virtual Camera first.");
			return false;
		}
		obs_output_set_media(camera, feed.camera_video, nullptr);
		if (!obs_output_start(camera)) {
			const char *detail = obs_output_get_last_error(camera);
			error = QStringLiteral("Could not start the protected virtual camera. ") +
				QString::fromUtf8(detail ? detail : "");
			return false;
		}
	}
	if (!waitingForRecording() &&
	    !recording.start(QStringLiteral("Could not start the protected recording."), error))
		return false;
	if (!streaming.start(QStringLiteral("Could not start the protected stream."), error))
		return false;
	buffering = false;
	return true;
}

bool BroadcastSession::cameraActive() const
{
	return camera && feed.camera_video && obs_output_video(camera) == feed.camera_video &&
	       obs_output_active(camera);
}

void BroadcastSession::stopCamera()
{
	if (cameraActive()) {
		obs_output_stop(camera);
		feed.finishCamera();
	}
}

void BroadcastSession::stop(bool force)
{
	feed.gate.cut();
	stopCamera();

	stop_worker.setMaxThreadCount(1);
	stop_worker.start([this, force] {
		recording.stop(force);
		streaming.stop(force);
	});
}

BroadcastSession::~BroadcastSession()
{
	stop_worker.waitForDone();
	feed.gate.cut();
	stopCamera();
	while (cameraActive())
		QThread::msleep(5);
	if (camera && feed.camera_video && obs_output_video(camera) == feed.camera_video)
		obs_output_set_media(camera, obs_get_video(), nullptr);

	for (Destination *d : {&streaming, &recording}) {
		if (d->requested && !d->ended)
			obs_output_force_stop(d->output);
		d->output = nullptr;
	}
	if (reserved && QFileInfo(path).size() == 0)
		QFile::remove(path);
}
