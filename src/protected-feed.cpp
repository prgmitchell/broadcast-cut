/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "protected-feed.hpp"
#include <media-io/video-scaler.h>
#include <util/platform.h>
#include <media-io/video-frame.h>
#include <QImageReader>
#include <QPainter>
#include <algorithm>
#include <cstring>
#include <new>

namespace {
constexpr uint32_t rate = 48000;
constexpr uint64_t ns = 1000000000ULL;
constexpr uint64_t mib = 1024 * 1024;

void copy_rows(uint8_t *dst, size_t ds, const uint8_t *src, size_t ss, size_t bytes, size_t rows)
{
	if (ds == bytes && ss == bytes) {
		memcpy(dst, src, bytes * rows);
		return;
	}
	for (size_t i = 0; i < rows; ++i)
		memcpy(dst + i * ds, src + i * ss, bytes);
}

bool prepare_slate(const QString &path, const video_scale_info &format, std::vector<uint8_t> &slate, QString &error)
{
	const size_t y = size_t(format.width) * format.height;
	std::fill_n(slate.begin(), y, 16);
	std::fill(slate.begin() + y, slate.end(), 128);
	if (path.isEmpty())
		return true;
	QImageReader reader(path);
	reader.setAutoTransform(true);
	auto image = reader.read();
	if (image.isNull()) {
		error = QStringLiteral("Could not open the cover image. ") + reader.errorString();
		return false;
	}
	QImage surface(int(format.width), int(format.height), QImage::Format_RGBA8888);
	if (surface.isNull()) {
		error = QStringLiteral("Insufficient memory for the cover image.");
		return false;
	}
	surface.fill(Qt::black);
	QSize fit = image.size().scaled(surface.size(), Qt::KeepAspectRatio);
	QPainter painter(&surface);
	painter.setRenderHint(QPainter::SmoothPixmapTransform);
	painter.drawImage(
		QRect(QPoint((surface.width() - fit.width()) / 2, (surface.height() - fit.height()) / 2), fit), image);
	painter.end();
	auto rgba = format;
	rgba.format = VIDEO_FORMAT_RGBA;
	rgba.range = VIDEO_RANGE_FULL;
	video_scaler_t *scaler = nullptr;
	if (video_scaler_create(&scaler, &format, &rgba, VIDEO_SCALE_DEFAULT) != VIDEO_SCALER_SUCCESS) {
		error = QStringLiteral("Could not convert the cover image.");
		return false;
	}
	const uint8_t *src[MAX_AV_PLANES] = {surface.constBits()};
	uint32_t ss[MAX_AV_PLANES] = {uint32_t(surface.bytesPerLine())};
	uint8_t *dst[MAX_AV_PLANES] = {slate.data(), slate.data() + y, slate.data() + y + y / 4};
	uint32_t ds[MAX_AV_PLANES] = {format.width, format.width / 2, format.width / 2};
	const bool ok = video_scaler_scale(scaler, dst, ds, src, ss);
	video_scaler_destroy(scaler);
	if (!ok)
		error = QStringLiteral("Could not convert the cover image.");
	return ok;
}
}

extern "C" void broadcast_register_video()
{
	obs_source_info info{};
	info.id = "broadcast_cut_protected_video";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_ASYNC_VIDEO | OBS_SOURCE_CAP_DISABLED;
	info.get_name = [](void *) {
		return "Broadcast Cut protected video";
	};
	info.create = [](obs_data_t *, obs_source_t *s) -> void * {
		return s;
	};
	info.destroy = [](void *) {
	};
	obs_register_source(&info);
}

