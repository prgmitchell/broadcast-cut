/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "broadcast-session.hpp"
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <util/platform.h>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QSignalBlocker>
#include <QFormLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QCheckBox>
#include <QRegularExpression>
#include <algorithm>
#include <memory>

namespace {
const char dock_id[] = "broadcast-cut.controls";
const char key_id[] = "BroadcastCut.Toggle";
enum class RunState { idle, preparing, running, stopping };
enum OutputMode { Stream = 1, Record = 2, Camera = 4, Monitor = 8, StreamAndRecord = Stream | Record };

class Panel final : public QWidget {
public:
	explicit Panel(const QString &file) : settings(file, QSettings::IniFormat)
	{
		auto *layout = new QVBoxLayout(this);
		auto *outputsLabel = new QLabel(tr("Outputs"));
		outputsLabel->setProperty("class", "text-bold");
		layout->addWidget(outputsLabel);
		auto *outputs = new QHBoxLayout;
		outputs->setSpacing(2 * layout->spacing());
		stream = new QCheckBox(tr("Stream"));
		record = new QCheckBox(tr("Record"));
		camera = new QCheckBox(tr("Virtual camera"));
		const int previousMode = settings.value("record_only", false).toBool() ? Record : StreamAndRecord;
		int savedMode = settings.value("output_mode", previousMode).toInt();
		if (settings.contains("camera_audio")) {
			if ((savedMode & Camera) && settings.value("camera_audio").toBool())
				savedMode |= Monitor;
			settings.setValue("output_mode", savedMode);
			settings.remove("camera_audio");
		}
		for (auto *box : {stream, record, camera})
			outputs->addWidget(box);
		stream->setChecked(savedMode & Stream);
		record->setChecked(savedMode & Record);
		camera->setChecked(savedMode & Camera);
		outputs->addStretch();
		layout->addLayout(outputs);
		monitor = new QCheckBox(tr("Send audio to OBS monitoring device"));
		monitor->setChecked(savedMode & Monitor);
		auto *monitorRow = new QVBoxLayout;
		monitorRow->setSpacing(layout->spacing() / 3);
		monitorRow->addWidget(monitor);
		device = new QLabel;
		device->setProperty("class", "text-muted");
		device->setTextFormat(Qt::PlainText);
		device->setWordWrap(true);
		device->setIndent(monitor->style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, monitor) +
				  monitor->style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, nullptr, monitor));
		device->setToolTip(tr("Change the monitoring device in OBS Settings → Audio."));
		monitorRow->addWidget(device);
		layout->addLayout(monitorRow);
		refreshDevice();
		auto *form = new QFormLayout;
		form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
		layout->addSpacing(layout->spacing());
		layout->addLayout(form);
		prefix = new QLineEdit(settings.value("recording_prefix", "Broadcast Cut").toString());
		prefix->setMaxLength(64);
		prefix->setPlaceholderText(tr("Timestamp only"));
		form->addRow(tr("Recording prefix"), prefix);
		delay = new QComboBox;
		for (int ms : safety_delays_ms)
			delay->addItem(tr("%1 s").arg(ms / 1000.0), ms);
		delay->setCurrentIndex(
			std::max(0, delay->findData(settings.value("delay_ms", safety_delays_ms.front()).toInt())));
		form->addRow(tr("Safety delay"), delay);
		cover = new QComboBox;
		cover->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		form->addRow(tr("Cover scene"), cover);
		refreshScenes();
		scene_renamed.Connect(
			obs_get_signal_handler(), "source_rename",
			[](void *param, calldata_t *data) {
				if (obs_scene_from_source(static_cast<obs_source_t *>(calldata_ptr(data, "source")))) {
					auto *self = static_cast<Panel *>(param);
					QMetaObject::invokeMethod(
						self, [self] { self->refreshScenes(); }, Qt::QueuedConnection);
				}
			},
			this);
		connect(cover, &QComboBox::activated, this, [this] {
			cover_uuid = cover->currentData().toString();
			obs_frontend_save();
		});
		start = new QPushButton(startLabel());
		start->setCheckable(true);
		for (auto *box : {stream, record, camera, monitor})
			connect(box, &QCheckBox::toggled, this, [this] {
				settings.setValue("output_mode", outputMode());
				updateOptions();
			});
		connect(prefix, &QLineEdit::textChanged, this,
			[this](const QString &text) { settings.setValue("recording_prefix", text); });
		cut = new QPushButton(tr("Cut broadcast"));
		cut->setCheckable(true);
		cut->setEnabled(false);
		status = new QLabel(tr("Start from this dock to protect the selected outputs."));
		status->setTextFormat(Qt::PlainText);
		status->setWordWrap(true);
		layout->addWidget(start);
		layout->addWidget(cut);
		layout->addWidget(status);
		layout->addStretch();
		updateOptions();
		connect(delay, &QComboBox::currentIndexChanged, this,
			[this] { settings.setValue("delay_ms", delay->currentData()); });
		connect(start, &QPushButton::clicked, this, [this] {
			if (state == RunState::idle)
				begin();
			else if (state == RunState::preparing)
				cancelPreparation();
			else if (state == RunState::running)
				stop();
			else if (state == RunState::stopping)
				forceStop();
			start->setChecked(state == RunState::running || state == RunState::stopping);
		});
		connect(cut, &QPushButton::clicked, this, [this] { toggle(); });
		connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
		timer.start(100);
	}

	void toggle()
	{
		if (state != RunState::running || !session)
			return;
		operator_cut = !operator_cut;
		if (operator_cut) {
			session->feed.gate.cut();
			session->feed.cover.setActive(true);
		} else {
			session->feed.gate.resume(os_gettime_ns());
		}
		cut->setChecked(operator_cut);
		cut->setText(operator_cut ? tr("Resume broadcast") : tr("Cut broadcast"));
		refresh();
	}
	void shutdown()
	{
		scene_renamed.Disconnect();
		cancelPreparation();
		setupWorker.waitForDone();
		QCoreApplication::removePostedEvents(this, QEvent::MetaCall);
		timer.stop();
		session.reset();
	}
	QSettings settings;
	void cancelPreparation()
	{
		if (state != RunState::preparing)
			return;
		++preparation;
		state = RunState::idle;
		setupWorker.clear();
		enableControls(true);
		status->setText(tr("Stream setup canceled."));
	}

	void refreshScenes()
	{
		QSignalBlocker block(cover);
		cover->clear();
		cover->addItem(tr("Black and silence"), QString());
		obs_frontend_source_list scenes{};
		obs_frontend_get_scenes(&scenes);
		for (size_t i = 0; i < scenes.sources.num; ++i) {
			auto *s = scenes.sources.array[i];
			cover->addItem(QString::fromUtf8(obs_source_get_name(s)),
				       QString::fromUtf8(obs_source_get_uuid(s)));
		}
		obs_frontend_source_list_free(&scenes);
		cover->setCurrentIndex(std::max(0, cover->findData(cover_uuid)));
	}

	void changingCollection()
	{
		cancelPreparation();
		if (session)
			session->feed.cover.invalidate();
	}
	QString cover_uuid;

