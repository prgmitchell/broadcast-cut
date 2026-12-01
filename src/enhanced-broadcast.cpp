/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "enhanced-broadcast.hpp"
#include "golive/system-info.hpp"
#include <curl/curl.h>
#include <QCoreApplication>
#include <QUrlQuery>
#include <algorithm>
#include <cstring>

namespace {
using namespace GoLiveApi;
constexpr qsizetype max_config = 1024 * 1024;

bool custom_service(obs_service_t *service)
{
	return strcmp(obs_service_get_id(service), "rtmp_custom") == 0;
}

QByteArray request_body(config_t *profile, const QString &key, bool vod)
{
	GoLiveApi::PostData data{};
	data.service = "IVS";
	data.schema_version = "2025-01-25";
	data.authentication = key.toStdString();
	data.client.name = "obs-studio";
	data.client.version = obs_get_version_string();
	system_info(data.capabilities);
	const char *id;
	for (size_t i = 0; obs_enum_encoder_types(i, &id); ++i) {
		const char *codec = obs_get_encoder_codec(id);
		if (!codec || obs_get_encoder_type(id) != OBS_ENCODER_VIDEO)
			continue;
		if (!strcmp(codec, "h264") || !strcmp(codec, "av1"))
			data.client.supported_codecs.insert(codec);
		else if (!strcmp(codec, "hevc"))
			data.client.supported_codecs.insert("h265");
	}
	obs_video_info v{};
	if (!obs_get_video_info(&v))
		return {};
	auto &p = data.preferences;
	p.composition_gpu_index = v.adapter;
	p.canvases.push_back(
		{v.output_width, v.output_height, v.output_width, v.output_height, {v.fps_num, v.fps_den}});
	p.audio_channels = 2;
	p.audio_samples_per_sec = 48000;
	obs_audio_info2 a{};
	if (obs_get_audio_info2(&a)) {
		p.audio_max_buffering_ms = a.max_buffering_ms;
		p.audio_fixed_buffering = a.fixed_buffering;
	}
	p.vod_track_audio = vod;
	if (!config_get_bool(profile, "Stream1", "MultitrackVideoMaximumVideoTracksAuto"))
		p.maximum_video_tracks =
			std::clamp<int64_t>(config_get_int(profile, "Stream1", "MultitrackVideoMaximumVideoTracks"), 1,
					    MAX_OUTPUT_VIDEO_ENCODERS);
	if (!config_get_bool(profile, "Stream1", "MultitrackVideoMaximumAggregateBitrateAuto"))
		p.maximum_aggregate_bitrate =
			config_get_uint(profile, "Stream1", "MultitrackVideoMaximumAggregateBitrate");
	return QByteArray::fromStdString(json(data).dump(-1, ' ', false, json::error_handler_t::replace));
}

bool set_vaapi_profile(const std::string &id, obs_data_t *settings)
{
	const QString name = QString::fromUtf8(obs_data_get_string(settings, "profile")).remove(' ');
	if (id.find("vaapi") == std::string::npos || name.isEmpty())
		return true;
	std::unique_ptr<obs_properties_t, decltype(&obs_properties_destroy)> props(
		obs_get_encoder_properties(id.c_str()), obs_properties_destroy);
	auto *profiles = props ? obs_properties_get(props.get(), "profile") : nullptr;
	if (!profiles || obs_property_get_type(profiles) != OBS_PROPERTY_LIST ||
	    obs_property_list_format(profiles) != OBS_COMBO_FORMAT_INT)
		return false;
	for (size_t i = 0; i < obs_property_list_item_count(profiles); ++i) {
		const QString label = QString::fromUtf8(obs_property_list_item_name(profiles, i)).remove(' ');
		if (label.compare(name, Qt::CaseInsensitive) == 0) {
			obs_data_set_int(settings, "profile", obs_property_list_item_int(profiles, i));
			return true;
		}
	}
	return false;
}

obs_service_t *create_ingest(const Config &config, QString key, const QString &server)
{
	const bool automatic = server.isEmpty() || server.startsWith("auto");
	QUrl url;
	const auto originalQuery = QUrlQuery(QUrl(key)).queryItems();
	for (const auto &ep : config.ingest_endpoints) {
		const auto proto = QString::fromStdString(ep.protocol).toLower();
		if (proto != "rtmp" && proto != "rtmps")
			continue;
		if (automatic && !server.isEmpty() &&
		    (proto == "rtmps") != server.contains("rtmps", Qt::CaseInsensitive))
			continue;
		auto target = QString::fromStdString(ep.url_template);
		target.replace("/{stream_key}", "");
		url = QUrl(target);
		if (ep.authentication && !ep.authentication->empty())
			key = QString::fromStdString(*ep.authentication);
		break;
	}
	if (!automatic)
		url = QUrl(server);
	if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "rtmps" && url.scheme() != "rtmp") ||
	    key.isEmpty())
		return nullptr;
	QUrl auth(key);
	QUrlQuery query(auth);
	for (const auto &item : originalQuery)
		if (!query.hasQueryItem(item.first))
			query.addQueryItem(item.first, item.second);
	for (const auto &item : QUrlQuery(url).queryItems())
		if (!query.hasQueryItem(item.first))
			query.addQueryItem(item.first, item.second);
	if (!config.meta.config_id.empty()) {
		query.removeAllQueryItems("clientConfigId");
		query.addQueryItem("clientConfigId", QString::fromStdString(config.meta.config_id));
	}
	auth.setQuery(query);
	url.setQuery(QString());
	OBSDataAutoRelease settings = obs_data_create();
	obs_data_set_string(settings, "server", url.toEncoded().constData());
	obs_data_set_string(settings, "key", auth.toEncoded().constData());
	return obs_service_create_private("rtmp_custom", "Broadcast Cut Enhanced", settings);
}