bool ProtectedFeed::openVideo(const SessionOptions &options, bool gpu_view, video_scale_info &conversion,
			      QString &error)
{
	if (obs_get_version() < MAKE_SEMANTIC_VERSION(31, 1, 2)) {
		error = QStringLiteral("Broadcast Cut requires OBS 31.1.2 or newer for private video output.");
		return false;
	}
	obs_video_info v{};
	if (!obs_get_video_info(&v) || !v.fps_den || !v.fps_num) {
		error = QStringLiteral("OBS program video must be available.");
		return false;
	}
	width = v.output_width;
	height = v.output_height;
	if (!width || !height || (width | height) % 2 || width > 16384 || height > 16384) {
		error = QStringLiteral("Choose an even OBS output width and height up to 16384 pixels.");
		return false;
	}
	frame_bytes = size_t(width) * height * 3 / 2;
	const uint64_t frame_count =
		(uint64_t(v.fps_num) * options.delay_ms + 1000ULL * v.fps_den - 1) / (1000ULL * v.fps_den) + 3;
	const uint64_t required = frame_count * (frame_bytes + sizeof(uint64_t)) + frame_bytes;
	const uint64_t required_mib = (required + mib - 1) / mib;
	const uint64_t available = os_get_sys_free_size();

	const uint64_t budget = std::min<uint64_t>(available ? available / 2 : 768 * mib, pixels.max_size());
	if (required > budget) {
		error = QStringLiteral("The delay buffer needs %1 MiB of RAM. Its current budget is %2 MiB. "
				       "Choose a shorter delay or lower the OBS output resolution or frame rate.")
				.arg(required_mib)
				.arg(budget / mib);
		return false;
	}
	slots = size_t(frame_count);
	try {
		pixels.resize(frame_bytes * slots);
		timestamps.resize(slots);
		slate.resize(frame_bytes);
	} catch (const std::bad_alloc &) {
		error = QStringLiteral("Could not allocate %1 MiB of RAM for the delay buffer.").arg(required_mib);
		return false;
	}
	conversion = {VIDEO_FORMAT_I420, width, height, VIDEO_RANGE_PARTIAL, VIDEO_CS_709};
	if (!prepare_slate(options.image, conversion, slate, error))
		return false;

	video_output_info vi{};
	vi.name = "Broadcast Cut Video";
	vi.format = conversion.format;
	vi.fps_num = v.fps_num;
	vi.fps_den = v.fps_den;
	vi.width = width;
	vi.height = height;
	vi.cache_size = 4;
	vi.colorspace = conversion.colorspace;
	vi.range = conversion.range;
	if (gpu_view) {
		view = obs_view_create();
		source = obs_source_create_private("broadcast_cut_protected_video", "Broadcast Cut Video", nullptr);
		if (view && source) {
			obs_source_set_async_unbuffered(source, true);
			obs_view_set_source(view, 0, source);
			v.base_width = width;
			v.base_height = height;
			v.output_format = VIDEO_FORMAT_NV12;
			v.colorspace = VIDEO_CS_709;
			v.range = VIDEO_RANGE_PARTIAL;
			v.gpu_conversion = true;
			video = obs_view_add2(view, &v);
			source_frame.format = VIDEO_FORMAT_I420;
			source_frame.width = width;
			source_frame.height = height;
			source_frame.linesize[0] = width;
			source_frame.linesize[1] = source_frame.linesize[2] = width / 2;
			video_format_get_parameters_for_format(VIDEO_CS_709, VIDEO_RANGE_PARTIAL, VIDEO_FORMAT_I420,
							       source_frame.color_matrix, source_frame.color_range_min,
							       source_frame.color_range_max);
		}
	} else {
		video_output_open(&video, &vi);
	}
	if (options.virtual_camera) {
		if (gpu_view) {
			vi.name = "Broadcast Cut Virtual Camera";
			video_output_open(&camera_video, &vi);
		} else {
			camera_video = video;
		}
	}
	if (!video || (options.virtual_camera && !camera_video)) {
		error = QStringLiteral("Could not create the protected video output.");
		return false;
	}
	return true;
}

