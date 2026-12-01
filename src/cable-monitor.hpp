#pragma once
#include <obs.hpp>
#include <QString>
#include <atomic>
#include <vector>

class CableMonitor {
public:
	bool open(audio_t *audio, QString &error);
	QString routingWarning();
	bool active() const { return audio != nullptr; }
	~CableMonitor();

private:
	static void changed(void *, calldata_t *);
	static void send(void *, size_t, audio_data *);
	OBSSourceAutoRelease source;
	audio_t *audio = nullptr;
	OBSSignal created, removed;
	std::vector<OBSSignal> routes;
	std::atomic<bool> dirty{true};
	QString warning;
	QString device_id;
};
