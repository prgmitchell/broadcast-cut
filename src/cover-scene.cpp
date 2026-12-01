/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "cover-scene.hpp"
#include <graphics/vec4.h>
#include <util/platform.h>
#include <algorithm>
#include <new>

bool CoverScene::open(const QString &uuid, const video_scale_info *format, uint32_t audio_rate, size_t live_track,
		      int vod_track, QString &error)
{
	if (uuid.isEmpty())
		return true;
	const auto id = uuid.toUtf8();
	OBSSourceAutoRelease scene = obs_get_source_by_uuid(id.constData());
	if (!scene || !obs_scene_from_source(scene) || obs_source_removed(scene)) {
		error = QStringLiteral("The cover scene is unavailable. Choose a scene or Black and silence.");
		return false;
	}
	selected = OBSGetWeakRef(scene);
	if (format) {
		width = format->width;
		height = format->height;
		obs_enter_graphics();
		render = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
		for (auto &surface : surfaces)
			surface = gs_stagesurface_create(width, height, GS_BGRA);
		obs_leave_graphics();
		video_scale_info bgra{VIDEO_FORMAT_BGRA, width, height, VIDEO_RANGE_FULL, VIDEO_CS_709};
		if (!render || !surfaces[0] || !surfaces[1] ||
		    video_scaler_create(&scaler, format, &bgra, VIDEO_SCALE_DEFAULT) != VIDEO_SCALER_SUCCESS) {
			error = QStringLiteral("Could not open the cover scene video.");
			return false;
		}
		try {
			frame.resize(size_t(width) * height * 3 / 2);
			delivered.resize(frame.size());
		} catch (const std::bad_alloc &) {
			error = QStringLiteral("Could not allocate the cover scene frame.");
			return false;
		}
	}
	if (audio_rate) {
		const auto *info = audio_output_get_info(obs_get_audio());
		channels = get_audio_channels(info->speakers);
		sample_rate = info->samples_per_sec;
		track = live_track;
		vod = vod_track;
		const resample_info in{info->samples_per_sec, AUDIO_FORMAT_FLOAT_PLANAR, info->speakers};
		const resample_info out{audio_rate, AUDIO_FORMAT_FLOAT, SPEAKERS_STEREO};
		for (size_t i = 0; i < (vod >= 0 ? 2u : 1u); ++i) {
			audio[i].resampler = audio_resampler_create(&out, &in);
			if (!audio[i].resampler) {
				error = QStringLiteral("Could not convert the cover scene audio to stereo.");
				return false;
			}
		}
	}
	setActive(true);
	return true;
}

void CoverScene::setActive(bool enabled)
{
	if (!selected || enabled == bool(active_since.load()))
		return;
	if (enabled) {
		if (invalidated)
			return;
		active_scene = obs_weak_source_get_source(selected);
		if (!active_scene || obs_source_removed(active_scene)) {
			active_scene = nullptr;
			return;
		}
		obs_source_inc_active(active_scene);
		active_since.store(os_gettime_ns());
		if (audio[0].resampler) {
			obs_add_raw_audio_callback(track, nullptr, captureAudio, this);
			if (vod >= 0 && size_t(vod) != track)
				obs_add_raw_audio_callback(size_t(vod), nullptr, captureAudio, this);
		}
		if (render)
			obs_add_main_rendered_callback(captureVideo, this);
	} else {
		active_since.store(0);
		if (render)
			obs_remove_main_rendered_callback(captureVideo, this);
		if (audio[0].resampler) {
			obs_remove_raw_audio_callback(track, captureAudio, this);
			if (vod >= 0 && size_t(vod) != track)
				obs_remove_raw_audio_callback(size_t(vod), captureAudio, this);
		}
		staged_ts = 0;
		obs_source_dec_active(active_scene);
		active_scene = nullptr;
		std::lock_guard<std::mutex> lock(audio_mutex);
		for (auto &mix : audio)
			deque_pop_front(&mix.samples, nullptr, mix.samples.size);
	}
}

bool CoverScene::unavailable() const
{
	if (!selected)
		return false;
	OBSSourceAutoRelease scene = obs_weak_source_get_source(selected);
	return invalidated || !scene || obs_source_removed(scene);
}

void CoverScene::invalidate()
{
	setActive(false);
	invalidated = true;
}

void CoverScene::captureVideo(void *param)
{
	auto &c = *static_cast<CoverScene *>(param);
	const auto ts = obs_get_video_frame_time();
	const auto since = c.active_since.load();
	if (!since || ts < since || ts == c.staged_ts || obs_source_removed(c.active_scene))
		return;
	gs_texrender_reset(c.render);
	if (!gs_texrender_begin(c.render, c.width, c.height))
		return;
	struct vec4 black{};
	black.w = 1.0f;
	gs_clear(GS_CLEAR_COLOR, &black, 0, 0);
	gs_ortho(0.0f, float(obs_source_get_width(c.active_scene)), 0.0f, float(obs_source_get_height(c.active_scene)),
		 -100.0f, 100.0f);
	gs_blend_state_push();
	gs_reset_blend_state();
	obs_source_video_render(c.active_scene);
	gs_blend_state_pop();
	gs_texrender_end(c.render);
	gs_stage_texture(c.surfaces[c.next_surface], gs_texrender_get_texture(c.render));
	c.next_surface ^= 1;
	auto *previous = c.surfaces[c.next_surface];
	uint8_t *pixels = nullptr;
	uint32_t stride = 0;
	if (c.staged_ts >= since && gs_stagesurface_map(previous, &pixels, &stride)) {
		const size_t y = size_t(c.width) * c.height;
		const uint8_t *in[MAX_AV_PLANES] = {pixels};
		uint32_t in_stride[MAX_AV_PLANES] = {stride};
		uint32_t out_stride[MAX_AV_PLANES] = {c.width, c.width / 2, c.width / 2};
		{
			std::lock_guard<std::mutex> lock(c.frame_mutex);
			uint8_t *out[MAX_AV_PLANES] = {c.frame.data(), c.frame.data() + y, c.frame.data() + y + y / 4};
			if (video_scaler_scale(c.scaler, out, out_stride, in, in_stride))
				c.frame_ts = c.staged_ts;
		}
		gs_stagesurface_unmap(previous);
	}
	c.staged_ts = ts;
}