bool ProtectedFeed::open(const SessionOptions &options, QString &error, bool with_video, bool gpu_view, int vod)
{
	if (options.delay_ms < safety_delays_ms.front() || options.delay_ms > safety_delays_ms.back() ||
	    options.track >= MAX_AUDIO_MIXES || !obs_get_audio()) {
		error = QStringLiteral("Check the safety delay and OBS program audio settings.");
		return false;
	}
	track = options.track;
	vod_track = vod;
	delay_ns = uint64_t(options.delay_ms) * 1000000;
	video_scale_info conversion{};
	if (with_video && !openVideo(options, gpu_view, conversion, error))
		return false;
	if (!cover_audio.open(options.cover_audio, options.loop_audio, rate, error))
		return false;
	audio_output_info ai{};
	ai.name = "Broadcast Cut Audio";
	ai.samples_per_sec = rate;
	ai.format = AUDIO_FORMAT_FLOAT_PLANAR;
	ai.speakers = SPEAKERS_STEREO;
	ai.input_callback = play_audio;
	ai.input_param = this;
	if (audio_output_open(&audio, &ai) != AUDIO_OUTPUT_SUCCESS) {
		error = QStringLiteral("Could not create the protected audio output.");
		return false;
	}
	audio_convert_info ac{rate, AUDIO_FORMAT_FLOAT_PLANAR, SPEAKERS_STEREO, false};
	gate.resume(os_gettime_ns());
	obs_add_raw_audio_callback(track, &ac, capture_audio, this);
	if (vod_track >= 0 && size_t(vod_track) != track)
		obs_add_raw_audio_callback(size_t(vod_track), &ac, capture_audio, this);
	if (video)
		obs_add_raw_video_callback(&conversion, capture_video, this);
	connected = true;
	return true;
}

ProtectedFeed::~ProtectedFeed()
{
	if (connected) {
		obs_remove_raw_audio_callback(track, capture_audio, this);
		if (vod_track >= 0 && size_t(vod_track) != track)
			obs_remove_raw_audio_callback(size_t(vod_track), capture_audio, this);
		if (video)
			obs_remove_raw_video_callback(capture_video, this);
	}
	if (audio)
		audio_output_close(audio);
	if (camera_video && camera_video != video)
		video_output_close(camera_video);
	if (view) {
		obs_view_remove(view);
		obs_view_set_source(view, 0, nullptr);
		obs_view_destroy(view);
	} else if (video) {
		video_output_close(video);
	}
	obs_source_release(source);
}

void ProtectedFeed::capture_video(void *data, video_data *frame)
{
	auto &f = *static_cast<ProtectedFeed *>(data);
	if (frame->timestamp <= f.last_video_ts)
		f.oldest = f.next = f.count = 0;
	f.last_video_ts = frame->timestamp;
	size_t pos = 0;
	for (size_t p = 0; p < 3; ++p) {
		const size_t w = p ? f.width / 2 : f.width, h = p ? f.height / 2 : f.height;
		copy_rows(f.pixels.data() + f.next * f.frame_bytes + pos, w, frame->data[p], frame->linesize[p], w, h);
		pos += w * h;
	}
	f.timestamps[f.next] = frame->timestamp;
	f.next = (f.next + 1) % f.slots;
	if (f.count == f.slots)
		f.oldest = f.next;
	else
		++f.count;
	const uint64_t target = frame->timestamp >= f.delay_ns ? frame->timestamp - f.delay_ns : 0;
	while (f.count > 1 && f.timestamps[(f.oldest + 1) % f.slots] <= target) {
		f.oldest = (f.oldest + 1) % f.slots;
		--f.count;
	}
	uint8_t *content = f.slate.data();
	if (f.timestamps[f.oldest] <= target && f.gate.allows(f.timestamps[f.oldest]))
		content = f.pixels.data() + f.oldest * f.frame_bytes;
	if (f.source) {
		const size_t y = size_t(f.width) * f.height;
		f.source_frame.data[0] = content;
		f.source_frame.data[1] = content + y;
		f.source_frame.data[2] = content + y + y / 4;
		f.source_frame.timestamp = frame->timestamp;
		obs_source_output_video(f.source, &f.source_frame);
		if (!f.camera_video)
			return;
	}
	f.writeVideo(f.camera_video ? f.camera_video : f.video, content, frame->timestamp);
}