private:
	int outputMode() const
	{
		return (stream->isChecked() ? Stream : 0) | (record->isChecked() ? Record : 0) |
		       (camera->isChecked() ? Camera : 0) | (monitor->isChecked() ? Monitor : 0);
	}
	static int streamTrack(config_t *profile)
	{
		const char *mode = profile ? config_get_string(profile, "Output", "Mode") : nullptr;
		return mode && strcmp(mode, "Advanced") == 0
			       ? std::clamp(int(config_get_int(profile, "AdvOut", "TrackIndex")), 1,
					    int(MAX_AUDIO_MIXES))
			       : 1;
	}
	void refreshDevice()
	{
		const char *name = nullptr, *id = nullptr;
		obs_get_audio_monitoring_device(&name, &id);
		QString destination = QString::fromUtf8(name);
		if (!obs_audio_monitoring_available())
			destination = tr("Unavailable");
		else if (id && strcmp(id, "default") == 0)
			destination = tr("System default");
		else if (destination.isEmpty())
			destination = tr("No device selected");
		const QString text = tr("Device: %1").arg(destination);
		if (text != device->text())
			device->setText(text);
	}
	QString startLabel() const
	{
		switch (outputMode()) {
		case Stream:
			return tr("Start protected stream");
		case Record:
			return tr("Start protected recording");
		case StreamAndRecord:
			return tr("Start protected stream and recording");
		case Camera:
			return tr("Start protected virtual camera");
		case Monitor:
			return tr("Start protected audio");
		default:
			return tr("Start protected outputs");
		}
	}
	void updateOptions()
	{
		const bool idle = state == RunState::idle;
		for (auto *box : {stream, record, camera, monitor})
			box->setEnabled(idle);
		prefix->setEnabled(idle && record->isChecked());
		delay->setEnabled(idle);
		cover->setEnabled(idle);
		if (idle) {
			start->setEnabled(outputMode() != 0);
			start->setText(startLabel());
		}
	}
	void enableControls(bool idle)
	{
		updateOptions();
		cut->setEnabled(!idle);
		cut->setChecked(false);
		cut->setText(tr("Cut broadcast"));
		start->setEnabled(!idle || outputMode() != 0);
		start->setChecked(state == RunState::running || state == RunState::stopping);
		start->setText(idle ? startLabel() : tr("Stop protected output"));
	}
	void begin()
	{
		if (obs_frontend_streaming_active() || obs_frontend_recording_active()) {
			status->setText(tr("Stop the regular OBS output before starting a protected session."));
			return;
		}
		const int outputs = outputMode();
		obs_service_t *service = (outputs & Stream) ? obs_frontend_get_streaming_service() : nullptr;
		if ((outputs & Stream) && !service) {
			status->setText(tr("Set up a streaming service in OBS Settings → Stream."));
			return;
		}
		QString path;
		if (outputs & Record) {
			char *configured = obs_frontend_get_current_record_output_path();
			QString folder = QString::fromUtf8(configured);
			bfree(configured);
			if (folder.isEmpty())
				folder = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
			if (folder.isEmpty() || !QDir().mkpath(folder)) {
				status->setText(tr("Choose a writable recording folder in OBS Settings → Output."));
				return;
			}
			const QString name = prefix->text().trimmed();
			static const QRegularExpression invalid(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])"));
			if (name.contains(invalid)) {
				status->setText(tr(
					"Use a filename prefix without path separators or reserved filename characters."));
				return;
			}
			const QString timestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss");
			path = QDir(folder).filePath((name.isEmpty() ? timestamp : name + " " + timestamp) + ".mp4");
		}
		config_t *profile = obs_frontend_get_profile_config();
		const int track = streamTrack(profile);
		int bitrate = 6000;
		if (profile) {
			int configuredBitrate = int(config_get_int(profile, "SimpleOutput", "VBitrate"));
			if (configuredBitrate >= 100 && configuredBitrate <= 100000)
				bitrate = configuredBitrate;
		}
		if (enhanced_enabled(profile, service)) {
			OBSService original = service;
			QString keyValue = QString::fromUtf8(
				obs_service_get_connect_info(service, OBS_SERVICE_CONNECT_INFO_STREAM_KEY));
			if (keyValue.isEmpty()) {
				QInputDialog input(this);
				input.setWindowTitle(tr("Twitch Enhanced Broadcasting"));
				input.setLabelText(tr(
					"OBS did not provide a stream key. Enter your Twitch key for this session."));
				input.setTextEchoMode(QLineEdit::Password);
				if (input.exec() != QDialog::Accepted || input.textValue().trimmed().isEmpty())
					return;
				keyValue = input.textValue().trimmed();
				if (obs_frontend_get_streaming_service() != original.Get() ||
				    obs_frontend_get_profile_config() != profile)
					return;
			}
			state = RunState::preparing;
			const auto attempt = ++preparation;
			enableControls(false);
			cut->setEnabled(false);
			start->setText(tr("Cancel setup"));
			status->setText(tr("Preparing Twitch Enhanced Broadcasting…"));
			setupWorker.setMaxThreadCount(1);
			prepare_enhanced(
				profile, service, keyValue, size_t(track - 1), setupWorker, this,
				[this, attempt, original, path, track, bitrate](std::shared_ptr<EnhancedPlan> plan,
										QString error) {
					if (attempt != preparation || state != RunState::preparing)
						return;
					state = RunState::idle;
					enableControls(true);
					if (!plan) {
						status->setText(error);
						return;
					}
					if (obs_frontend_streaming_active() || obs_frontend_recording_active() ||
					    obs_frontend_get_streaming_service() != original.Get()) {
						status->setText(tr(
							"OBS output settings changed. Start the protected session again."));
						return;
					}
					startSession(path, track, bitrate, original, plan.get());
				});
			return;
		}
		startSession(path, track, bitrate, service, nullptr);
	}
	void startSession(const QString &path, int track, int bitrate, obs_service_t *service, const EnhancedPlan *plan)
	{
		auto next = std::make_unique<BroadcastSession>();
		QString error;
		SessionOptions options;
		options.delay_ms = delay->currentData().toInt();
		options.track = size_t(track - 1);
		options.bitrate = bitrate;
		options.recording_path = path;
		options.cover_scene = cover->currentData().toString();
		options.virtual_camera = camera->isChecked();
		options.monitor_audio = monitor->isChecked();
		options.cover_sound = service || !path.isEmpty() || options.monitor_audio;
		if (!next->prepare(options, service, error, plan)) {
			status->setText(error);
			return;
		}
		session = std::move(next);
		state = RunState::running;
		operator_cut = false;
		failure.clear();
		enableControls(false);
		refresh();
	}
	void stop()
	{
		state = RunState::stopping;
		force_at = os_gettime_ns() + 5000000000ULL;
		start->setText(tr("Stop now"));
		cut->setChecked(true);
		cut->setEnabled(false);
		status->setText(tr("Finishing protected output…"));
		session->stop();
	}
	void forceStop()
	{
		if (!force_at)
			return;
		force_at = 0;
		start->setEnabled(false);
		status->setText(tr("Closing the remaining output…"));
		session->stop(true);
	}
	void refresh()
	{
		refreshDevice();
		if (!session)
			return;
		auto &s = *session;
		if (state == RunState::running && s.buffering) {
			if (!s.feed.bufferReady()) {
				status->setText(operator_cut ? tr("Filling safety delay · Cut active")
							     : tr("Filling safety delay before starting output…"));
				return;
			}
			if (!s.startOutputs(failure))
				stop();
		}
		if (state == RunState::running && s.hasCamera() && !s.cameraActive()) {
			failure = tr("Virtual camera stopped.");
			stop();
		}
		if (state == RunState::running && (s.recording.ended || s.streaming.ended)) {
			auto &dest = s.streaming.ended ? s.streaming : s.recording;
			const char *detail = obs_output_get_last_error(dest.output);
			failure = s.streaming.ended ? tr("Stream stopped") : tr("Recording stopped");
			failure +=
				tr(" (OBS code %1). ").arg(dest.code.load()) + QString::fromUtf8(detail ? detail : "");
			stop();
		}
		if (state == RunState::stopping) {
			if ((!s.recording.requested || s.recording.ended) &&
			    (!s.streaming.requested || s.streaming.ended) && !s.cameraActive()) {
				auto path = s.recording.requested ? s.path : QString();
				session.reset();
				state = RunState::idle;
				enableControls(true);
				if (path.isEmpty())
					status->setText(failure.isEmpty() ? tr("Protected output stopped.") : failure);
				else
					status->setText((failure.isEmpty() ? QString() : failure + "\n") +
							tr("Recording path: %1").arg(QDir::toNativeSeparators(path)));
			} else if (force_at && os_gettime_ns() >= force_at) {
				forceStop();
			}
			return;
		}
		if (s.waitingForRecording() && s.streaming.started &&
		    obs_output_get_total_frames(s.streaming.output) > 0) {
			if (!s.recording.start(tr("Could not start the protected recording."), failure)) {
				stop();
				return;
			}
		}
		const bool covered = operator_cut;
		const bool missing_cover = s.feed.cover.unavailable();
		const bool ready = s.feed.programReady();
		if (missing_cover || ready)
			s.feed.cover.setActive(false);
		const QString guard = s.waitingForRecording() ? tr("Waiting for stream before recording")
				      : covered               ? tr("Showing cover")
				      : !ready                ? tr("Filling safety delay")
							      : tr("Delayed program");
		QStringList destinations;
		if (s.streaming.requested)
			destinations << (s.streaming.started ? tr("Streaming") : tr("Stream connecting"));
		if (s.qualities)
			destinations << tr("Twitch Enhanced (%1 video tracks)").arg(s.qualities);
		if (s.recording.requested)
			destinations << tr("Recording");
		if (s.hasCamera())
			destinations << tr("Virtual camera");
		if (s.monitor.active())
			destinations << tr("Monitoring audio");
		auto warning = s.monitor.routingWarning();
		if (missing_cover) {
			if (!warning.isEmpty())
				warning += "\n";
			warning += tr("Cover scene unavailable. Cuts use black and silence.");
		}
		status->setText(destinations.join(" · ") + " · " + guard +
				(warning.isEmpty() ? QString() : "\n" + warning));
	}

	QComboBox *delay, *cover;
	QCheckBox *stream, *record, *camera, *monitor;
	QLineEdit *prefix;
	QPushButton *start, *cut;
	QLabel *device, *status;
	QTimer timer;
	OBSSignal scene_renamed;
	QString failure;
	RunState state = RunState::idle;
	uint64_t force_at = 0;
	bool operator_cut = false;
	uint64_t preparation = 0;
	QThreadPool setupWorker;
	std::unique_ptr<BroadcastSession> session;
};

