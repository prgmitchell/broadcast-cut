/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "cable-monitor.hpp"
#include <QStringList>

extern "C" void broadcast_register_monitor()
{
	obs_source_info info{};
	info.id = "broadcast_cut_monitor";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_CAP_DISABLED;
	info.get_name = [](void *) {
		return "Broadcast Cut protected audio";
	};
	info.create = [](obs_data_t *, obs_source_t *s) -> void * {
		return s;
	};
	info.destroy = [](void *) {
	};
	obs_register_source(&info);
}

void CableMonitor::changed(void *param, calldata_t *)
{
	static_cast<CableMonitor *>(param)->dirty = true;
}

static void setMonitoring(obs_source_t *source, bool enabled)
{
#if LIBOBS_API_MAJOR_VER >= 33
	obs_source_set_monitoring_enabled(source, enabled);
#else
	obs_source_set_monitoring_type(source, enabled ? OBS_MONITORING_TYPE_MONITOR_ONLY : OBS_MONITORING_TYPE_NONE);
#endif
}

QString CableMonitor::routingWarning()
{
	if (!source)
		return {};
	const char *id = nullptr;
	obs_get_audio_monitoring_device(nullptr, &id);
	if (device_id != QString::fromUtf8(id))
		return QStringLiteral("OBS monitoring device changed. Check the new destination before continuing.");
	if (!dirty.exchange(false))
		return warning;
	routes.clear();
	QStringList names;
	struct Scan {
		CableMonitor *monitor;
		QStringList &names;
	} scan{this, names};
	auto inspect = [](void *param, obs_source_t *s) {
		auto &scan = *static_cast<Scan *>(param);
		if (!(obs_source_get_output_flags(s) & (OBS_SOURCE_AUDIO | OBS_SOURCE_COMPOSITE)))
			return true;
		scan.monitor->routes.emplace_back(obs_source_get_signal_handler(s), "audio_monitoring", changed,
						  scan.monitor);
#if LIBOBS_API_MAJOR_VER >= 33
		if (obs_source_get_monitoring_enabled(s))
#else
		if (obs_source_get_monitoring_type(s) != OBS_MONITORING_TYPE_NONE)
#endif
			scan.names << QString::fromUtf8(obs_source_get_name(s));
		return true;
	};
	obs_enum_sources(inspect, &scan);
	obs_enum_scenes(inspect, &scan);
	warning =
		names.isEmpty()
			? QString()
			: QStringLiteral(
				  "Live audio bypasses the cut. Turn off monitoring for these sources in Advanced Audio Properties: %1.")
				  .arg(names.join(", "));
	return warning;
}

bool CableMonitor::open(audio_t *feed, QString &error)
{
	if (!obs_audio_monitoring_available()) {
		error = QStringLiteral("Audio monitoring is unavailable. Check the OBS monitoring device.");
		return false;
	}
	const char *id = nullptr;
	obs_get_audio_monitoring_device(nullptr, &id);
	device_id = QString::fromUtf8(id);
	struct Device {
		QString id;
		bool found;
	} device{device_id, device_id == "default"};
	obs_enum_audio_monitoring_devices(
		[](void *p, const char *, const char *candidate) {
			auto &d = *static_cast<Device *>(p);
			d.found = d.found || d.id == QString::fromUtf8(candidate);
			return !d.found;
		},
		&device);
	if (device_id.isEmpty() || !device.found) {
		error = QStringLiteral("Select an available monitoring device in OBS Settings → Audio.");
		return false;
	}
	source = obs_source_create_private("broadcast_cut_monitor", "Broadcast Cut protected audio", nullptr);
	if (!source) {
		error = QStringLiteral("Could not create the protected audio monitor.");
		return false;
	}
	created.Connect(obs_get_signal_handler(), "source_create", changed, this);
	removed.Connect(obs_get_signal_handler(), "source_remove", changed, this);
	error = routingWarning();
	if (!error.isEmpty())
		return false;
	obs_source_set_audio_mixers(source, 0);
	obs_source_inc_active(source);
	setMonitoring(source, true);
	audio = feed;
	if (!audio_output_connect(feed, 0, nullptr, send, this)) {
		error = QStringLiteral("Could not connect protected audio to the OBS monitoring device.");
		return false;
	}
	return true;
}

void CableMonitor::send(void *param, size_t, audio_data *chunk)
{
	auto &monitor = *static_cast<CableMonitor *>(param);
	obs_source_audio audio{};
	audio.format = AUDIO_FORMAT_FLOAT_PLANAR;
	audio.speakers = SPEAKERS_STEREO;
	audio.samples_per_sec = audio_output_get_sample_rate(monitor.audio);
	audio.timestamp = chunk->timestamp;
	audio.frames = chunk->frames;
	audio.data[0] = chunk->data[0];
	audio.data[1] = chunk->data[1];
	obs_source_output_audio(monitor.source, &audio);
}

CableMonitor::~CableMonitor()
{
	if (audio) {
		audio_output_disconnect(audio, 0, send, this);
		setMonitoring(source, false);
		obs_source_dec_active(source);
	}
	created.Disconnect();
	removed.Disconnect();
	routes.clear();
}