void ProtectedFeed::finishCamera()
{
	if (camera_video)
		writeVideo(camera_video, slate.data(), os_gettime_ns());
}

void ProtectedFeed::writeVideo(video_t *target, const uint8_t *content, uint64_t timestamp)
{
	std::lock_guard<std::mutex> lock(video_mutex);
	video_frame out{};
	if (!video_output_lock_frame(target, &out, 1, timestamp))
		return;
	for (size_t p = 0; p < 3; ++p) {
		const size_t w = p ? width / 2 : width, h = p ? height / 2 : height;
		copy_rows(out.data[p], out.linesize[p], content, w, w, h);
		content += w * h;
	}
	video_output_unlock_frame(target);
}

void ProtectedFeed::capture_audio(void *data, size_t mix, audio_data *chunk)
{
	auto &f = *static_cast<ProtectedFeed *>(data);
	std::lock_guard<std::mutex> lock(f.audio_mutex);
	auto &queue = f.blocks[mix == f.track ? 0 : 1];
	if (!queue.empty() && chunk->timestamp < queue.back().timestamp)
		queue.clear();
	for (uint32_t offset = 0; offset < chunk->frames;) {
		const uint32_t len = std::min<uint32_t>(AUDIO_OUTPUT_FRAMES, chunk->frames - offset);
		queue.emplace_back();
		auto &b = queue.back();
		b.timestamp = chunk->timestamp + audio_frames_to_ns(rate, offset);
		b.frames = len;
		for (size_t c = 0; c < 2; ++c)
			memcpy(b.planes[c], reinterpret_cast<const float *>(chunk->data[c]) + offset,
			       len * sizeof(float));
		offset += len;
	}

	while (queue.size() > 2 && queue.front().timestamp + f.delay_ns + ns < queue.back().timestamp)
		queue.pop_front();
}

bool ProtectedFeed::play_audio(void *data, uint64_t start, uint64_t, uint64_t *ts, uint32_t mixes,
			       audio_output_data *out)
{
	auto &f = *static_cast<ProtectedFeed *>(data);
	*ts = start;
	if (start < f.delay_ns)
		return true;
	uint64_t target = start - f.delay_ns;
	if (!f.gate.allows(target)) {
		f.cover_audio.render(mixes, out);
		return true;
	}
	std::lock_guard<std::mutex> lock(f.audio_mutex);
	for (size_t mix = 0; mix < 2; ++mix) {
		if (!(mixes & (1u << mix)))
			continue;
		auto &queue = f.blocks[mix == 1 && f.vod_track == int(f.track) ? 0 : mix];
		while (!queue.empty() &&
		       queue.front().timestamp + audio_frames_to_ns(rate, queue.front().frames) <= target)
			queue.pop_front();

		for (const auto &b : queue) {
			const int64_t diff = int64_t(b.timestamp) - int64_t(target);
			const int64_t offset = (diff * rate + (diff < 0 ? -500000000LL : 500000000LL)) / 1000000000LL;
			if (offset >= AUDIO_OUTPUT_FRAMES)
				break;
			const int from = int(std::max<int64_t>(0, -offset));
			const int to = int(std::max<int64_t>(0, offset));
			int n = std::min<int>(int(b.frames) - from, AUDIO_OUTPUT_FRAMES - to);
			if (n <= 0 || !f.gate.allows(b.timestamp + audio_frames_to_ns(rate, from)))
				continue;
			for (size_t c = 0; c < 2; ++c)
				memcpy(out[mix].data[c] + to, b.planes[c] + from, size_t(n) * sizeof(float));
		}
	}
	return true;
}