QPointer<Panel> panel;
obs_hotkey_id key = OBS_INVALID_HOTKEY_ID;
void saveKey()
{
	if (!panel || key == OBS_INVALID_HOTKEY_ID)
		return;
	OBSDataArrayAutoRelease bindings = obs_hotkey_save(key);
	OBSDataAutoRelease data = obs_data_create();
	obs_data_set_array(data, "bindings", bindings);
	panel->settings.setValue("hotkey", QByteArray(obs_data_get_json(data)));
	panel->settings.sync();
}
void cleanup()
{
	saveKey();
	if (key != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(key);
		key = OBS_INVALID_HOTKEY_ID;
	}
	if (panel) {
		panel->shutdown();
		obs_frontend_remove_dock(dock_id);
		panel = nullptr;
	}
}
void event(obs_frontend_event type, void *)
{
	if (panel && type == OBS_FRONTEND_EVENT_PROFILE_CHANGING)
		panel->cancelPreparation();
	if (panel && type == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING)
		panel->changingCollection();
	if (panel && (type == OBS_FRONTEND_EVENT_FINISHED_LOADING || type == OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED ||
		      type == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED))
		panel->refreshScenes();
	if (type == OBS_FRONTEND_EVENT_EXIT || type == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN)
		cleanup();
}
void save(obs_data_t *data, bool saving, void *)
{
	if (!panel)
		return;
	if (saving) {
		obs_data_set_string(data, "broadcast-cut.cover-scene", panel->cover_uuid.toUtf8().constData());
		saveKey();
	} else {
		panel->cover_uuid = QString::fromUtf8(obs_data_get_string(data, "broadcast-cut.cover-scene"));
		panel->refreshScenes();
	}
}
}