uint8_t *CoverScene::videoFrame()
{
	const auto since = active_since.load();
	if (!since)
		return nullptr;
	OBSSourceAutoRelease scene = obs_weak_source_get_source(selected);
	if (!scene || obs_source_removed(scene))
		return nullptr;
	std::lock_guard<std::mutex> lock(frame_mutex);
	if (frame_ts > delivered_ts) {
		delivered.swap(frame);
		std::swap(delivered_ts, frame_ts);
	}
	return delivered_ts >= since ? delivered.data() : nullptr;
}

namespace {
struct SceneMix {
	size_t track, channels;
	uint64_t end;
	std::vector<obs_source_t *> visited;
	float planes[MAX_AUDIO_CHANNELS][AUDIO_OUTPUT_FRAMES]{};

	void add(obs_source_t *source, float gain)
	{
		if (obs_source_removed(source) || obs_source_muted(source))
			return;
		if (auto *nested = obs_group_or_scene_from_source(source)) {
			struct Branch {
				SceneMix &mix;
				float gain;
			} branch{*this, gain * obs_source_get_volume(source)};
			obs_scene_enum_items(
				nested,
				[](obs_scene_t *, obs_sceneitem_t *item, void *p) {
					auto &b = *static_cast<Branch *>(p);
					if (obs_sceneitem_visible(item))
						b.mix.add(obs_sceneitem_get_source(item), b.gain);
					return true;
				},
				&branch);
			return;
		}
		if (!(obs_source_get_audio_mixers(source) & (1u << track)) || obs_source_audio_pending(source) ||
		    obs_source_get_audio_timestamp(source) > end + 1 ||
		    std::find(visited.begin(), visited.end(), source) != visited.end())
			return;
		visited.push_back(source);
		obs_source_audio_mix mix{};
		obs_source_get_audio_mix(source, &mix);
		for (size_t ch = 0; ch < channels; ++ch) {
			const float *in = mix.output[track].data[ch];
			if (in)
				for (size_t f = 0; f < AUDIO_OUTPUT_FRAMES; ++f)
					planes[ch][f] += in[f] * gain;
		}
	}
};
}

void CoverScene::captureAudio(void *param, size_t track, audio_data *chunk)
{
	auto &c = *static_cast<CoverScene *>(param);
	const auto since = c.active_since.load();
	auto &mix = c.audio[track == c.track ? 0 : 1];
	if (!since || chunk->timestamp < since || obs_source_removed(c.active_scene))
		return;
	SceneMix sum{track, c.channels, chunk->timestamp + audio_frames_to_ns(c.sample_rate, chunk->frames), {}};
	sum.add(c.active_scene, 1.0f);
	const uint8_t *planes[MAX_AV_PLANES]{};
	for (size_t ch = 0; ch < c.channels; ++ch)
		planes[ch] = reinterpret_cast<const uint8_t *>(sum.planes[ch]);
	uint8_t *converted[MAX_AV_PLANES]{};
	uint32_t frames = 0;
	uint64_t offset = 0;
	std::lock_guard<std::mutex> lock(c.audio_mutex);
	if (c.active_since.load() != since ||
	    !audio_resampler_resample(mix.resampler, converted, &frames, &offset, planes, AUDIO_OUTPUT_FRAMES))
		return;
	const size_t bytes = size_t(frames) * 2 * sizeof(float);
	if (bytes)
		deque_push_back(&mix.samples, converted[0], bytes);
	const size_t limit = 4 * AUDIO_OUTPUT_FRAMES * 2 * sizeof(float);
	if (mix.samples.size > limit)
		deque_pop_front(&mix.samples, nullptr, mix.samples.size - limit);
}

void CoverScene::renderAudio(uint32_t mixes, audio_output_data *out)
{
	if (!active_since.load())
		return;
	OBSSourceAutoRelease scene = obs_weak_source_get_source(selected);
	if (!scene || obs_source_removed(scene))
		return;
	std::lock_guard<std::mutex> lock(audio_mutex);
	for (size_t i = 0; i < 2; ++i) {
		if (!(mixes & (1u << i)))
			continue;
		float stereo[AUDIO_OUTPUT_FRAMES][2];
		const size_t n = std::min<size_t>(AUDIO_OUTPUT_FRAMES, audio[i].samples.size / sizeof(stereo[0]));
		deque_pop_front(&audio[i].samples, stereo, n * sizeof(stereo[0]));
		for (size_t f = 0; f < n; ++f) {
			out[i].data[0][f] = stereo[f][0];
			out[i].data[1][f] = stereo[f][1];
		}
	}
}

CoverScene::~CoverScene()
{
	setActive(false);
	if (render || surfaces[0] || surfaces[1]) {
		obs_enter_graphics();
		gs_texrender_destroy(render);
		for (auto *surface : surfaces)
			gs_stagesurface_destroy(surface);
		obs_leave_graphics();
	}
	video_scaler_destroy(scaler);
	for (auto &mix : audio) {
		audio_resampler_destroy(mix.resampler);
		deque_free(&mix.samples);
	}
}