void finish_plan(const QByteArray &bytes, const QString &key, const QString &server, int vod, const PlanResult &done)
{
	auto plan = std::make_shared<EnhancedPlan>();
	try {
		plan->config = json::parse(bytes.constData(), bytes.constData() + bytes.size()).get<Config>();
	} catch (const json::exception &) {
		return done(nullptr, "The Enhanced Broadcasting configuration is invalid.");
	}
	auto &cfg = plan->config;
	if (cfg.status && cfg.status->result != StatusResult::Success)
		return done(nullptr, "Twitch did not approve the Enhanced Broadcasting configuration.");
	if (cfg.encoder_configurations.empty() || cfg.encoder_configurations.size() > MAX_OUTPUT_VIDEO_ENCODERS ||
	    cfg.audio_configurations.live.empty() ||
	    (vod >= 0 && (!cfg.audio_configurations.vod || cfg.audio_configurations.vod->empty())) ||
	    cfg.audio_configurations.live.size() + (vod >= 0 ? cfg.audio_configurations.vod->size() : 0) >
		    MAX_OUTPUT_AUDIO_ENCODERS)
		return done(nullptr, "Missing or unsupported Enhanced Broadcasting tracks.");
	plan->service = create_ingest(cfg, key, server);
	if (!plan->service)
		return done(nullptr, "No compatible Twitch ingest server or stream key was supplied.");
	plan->vod_track = vod;
	done(std::move(plan), {});
}
}

bool enhanced_enabled(config_t *profile, obs_service_t *service)
{
	if (!profile || !service || !config_get_bool(profile, "Stream1", "EnableMultitrackVideo"))
		return false;
	OBSDataAutoRelease settings = obs_service_get_settings(service);
	return QString::fromUtf8(obs_data_get_string(settings, "service")).compare("Twitch", Qt::CaseInsensitive) ==
		       0 ||
	       (custom_service(service) && config_get_bool(profile, "Stream1", "MultitrackVideoConfigOverrideEnabled"));
}

