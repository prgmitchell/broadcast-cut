#pragma once
#include "protected-feed.hpp"
#include "cable-monitor.hpp"
#include "enhanced-broadcast.hpp"
#include <obs.hpp>

struct Destination {
	OBSOutputAutoRelease output;
	std::atomic<bool> started{false}, ended{false};
	std::atomic<int> code{0};
	bool requested = false;
	void attach(obs_output_t *handle);
	bool start(const QString &label, QString &error);
	void stop(bool force);
};

class BroadcastSession {
public:
	bool start(const SessionOptions &options, obs_service_t *destination, QString &error,
		   const EnhancedPlan *enhanced = nullptr);
	~BroadcastSession();
	void stop(bool force = false);
	bool waitingForRecording() const { return qualities && recording.output && !recording.requested; }
	bool cameraActive() const;
	bool hasCamera() const { return camera != nullptr; }
	ProtectedFeed feed;
	CableMonitor monitor;
	QString path;
	size_t qualities = 0;
	Destination recording, streaming;

private:
	void stopCamera();
	OBSOutputAutoRelease camera;
	bool reserved = false;
	QThreadPool stop_worker;
	EnhancedEncoders enhanced_encoders;
	OBSEncoderAutoRelease video_encoder, audio_encoder;
	OBSServiceAutoRelease service;
};