extern "C" void broadcast_panel_load()
{
	if (!obs_frontend_get_main_window())
		return;
	char *file = obs_module_config_path("panel.ini");
	if (!file)
		return;
	QString path = QString::fromUtf8(file);
	bfree(file);
	const QDir configDir = QFileInfo(path).absoluteDir();
	QDir().mkpath(configDir.absolutePath());
	if (!QFile::exists(path)) {
		const QString previous = configDir.absoluteFilePath("../obs-broadcast-cut/panel.ini");
		if (QFile::exists(previous) && !QFile::copy(previous, path))
			blog(LOG_WARNING, "[broadcast-cut] Could not import previous panel settings");
	}
	panel = new Panel(path);
	if (!obs_frontend_add_dock_by_id(dock_id, obs_module_name(), panel)) {
		delete panel;
		return;
	}
	key = obs_hotkey_register_frontend(
		key_id, "Broadcast Cut: cut / resume protected feed",
		[](void *, obs_hotkey_id, obs_hotkey_t *, bool pressed) {
			if (pressed && panel)
				QMetaObject::invokeMethod(
					panel,
					[] {
						if (panel)
							panel->toggle();
					},
					Qt::AutoConnection);
		},
		nullptr);
	const auto stored = panel->settings.value("hotkey").toByteArray();
	if (!stored.isEmpty()) {
		OBSDataAutoRelease data = obs_data_create_from_json(stored.constData());
		if (data) {
			OBSDataArrayAutoRelease bindings = obs_data_get_array(data, "bindings");
			if (bindings)
				obs_hotkey_load(key, bindings);
		}
	}
	obs_frontend_add_event_callback(event, nullptr);
	obs_frontend_add_save_callback(save, nullptr);
}

extern "C" void broadcast_panel_unload()
{
	obs_frontend_remove_event_callback(event, nullptr);
	obs_frontend_remove_save_callback(save, nullptr);
	cleanup();
}