void prepare_enhanced(config_t *profile, obs_service_t *service, QString key, size_t live_track, QThreadPool &worker,
		      QObject *context, PlanResult done)
{
	OBSDataAutoRelease settings = obs_service_get_settings(service);
	if (key.isEmpty())
		return done(
			nullptr,
			"Enter your Twitch stream key in OBS Settings → Stream so the dock can request Enhanced Broadcasting.");
	if (obs_data_get_bool(settings, "bwtest")) {
		QUrl k(key);
		QUrlQuery q(k);
		if (!q.hasQueryItem("bandwidthtest"))
			q.addQueryItem("bandwidthtest", "true");
		k.setQuery(q);
		key = k.toString();
	}
	const char *extra = config_get_string(profile, "Stream1", "MultitrackExtraCanvas");
	if (extra && *extra)
		return done(
			nullptr,
			"Select only the main canvas in Enhanced Broadcasting settings to protect the whole program.");
	const QString server = QString::fromUtf8(obs_data_get_string(settings, "server"));
	const bool advanced = QString::fromUtf8(config_get_string(profile, "Output", "Mode"))
				      .compare("Advanced", Qt::CaseInsensitive) == 0;
	int vod = -1;
	if (advanced && config_get_bool(profile, "AdvOut", "VodTrackEnabled")) {
		const int idx = int(config_get_int(profile, "AdvOut", "VodTrackIndex")) - 1;
		if (idx >= 0 && idx < int(MAX_AUDIO_MIXES) && size_t(idx) != live_track)
			vod = idx;
	} else if (!advanced && config_get_bool(profile, "SimpleOutput", "UseAdvanced") &&
		   config_get_bool(profile, "SimpleOutput", "VodTrackEnabled")) {
		vod = 1;
	}
	if (custom_service(service)) {
		const char *value = config_get_string(profile, "Stream1", "MultitrackVideoConfigOverride");
		OBSDataAutoRelease wrapper = value ? obs_data_create_from_json(value) : nullptr;
		const QByteArray bytes = wrapper ? obs_data_get_string(wrapper, "text") : "";
		return finish_plan(bytes, key, server, vod, done);
	}
	QUrl endpoint(QString::fromUtf8(obs_data_get_string(settings, "multitrack_video_configuration_url")));
	const QStringList args = QCoreApplication::arguments();
	const int overrideIndex = args.indexOf("--config-url");
	bool localOverride = false;
	if (overrideIndex >= 0 && overrideIndex + 1 < args.size()) {
		endpoint = QUrl(args.at(overrideIndex + 1));
#ifdef BROADCAST_CUT_ALLOW_LOCAL_CONFIG
		localOverride = (endpoint.host() == "127.0.0.1" || endpoint.host() == "::1") &&
				(endpoint.scheme() == "http" || endpoint.scheme() == "https");
#endif
	}
	if (!endpoint.userInfo().isEmpty() ||
	    (!localOverride && (endpoint.scheme() != "https" || !endpoint.host().endsWith(".twitch.tv"))))
		return done(nullptr,
			    "The Twitch service has no trusted Go Live configuration URL. Update OBS's service list.");
	const QByteArray body = request_body(profile, key, vod >= 0);
	if (body.isEmpty())
		return done(nullptr, "OBS program video is unavailable.");
	worker.start([url = endpoint.toEncoded(), body, context, done = std::move(done), key, server, vod] {
		QByteArray bytes;
		long code = 0;
		CURLcode result = CURLE_FAILED_INIT;
		std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
		std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
			curl_slist_append(nullptr, "Content-Type: application/json"), curl_slist_free_all);
		if (curl && headers) {
			curl_easy_setopt(curl.get(), CURLOPT_URL, url.constData());
			curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.constData());
			curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
			curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 10L);
#ifdef _WIN32
			curl_easy_setopt(curl.get(), CURLOPT_SSL_OPTIONS, long(CURLSSLOPT_NATIVE_CA));
#endif
			curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &bytes);
			curl_easy_setopt(
				curl.get(), CURLOPT_WRITEFUNCTION,
				+[](char *data, size_t size, size_t count, void *param) -> size_t {
					auto &buffer = *static_cast<QByteArray *>(param);
					if (!size || count > size_t(max_config - buffer.size()) / size)
						return 0;
					buffer.append(data, qsizetype(size * count));
					return size * count;
				});
			result = curl_easy_perform(curl.get());
			curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &code);
		}
		QMetaObject::invokeMethod(
			context,
			[=] {
				if (result != CURLE_OK || code != 200)
					return done(
						nullptr,
						QStringLiteral(
							"Could not obtain Twitch's Enhanced Broadcasting configuration (HTTP %1, %2).")
							.arg(code)
							.arg(QString::fromLatin1(curl_easy_strerror(result))));
				finish_plan(bytes, key, server, vod, done);
			},
			Qt::QueuedConnection);
	});
}

