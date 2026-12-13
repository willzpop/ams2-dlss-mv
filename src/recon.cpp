// ams2-camera recon add-on for ReShade 6.8 (AMS2, D3D11).
//
// Records what the game does during two consecutive frames: every constant
// buffer write (Map/Unmap and UpdateSubresource), constant buffer binds, render
// target / depth binds, viewports, depth clears, pipeline binds and draws.
// The capture is written to <game>\ams2-dlss-mv\snap_NNN.bin and analysed
// offline (tools\analyse_snap.py) to find the camera matrices.
//
// Ctrl+Shift+M takes a capture. One is also taken automatically every 60 s
// (at most 5) in case the hotkey is missed.

#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "reshade.hpp"

using namespace reshade::api;

extern "C" __declspec(dllexport) const char *NAME = "AMS2 Camera Recon";
extern "C" __declspec(dllexport) const char *DESCRIPTION = "Captures AMS2 constant buffer writes to find the camera matrices (Ctrl+Shift+M).";

namespace
{
std::mutex g_lock;
std::wstring g_dir;
FILE *g_log = nullptr;

enum rec : uint32_t
{
	R_CB_WRITE = 1,   // u64 res, u32 offset, u32 size, bytes
	R_BIND_CB = 2,    // u32 stages, u32 param, u32 binding, u32 count, {u64 res, u64 off, u64 size}*count
	R_BIND_RTDS = 3,  // u32 count, u64 rtv_res*count, u64 dsv_res
	R_VIEWPORTS = 4,  // u32 first, u32 count, {f32 x,y,w,h,minz,maxz}*count
	R_DRAW = 5,       // u32 kind (0 draw,1 indexed,2 indirect), u32 count, u32 instances
	R_CLEAR_DS = 6,   // u64 res, f32 depth (NaN = not cleared), u32 stencil (~0 = not cleared)
	R_PRESENT = 7,    // u32 frame
	R_PIPELINE = 8,   // u32 stages, u64 pipeline
	R_RES_DESC = 9,   // u64 res, u32 type, u32 w, u32 h, u32 fmt, u32 samples, u32 usage, u64 bufsize
};

struct map_info { void *data; uint64_t offset; uint64_t size; };
struct res_info { bool is_cb; uint64_t size; };

std::unordered_map<uint64_t, map_info> g_maps;
std::unordered_map<uint64_t, uint8_t *> g_last_ptr; // last Map pointer of each buffer (start of buffer)
std::unordered_map<uint64_t, res_info> g_res;
std::unordered_set<uint64_t> g_described;

std::vector<uint8_t> g_buf;
int g_capture_frames_left = 0;
int g_snap_index = 0;
int g_auto_snaps = 0;
uint32_t g_frame = 0;
ULONGLONG g_start_ms = 0, g_last_auto_ms = 0, g_last_stats_ms = 0;
bool g_key_down = false;

// light per-frame stats (always on)
uint32_t s_maps = 0, s_updates = 0, s_draws = 0, s_frames = 0;
std::unordered_map<uint64_t, uint32_t> s_dsv_draws; // dsv resource -> draws this stats window
uint64_t g_cur_dsv = 0;

void logf(const char *fmt, ...)
{
	if (!g_log) return;
	SYSTEMTIME t; GetLocalTime(&t);
	fprintf(g_log, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
	va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
	fputc('\n', g_log); fflush(g_log);
}

template <typename T> void put(const T &v) { const uint8_t *p = reinterpret_cast<const uint8_t *>(&v); g_buf.insert(g_buf.end(), p, p + sizeof(T)); }
void put_bytes(const void *p, size_t n) { const uint8_t *b = static_cast<const uint8_t *>(p); g_buf.insert(g_buf.end(), b, b + n); }

bool capturing() { return g_capture_frames_left > 0; }

// Reads from a buffer's last Map pointer, which may already be unmapped: guarded.
bool safe_copy(void *dst, const uint8_t *src, size_t n)
{
	__try { memcpy(dst, src, n); return true; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint32_t g_read_fail = 0;

res_info get_res(device *dev, resource r)
{
	auto it = g_res.find(r.handle);
	if (it != g_res.end()) return it->second;
	const resource_desc d = dev->get_resource_desc(r);
	res_info ri{ d.type == resource_type::buffer && (d.usage & resource_usage::constant_buffer) != 0, d.type == resource_type::buffer ? d.buffer.size : 0 };
	g_res[r.handle] = ri;
	return ri;
}

void describe(device *dev, resource r)
{
	if (r.handle == 0 || !capturing() || g_described.count(r.handle)) return;
	g_described.insert(r.handle);
	const resource_desc d = dev->get_resource_desc(r);
	put(R_RES_DESC); put(r.handle); put(static_cast<uint32_t>(d.type));
	if (d.type == resource_type::buffer) { put(0u); put(0u); put(0u); put(0u); }
	else { put(d.texture.width); put(d.texture.height); put(static_cast<uint32_t>(d.texture.format)); put(static_cast<uint32_t>(d.texture.samples)); }
	put(static_cast<uint32_t>(d.usage));
	put(d.type == resource_type::buffer ? d.buffer.size : uint64_t(0));
}

void record_cb(device *dev, resource r, const void *data, uint64_t offset, uint64_t size)
{
	if (!capturing() || data == nullptr) return;
	const res_info ri = get_res(dev, r);
	if (!ri.is_cb) return;
	if (size == UINT64_MAX || size == 0) size = ri.size - offset;
	if (size > 65536) size = 65536;
	describe(dev, r);
	put(R_CB_WRITE); put(r.handle); put(static_cast<uint32_t>(offset)); put(static_cast<uint32_t>(size));
	put_bytes(data, static_cast<size_t>(size));
}

// ---- events ----

void on_map(device *dev, resource r, uint64_t offset, uint64_t size, map_access access, void **data)
{
	std::lock_guard<std::mutex> l(g_lock);
	++s_maps;
	if (access == map_access::read_only || data == nullptr || *data == nullptr) return;
	g_maps[r.handle] = { *data, offset, size };
	g_last_ptr[r.handle] = static_cast<uint8_t *>(*data) - offset;
}

void on_unmap(device *dev, resource r)
{
	std::lock_guard<std::mutex> l(g_lock);
	auto it = g_maps.find(r.handle);
	if (it == g_maps.end()) return;
	const map_info mi = it->second;
	g_maps.erase(it);
	if (get_res(dev, r).size <= 65536) record_cb(dev, r, mi.data, mi.offset, mi.size);
}

bool on_update_buffer(device *dev, const void *data, resource r, uint64_t offset, uint64_t size)
{
	std::lock_guard<std::mutex> l(g_lock);
	++s_updates;
	record_cb(dev, r, data, offset, size);
	return false;
}

void on_push_descriptors(command_list *cmd, shader_stage stages, pipeline_layout, uint32_t param, const descriptor_table_update &u)
{
	if (u.type != descriptor_type::constant_buffer) return;
	std::lock_guard<std::mutex> l(g_lock);
	if (!capturing()) return;
	device *dev = cmd->get_device();
	const buffer_range *b = static_cast<const buffer_range *>(u.descriptors);
	for (uint32_t i = 0; i < u.count; ++i) if (b[i].buffer.handle) describe(dev, b[i].buffer);
	put(R_BIND_CB); put(static_cast<uint32_t>(stages)); put(param); put(u.binding); put(u.count);
	for (uint32_t i = 0; i < u.count; ++i) { put(b[i].buffer.handle); put(b[i].offset); put(b[i].size); }
	// the contents of each bound slice, read now (the game wrote them before binding)
	static std::vector<uint8_t> tmp;
	for (uint32_t i = 0; i < u.count; ++i)
	{
		if (!b[i].buffer.handle) continue;
		auto it = g_last_ptr.find(b[i].buffer.handle);
		if (it == g_last_ptr.end()) continue;
		const res_info ri = get_res(dev, b[i].buffer);
		uint64_t off = b[i].offset, n = b[i].size;
		if (n == UINT64_MAX || n == 0) n = ri.size - off;
		if (n > 4096) n = 4096;
		if (off + n > ri.size) continue;
		tmp.resize(static_cast<size_t>(n));
		if (!safe_copy(tmp.data(), it->second + off, tmp.size())) { ++g_read_fail; continue; }
		put(R_CB_WRITE); put(b[i].buffer.handle); put(static_cast<uint32_t>(off)); put(static_cast<uint32_t>(n));
		put_bytes(tmp.data(), tmp.size());
	}
}

void on_bind_rtds(command_list *cmd, uint32_t count, const resource_view *rtvs, resource_view dsv)
{
	std::lock_guard<std::mutex> l(g_lock);
	device *dev = cmd->get_device();
	g_cur_dsv = dsv.handle ? dev->get_resource_from_view(dsv).handle : 0;
	if (!capturing()) return;
	uint64_t rt[8] = {};
	for (uint32_t i = 0; i < count && i < 8; ++i)
	{
		rt[i] = rtvs[i].handle ? dev->get_resource_from_view(rtvs[i]).handle : 0;
		describe(dev, resource{ rt[i] });
	}
	describe(dev, resource{ g_cur_dsv });
	put(R_BIND_RTDS); put(count);
	for (uint32_t i = 0; i < count; ++i) put(i < 8 ? rt[i] : uint64_t(0));
	put(g_cur_dsv);
}

void on_viewports(command_list *, uint32_t first, uint32_t count, const viewport *vps)
{
	std::lock_guard<std::mutex> l(g_lock);
	if (!capturing()) return;
	put(R_VIEWPORTS); put(first); put(count);
	for (uint32_t i = 0; i < count; ++i) { put(vps[i].x); put(vps[i].y); put(vps[i].width); put(vps[i].height); put(vps[i].min_depth); put(vps[i].max_depth); }
}

void on_bind_pipeline(command_list *, pipeline_stage stages, pipeline p)
{
	std::lock_guard<std::mutex> l(g_lock);
	if (!capturing()) return;
	put(R_PIPELINE); put(static_cast<uint32_t>(stages)); put(p.handle);
}

void count_draw(uint32_t kind, uint32_t n, uint32_t inst)
{
	std::lock_guard<std::mutex> l(g_lock);
	++s_draws;
	if (g_cur_dsv) ++s_dsv_draws[g_cur_dsv];
	if (!capturing()) return;
	put(R_DRAW); put(kind); put(n); put(inst);
}
bool on_draw(command_list *, uint32_t vc, uint32_t ic, uint32_t, uint32_t) { count_draw(0, vc, ic); return false; }
bool on_draw_indexed(command_list *, uint32_t ic, uint32_t inst, uint32_t, int32_t, uint32_t) { count_draw(1, ic, inst); return false; }
bool on_draw_indirect(command_list *, indirect_command, resource, uint64_t, uint32_t dc, uint32_t) { count_draw(2, dc, 0); return false; }

bool on_clear_ds(command_list *cmd, resource_view dsv, const float *depth, const uint8_t *stencil, uint32_t, const rect *)
{
	std::lock_guard<std::mutex> l(g_lock);
	if (!capturing()) return false;
	device *dev = cmd->get_device();
	const resource r = dev->get_resource_from_view(dsv);
	describe(dev, r);
	put(R_CLEAR_DS); put(r.handle);
	float d = depth ? *depth : NAN; put(d);
	uint32_t s = stencil ? *stencil : ~0u; put(s);
	return false;
}

void flush_snapshot()
{
	wchar_t name[64];
	swprintf(name, 64, L"\\snap_%03d.bin", g_snap_index);
	const std::wstring path = g_dir + name;
	FILE *f = _wfopen(path.c_str(), L"wb");
	if (f) { fwrite("AMS2SNP1", 1, 8, f); fwrite(g_buf.data(), 1, g_buf.size(), f); fclose(f); }
	logf("snapshot %d written: %zu bytes (%u slice reads failed)", g_snap_index, g_buf.size(), g_read_fail);
	g_read_fail = 0;
	++g_snap_index;
	g_buf.clear(); g_buf.shrink_to_fit();
	g_described.clear();
}

void on_present(command_queue *, swapchain *sc, const rect *, const rect *, uint32_t, const rect *)
{
	std::lock_guard<std::mutex> l(g_lock);
	++g_frame; ++s_frames;
	const ULONGLONG now = GetTickCount64();
	if (g_start_ms == 0) { g_start_ms = g_last_auto_ms = g_last_stats_ms = now; }

	if (capturing())
	{
		put(R_PRESENT); put(g_frame);
		if (--g_capture_frames_left == 0) flush_snapshot();
	}

	const bool down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState('M') & 0x8000);
	bool trigger = down && !g_key_down;
	g_key_down = down;
	if (!trigger && g_auto_snaps < 5 && now - g_last_auto_ms > 60000) { trigger = true; ++g_auto_snaps; }
	if (trigger && !capturing())
	{
		g_last_auto_ms = now;
		g_capture_frames_left = 2;
		g_buf.reserve(64 << 20);
		const resource bb = sc->get_current_back_buffer();
		logf("capturing snapshot %d (frame %u)%s", g_snap_index, g_frame, down ? " [hotkey]" : " [auto]");
		describe(sc->get_device(), bb);
		put(R_PRESENT); put(g_frame);
		MessageBeep(MB_OK);
	}

	if (now - g_last_stats_ms >= 5000)
	{
		const double secs = (now - g_last_stats_ms) / 1000.0;
		std::string dsvs;
		for (auto &kv : s_dsv_draws)
		{
			const resource_desc d = sc->get_device()->get_resource_desc(resource{ kv.first });
			char tmp[96]; snprintf(tmp, sizeof(tmp), " %llx:%ux%u/f%u=%.0f", (unsigned long long)kv.first, d.texture.width, d.texture.height, (unsigned)d.texture.format, kv.second / double(s_frames));
			dsvs += tmp;
		}
		logf("[stats] fps %.1f | per frame: maps %.0f, updates %.0f, draws %.0f | draws per DSV:%s",
			s_frames / secs, s_maps / double(s_frames), s_updates / double(s_frames), s_draws / double(s_frames), dsvs.c_str());
		s_maps = s_updates = s_draws = s_frames = 0; s_dsv_draws.clear();
		g_last_stats_ms = now;
	}
}

void init_paths(HMODULE)
{
	wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
	std::wstring dir(exe); dir = dir.substr(0, dir.find_last_of(L"\\/"));
	g_dir = dir + L"\\ams2-dlss-mv";
	CreateDirectoryW(g_dir.c_str(), nullptr);
	const std::wstring logp = g_dir + L"\\recon.log";
	g_log = _wfopen(logp.c_str(), L"w");
	logf("ams2-camera recon loaded. Ctrl+Shift+M = capture 2 frames; auto capture every 60 s (max 5).");
}
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_ATTACH)
	{
		if (!reshade::register_addon(mod)) return FALSE;
		init_paths(mod);
		reshade::register_event<reshade::addon_event::map_buffer_region>(on_map);
		reshade::register_event<reshade::addon_event::unmap_buffer_region>(on_unmap);
		reshade::register_event<reshade::addon_event::update_buffer_region>(on_update_buffer);
		reshade::register_event<reshade::addon_event::push_descriptors>(on_push_descriptors);
		reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rtds);
		reshade::register_event<reshade::addon_event::bind_viewports>(on_viewports);
		reshade::register_event<reshade::addon_event::bind_pipeline>(on_bind_pipeline);
		reshade::register_event<reshade::addon_event::draw>(on_draw);
		reshade::register_event<reshade::addon_event::draw_indexed>(on_draw_indexed);
		reshade::register_event<reshade::addon_event::draw_or_dispatch_indirect>(on_draw_indirect);
		reshade::register_event<reshade::addon_event::clear_depth_stencil_view>(on_clear_ds);
		reshade::register_event<reshade::addon_event::present>(on_present);
	}
	else if (reason == DLL_PROCESS_DETACH)
	{
		reshade::unregister_addon(mod);
		if (g_log) fclose(g_log);
	}
	return TRUE;
}