bool EnhancedEncoders::attach(const EnhancedPlan &plan, video_t *video, audio_t *audio, obs_output_t *stream,
			      obs_output_t *recording, QString &error)
{
	const auto &cfg = plan.config;
	const auto &info = *video_output_get_info(video);
	group.reset(obs_encoder_group_create());
	if (!group) {
		error = "Could not create the Enhanced Broadcasting encoder group.";
		return false;
	}
	for (const auto &quality : cfg.encoder_configurations) {
		const size_t index = videos.size();
		error = QStringLiteral("Cannot configure Twitch quality %1 (%2, %3×%4).")
				.arg(index + 1)
				.arg(QString::fromStdString(quality.type))
				.arg(quality.width)
				.arg(quality.height);

		if (obs_get_encoder_type(quality.type.c_str()) != OBS_ENCODER_VIDEO || quality.canvas_index != 0 ||
		    quality.width < 2 || quality.height < 2 || quality.width > 16384 || quality.height > 16384 ||
		    ((quality.width | quality.height) & 1) || quality.colorspace == VIDEO_CS_2100_PQ ||
		    quality.colorspace == VIDEO_CS_2100_HLG)
			return false;
		OBSDataAutoRelease settings = quality.settings.is_object()
						      ? obs_data_create_from_json(quality.settings.dump().c_str())
						      : obs_data_create();
		if (!set_vaapi_profile(quality.type, settings))
			return false;
		obs_data_set_bool(settings, "disable_scenecut", true);
		auto name = QStringLiteral("Broadcast Cut quality %1").arg(index + 1).toUtf8();
		OBSEncoderAutoRelease encoder =
			obs_video_encoder_create(quality.type.c_str(), name.constData(), settings, nullptr);
		if (!encoder)
			return false;
		obs_encoder_set_video(encoder, video);
		obs_encoder_set_scaled_size(encoder, quality.width, quality.height);
		obs_encoder_set_gpu_scale_type(encoder, quality.gpu_scale_type.value_or(OBS_SCALE_BICUBIC));
		obs_encoder_set_preferred_video_format(encoder, quality.format.value_or(VIDEO_FORMAT_NV12));
		obs_encoder_set_preferred_color_space(encoder, quality.colorspace.value_or(VIDEO_CS_709));
		obs_encoder_set_preferred_range(encoder, quality.range.value_or(VIDEO_RANGE_PARTIAL));
		if (quality.framerate) {
			auto fps = *quality.framerate;
			if (!fps.numerator || !fps.denominator)
				return false;
			const uint64_t divisor =
				(uint64_t(info.fps_num) * fps.denominator) / (uint64_t(info.fps_den) * fps.numerator);
			if (divisor > UINT32_MAX)
				return false;
			obs_encoder_set_frame_rate_divisor(encoder, uint32_t(std::max<uint64_t>(1, divisor)));
		}
		if (!obs_encoder_set_group(encoder, group.get()))
			return false;
		obs_output_set_video_encoder2(stream, encoder, index);
		if (obs_output_get_video_encoder2(stream, index) != encoder.Get())
			return false;
		if (recording && index == 0)
			obs_output_set_video_encoder(recording, encoder);
		videos.emplace_back(std::move(encoder));
	}
	auto attach_audio = [&](const auto &configs, size_t mix) {
		for (const auto &track : configs) {
			if (!obs_get_encoder_codec("ffmpeg_aac") ||
			    QString::fromStdString(track.codec).compare("aac", Qt::CaseInsensitive) != 0 ||
			    track.channels != 2)
				return false;
			OBSDataAutoRelease settings = track.settings.is_object()
							      ? obs_data_create_from_json(track.settings.dump().c_str())
							      : obs_data_create();
			auto name = QStringLiteral("Broadcast Cut audio %1").arg(audios.size() + 1).toUtf8();
			OBSEncoderAutoRelease encoder =
				obs_audio_encoder_create("ffmpeg_aac", name.constData(), settings, mix, nullptr);
			if (!encoder)
				return false;
			obs_encoder_set_audio(encoder, audio);
			obs_output_set_audio_encoder(stream, encoder, audios.size());
			if (obs_output_get_audio_encoder(stream, audios.size()) != encoder.Get())
				return false;
			if (recording && audios.empty())
				obs_output_set_audio_encoder(recording, encoder, 0);
			audios.emplace_back(std::move(encoder));
		}
		return true;
	};
	error = "Could not configure Twitch's protected stereo AAC tracks.";
	if (!attach_audio(cfg.audio_configurations.live, 0) ||
	    (plan.vod_track >= 0 && !attach_audio(*cfg.audio_configurations.vod, 1)))
		return false;
	obs_output_set_service(stream, plan.service);
	error.clear();
	return true;
}
