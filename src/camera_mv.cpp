// ams2-camera-mv: real motion vectors and depth for DLSS in Automobilista 2 (D3D11, ReShade 6.8 add-on).
//
// AMS2 has no TAA or upscaler, so it never makes motion vectors. This add-on
// builds them from the game's own cameras:
//
//  1. Camera. Each draw binds a 1 KB slice of a big constant ring buffer at
//     vertex-shader slot 12; it starts View(+0) InvView(+64) Proj(+128)
//     ViewProj(+192), row-major with row vectors. The slice is read when it is
//     bound, from the buffer's last Map pointer.
//  2. Screens. With triple screens AMS2 renders each screen on its own (centre,
//     left, right), every one into the same depth buffer (5120x4320 here). Just
//     before the game clears it for the next screen (or at the end of the frame)
//     the depth is copied out once, tagged with that screen's camera. Left/right comes from where the
//     camera looks relative to the centre one.
//  3. At reshade_begin_effects -- before any technique, and before the DLSS 5
//     bridge (add-ons load alphabetically) -- one compute pass writes a
//     back-buffer-sized depth (DEPTH semantic) and camera motion vectors
//     (AMS2_MV semantic, named texMotionVectors by AMS2_CameraMV.fx) for the
//     current frame. The bridge reads both at that same event.
//
// Settings: <AMS2>\ams2-camera-mv.ini (re-read every 2 s). Log: <AMS2>\ams2-dlss-mv\camera_mv.log.

#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <Windows.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include "reshade.hpp"
#include "mv_cs.h" // g_mv_cs, compiled by build.cmd from shaders\mv_cs.hlsl

using namespace reshade::api;

extern "C" __declspec(dllexport) const char *NAME = "AMS2 Camera MV";
extern "C" __declspec(dllexport) const char *DESCRIPTION =
	"Real camera motion vectors and full-width depth for DLSS 5 in AMS2 (triple screens). Ctrl+Shift+V toggles the motion vectors.";

namespace
{
std::recursive_mutex g_lock; // recursive: destroying our own textures fires destroy_resource
std::wstring g_dir, g_ini;
FILE *g_log = nullptr;

// ---------- settings ----------
struct settings
{
	float cockpit = 1.5f;   // metres; nearer than this counts as the car's interior
	bool swap_sides = false; // left/right thirds swapped
	bool mv_enabled = true;
	UINT hotkey_vk = 'V';
	bool hk_ctrl = true, hk_shift = true, hk_alt = false;
} g_set;
ULONGLONG g_ini_checked = 0;
FILETIME g_ini_time = {};

void logf(const char *fmt, ...)
{
	if (!g_log) return;
	SYSTEMTIME t; GetLocalTime(&t);
	fprintf(g_log, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
	va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
	fputc('\n', g_log); fflush(g_log);
}

const wchar_t *k_default_ini =
	L"; AMS2 Camera MV settings. Re-read every 2 seconds while AMS2 runs.\r\n"
	L"[mv]\r\n"
	L"; Anything nearer the camera than this (metres) is the car's interior: it moves with the\r\n"
	L"; camera, so its motion vector is zero.\r\n"
	L"CockpitDistance=1.5\r\n"
	L"; 1 = motion vectors on, 0 = zero vectors (A/B comparison). Ctrl+Shift+V flips it in game.\r\n"
	L"MotionVectors=1\r\n"
	L"; 1 if the left and right screens come out swapped.\r\n"
	L"SwapSides=0\r\n";

void load_settings()
{
	const ULONGLONG now = GetTickCount64();
	if (now - g_ini_checked < 2000) return;
	g_ini_checked = now;
	WIN32_FILE_ATTRIBUTE_DATA fa;
	if (!GetFileAttributesExW(g_ini.c_str(), GetFileExInfoStandard, &fa))
	{
		if (FILE *f = _wfopen(g_ini.c_str(), L"wb")) { fwrite(k_default_ini, sizeof(wchar_t), wcslen(k_default_ini), f); fclose(f); }
		if (!GetFileAttributesExW(g_ini.c_str(), GetFileExInfoStandard, &fa)) return;
	}
	if (CompareFileTime(&fa.ftLastWriteTime, &g_ini_time) == 0) return;
	g_ini_time = fa.ftLastWriteTime;
	wchar_t buf[64];
	GetPrivateProfileStringW(L"mv", L"CockpitDistance", L"1.5", buf, 64, g_ini.c_str());
	g_set.cockpit = (float)_wtof(buf);
	g_set.mv_enabled = GetPrivateProfileIntW(L"mv", L"MotionVectors", 1, g_ini.c_str()) != 0;
	g_set.swap_sides = GetPrivateProfileIntW(L"mv", L"SwapSides", 0, g_ini.c_str()) != 0;
	logf("settings: CockpitDistance=%.2f MotionVectors=%d SwapSides=%d", g_set.cockpit, g_set.mv_enabled, g_set.swap_sides);
}

void save_mv_enabled(bool on)
{
	WritePrivateProfileStringW(L"mv", L"MotionVectors", on ? L"1" : L"0", g_ini.c_str());
	WIN32_FILE_ATTRIBUTE_DATA fa;
	if (GetFileAttributesExW(g_ini.c_str(), GetFileExInfoStandard, &fa)) g_ini_time = fa.ftLastWriteTime;
}

// ---------- math (row-major, row vectors) ----------
struct mat { double m[16]; };

bool invert(const mat &a, mat &out)
{
	const double *m = a.m; double inv[16];
	inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
	inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
	inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
	inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
	inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
	inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
	inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
	inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
	inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
	inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
	inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
	inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
	inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
	inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
	inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
	inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
	double det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
	if (std::fabs(det) < 1e-30) return false;
	for (int i = 0; i < 16; ++i) out.m[i] = inv[i] / det;
	return true;
}

void row_mul(const double v[4], const mat &a, double out[4])
{
	for (int c = 0; c < 4; ++c) out[c] = v[0]*a.m[c] + v[1]*a.m[4 + c] + v[2]*a.m[8 + c] + v[3]*a.m[12 + c];
}

// ---------- camera ----------
struct camera
{
	mat view, inv_view, proj, vp;
	bool valid = false;
	bool same(const camera &o) const { return std::memcmp(vp.m, o.vp.m, sizeof(vp.m)) == 0; }
};

bool parse_camera(const uint8_t *b, camera &c)
{
	const float *f = reinterpret_cast<const float *>(b);
	for (int i = 0; i < 16; ++i) { c.view.m[i] = f[i]; c.inv_view.m[i] = f[16 + i]; c.proj.m[i] = f[32 + i]; c.vp.m[i] = f[48 + i]; }
	const double *P = c.proj.m;
	// perspective, like the main view: w = z, 16:9-ish, near plane in front
	c.valid = std::fabs(P[11] - 1.0) < 1e-4 && std::fabs(P[15]) < 1e-4 && P[0] > 0.3 && P[14] < 0.0 &&
	          P[5] / P[0] > 1.3 && P[5] / P[0] < 2.3;
	return c.valid;
}

bool is_centre(const camera &c)
{
	const double *V = c.view.m; // column 0 = camera right axis; unit length only when the view is not sheared
	const double n = std::sqrt(V[0]*V[0] + V[4]*V[4] + V[8]*V[8]);
	return std::fabs(n - 1.0) < 1e-3 && std::fabs(c.proj.m[8]) < 1e-4 && std::fabs(c.proj.m[9]) < 1e-4;
}

bool look_dir(const camera &c, double dir[3])
{
	mat inv; if (!invert(c.vp, inv)) return false;
	const double ndc[4] = { 0, 0, 0.5, 1 }; double p[4]; row_mul(ndc, inv, p);
	if (std::fabs(p[3]) < 1e-12) return false;
	double l = 0;
	for (int i = 0; i < 3; ++i) { dir[i] = p[i] / p[3] - c.inv_view.m[12 + i]; l += dir[i] * dir[i]; }
	l = std::sqrt(l); if (l < 1e-9) return false;
	for (int i = 0; i < 3; ++i) dir[i] /= l;
	return true;
}

// ---------- state ----------
std::unordered_map<uint64_t, uint8_t *> g_map_ptr;     // buffer -> start of its last Map
std::unordered_map<uint64_t, resource_desc> g_descs;   // resource -> desc (cache)

struct cmd_state
{
	viewport vp, pass_vp;
	uint64_t dsv = 0; bool dsv_main = false;
	camera cam;            // camera currently bound (VS slot 12)
	camera pass_cam;       // camera of the main-depth draws since the last target bind
	uint32_t pass_draws = 0;
};
std::unordered_map<command_list *, cmd_state> g_cmd;

struct screen
{
	viewport vp; // this screen's area in the copy
	resource copy = { 0 }; resource_view srv = { 0 }; uint32_t w = 0, h = 0;
	camera cur, prev; bool have_cur = false, have_prev = false;
};
screen g_scr[3];               // 0 left, 1 centre, 2 right
// The scene depth is the buffer with the most camera draws in the previous frame. AMS2
// also draws a few things into a 2560x1440 depth with the same camera; that one loses.
uint64_t g_main_dsv = 0;
int g_vp_logs = 0;
std::unordered_map<uint64_t, uint32_t> g_cam_draws; // depth buffer -> camera draws this frame
struct pending { bool active = false; int k = 0; uint64_t src = 0; camera cam; viewport vp; uint32_t vp_draws = 0; } g_pend;
bool g_side_logged[3] = {};
double g_centre_dir[3] = {}; bool g_have_centre = false;
uint32_t g_bb_w = 0, g_bb_h = 0;
double g_near = 0.1;

// output + pipeline
device *g_dev = nullptr;
resource g_mv = { 0 }, g_depth = { 0 };
resource_view g_mv_srv = { 0 }, g_mv_uav = { 0 }, g_depth_srv = { 0 }, g_depth_uav = { 0 };
uint32_t g_out_w = 0, g_out_h = 0;
pipeline_layout g_layout = { 0 }; pipeline g_pipe = { 0 };
bool g_pipe_failed = false;
resource_view g_bound_srv[3] = {};
bool g_semantics_dirty = true;
effect_runtime *g_runtime = nullptr;

// stats
uint32_t s_frames = 0, s_copies[3] = {}, s_dispatch = 0, s_creates = 0;
// diagnostics: where the screen capture chain stops
uint32_t d_cb12 = 0, d_cb12_nomap = 0, d_cb12_small = 0, d_cb12_fault = 0, d_cb12_valid = 0, d_cb12_null = 0;
uint32_t d_rtds = 0, d_rtds_main = 0, d_draw = 0, d_draw_main = 0, d_draw_main_cam = 0, d_pass_end = 0, d_side_nocentre = 0;
std::unordered_map<uint64_t, uint32_t> d_dsv_draws; // dsv -> draws (this stats window)
int d_cam_logged = 0;
ULONGLONG g_stats_ms = 0;
bool g_key_down = false;

const resource_desc &desc_of(device *dev, resource r)
{
	auto it = g_descs.find(r.handle);
	if (it != g_descs.end()) return it->second;
	return g_descs.emplace(r.handle, dev->get_resource_desc(r)).first->second;
}

bool safe_copy(void *dst, const uint8_t *src, size_t n)
{
	__try { memcpy(dst, src, n); return true; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void destroy_outputs(device *dev)
{
	for (auto *v : { &g_mv_srv, &g_mv_uav, &g_depth_srv, &g_depth_uav }) if (v->handle) { dev->destroy_resource_view(*v); *v = { 0 }; }
	for (auto *r : { &g_mv, &g_depth }) if (r->handle) { dev->destroy_resource(*r); *r = { 0 }; }
	g_out_w = g_out_h = 0;
}

void destroy_all(device *dev)
{
	destroy_outputs(dev);
	for (screen &s : g_scr)
	{
		if (s.srv.handle) dev->destroy_resource_view(s.srv);
		if (s.copy.handle) dev->destroy_resource(s.copy);
		s = screen();
	}
	if (g_pipe.handle) dev->destroy_pipeline(g_pipe);
	if (g_layout.handle) dev->destroy_pipeline_layout(g_layout);
	g_pipe = { 0 }; g_layout = { 0 };
	g_semantics_dirty = true;
}

// which screen a camera belongs to: 0 left, 1 centre, 2 right, -1 unknown
int classify(const camera &c)
{
	int k;
	if (is_centre(c))
	{
		k = 1;
		if (look_dir(c, g_centre_dir)) g_have_centre = true;
		g_near = -c.proj.m[14] / c.proj.m[10];
	}
	else
	{
		double d[3];
		if (!g_have_centre || !look_dir(c, d)) { ++d_side_nocentre; return -1; }
		// world is y-up; the side is to the right when centre x side points up
		k = g_centre_dir[2] * d[0] - g_centre_dir[0] * d[2] > 0 ? 2 : 0;
		if (!g_side_logged[k])
		{
			g_side_logged[k] = true;
			const double dot = g_centre_dir[0]*d[0] + g_centre_dir[1]*d[1] + g_centre_dir[2]*d[2];
			logf("screen %s found: %.1f deg from the centre, P00=%.3f P11=%.3f", k == 2 ? "RIGHT" : "LEFT",
				std::acos(std::fmax(-1.0, std::fmin(1.0, dot))) * 57.2957795, c.proj.m[0], c.proj.m[5]);
		}
	}
	return g_set.swap_sides && k != 1 ? 2 - k : k;
}

// Copies the finished screen's depth. Called once per screen, just before the game
// clears or reuses the buffer (or at the end of the frame for the last screen).
void flush_pending(command_list *cmd)
{
	if (!g_pend.active) return;
	g_pend.active = false;
	const int k = g_pend.k;
	screen &s = g_scr[k];
	device *dev = cmd->get_device();
	const resource src = { g_pend.src };
	const resource_desc sd = desc_of(dev, src);
	if (s.copy.handle == 0 || s.w != sd.texture.width || s.h != sd.texture.height)
	{
		if (s.srv.handle) dev->destroy_resource_view(s.srv);
		if (s.copy.handle) dev->destroy_resource(s.copy);
		s.copy = { 0 }; s.srv = { 0 }; s.w = s.h = 0;
		const resource_desc d(sd.texture.width, sd.texture.height, 1, 1, format::r32_typeless, 1, memory_heap::default_,
			resource_usage::shader_resource | resource_usage::copy_dest);
		if (!dev->create_resource(d, nullptr, resource_usage::copy_dest, &s.copy) ||
			!dev->create_resource_view(s.copy, resource_usage::shader_resource, resource_view_desc(format::r32_float), &s.srv))
		{
			logf("could not create the %ux%u depth copy for screen %d", sd.texture.width, sd.texture.height, k);
			if (s.copy.handle) dev->destroy_resource(s.copy);
			s.copy = { 0 }; s.srv = { 0 }; return;
		}
		s.w = sd.texture.width; s.h = sd.texture.height;
		++s_creates;
		logf("depth copy for screen %d: %ux%u (game depth format %u)", k, s.w, s.h, (unsigned)sd.texture.format);
	}
	cmd->copy_resource(src, s.copy);
	// With supersampling off the three screens share one 7680x1440 buffer, a third
	// each; with it on every screen has the whole buffer. The viewport says which.
	viewport v = g_pend.vp;
	if (!(v.width >= 1 && v.height >= 1) || v.x < 0 || v.y < 0 || v.x + v.width > s.w + 1 || v.y + v.height > s.h + 1)
		{ v = viewport(); v.width = (float)s.w; v.height = (float)s.h; }
	if (v.x != s.vp.x || v.y != s.vp.y || v.width != s.vp.width || v.height != s.vp.height)
	{
		s.vp = v;
		if (g_vp_logs < 30) { ++g_vp_logs; logf("screen %d area: %.0fx%.0f at %.0f,%.0f of %ux%u", k, v.width, v.height, v.x, v.y, s.w, s.h); }
	}
	s.cur = g_pend.cam; s.have_cur = true; ++s_copies[k];
}

// A run of draws with one camera ended: remember the screen, don't copy yet. AMS2
// draws a screen in about ten passes, and its camera differs by rounding between them.
void finish_pass(command_list *cmd, cmd_state &st)
{
	const uint32_t draws = st.pass_draws;
	st.pass_draws = 0;
	++d_pass_end;
	g_cam_draws[st.dsv] += draws;
	if (st.dsv != g_main_dsv) return;
	const int k = g_pend.active && g_pend.cam.same(st.pass_cam) ? g_pend.k : classify(st.pass_cam);
	if (k < 0) return;
	if (g_pend.active && g_pend.k == k)
	{
		// the screen's area is the viewport most of its draws used
		if (draws > g_pend.vp_draws) { g_pend.vp = st.pass_vp; g_pend.vp_draws = draws; }
		return;
	}
	flush_pending(cmd); // only if the game moved on to another screen without a clear
	g_pend.active = true; g_pend.k = k; g_pend.src = st.dsv; g_pend.cam = st.pass_cam;
	g_pend.vp = st.pass_vp; g_pend.vp_draws = draws;
}

// ---------- game events ----------
void on_map(device *, resource r, uint64_t offset, uint64_t, map_access access, void **data)
{
	if (access == map_access::read_only || data == nullptr || *data == nullptr) return;
	std::lock_guard<std::recursive_mutex> l(g_lock);
	g_map_ptr[r.handle] = static_cast<uint8_t *>(*data) - offset;
}

void on_destroy_resource(device *, resource r)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	g_map_ptr.erase(r.handle);
	g_descs.erase(r.handle);
	g_cam_draws.erase(r.handle);
	if (g_pend.src == r.handle) g_pend = pending();
	if (g_main_dsv == r.handle) g_main_dsv = 0;
}

void on_push_descriptors(command_list *cmd, shader_stage stages, pipeline_layout, uint32_t, const descriptor_table_update &u)
{
	if (u.type != descriptor_type::constant_buffer || (stages & shader_stage::vertex) == 0) return;
	if (u.binding > 12 || u.binding + u.count <= 12) return;
	const buffer_range &b = static_cast<const buffer_range *>(u.descriptors)[12 - u.binding];
	std::lock_guard<std::recursive_mutex> l(g_lock);
	cmd_state &st = g_cmd[cmd];
	st.cam.valid = false;
	++d_cb12;
	if (b.buffer.handle == 0) { ++d_cb12_null; return; }
	auto it = g_map_ptr.find(b.buffer.handle);
	if (it == g_map_ptr.end()) { ++d_cb12_nomap; return; }
	const resource_desc &d = desc_of(cmd->get_device(), b.buffer);
	if (d.type != resource_type::buffer || b.offset + 256 > d.buffer.size) { ++d_cb12_small; return; }
	uint8_t tmp[256];
	if (!safe_copy(tmp, it->second + b.offset, sizeof(tmp))) { ++d_cb12_fault; return; }
	if (parse_camera(tmp, st.cam)) ++d_cb12_valid;
	else if (d_cam_logged < 6 && st.dsv_main)
	{
		++d_cam_logged;
		const float *f = reinterpret_cast<const float *>(tmp);
		logf("diag: slot-12 slice on the main depth that is not a camera (offset %llu): P row0 %.3f %.3f %.3f %.3f row1 %.3f %.3f %.3f %.3f row2 %.3f %.3f %.3f %.3f row3 %.3f %.3f %.3f %.3f",
			(unsigned long long)b.offset, f[32], f[33], f[34], f[35], f[36], f[37], f[38], f[39], f[40], f[41], f[42], f[43], f[44], f[45], f[46], f[47]);
	}
}

void on_bind_rtds(command_list *cmd, uint32_t, const resource_view *, resource_view dsv)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	cmd_state &st = g_cmd[cmd];
	++d_rtds;
	if (st.pass_draws > 0) finish_pass(cmd, st);
	device *dev = cmd->get_device();
	st.dsv = dsv.handle ? dev->get_resource_from_view(dsv).handle : 0;
	st.dsv_main = false;
	if (st.dsv)
	{
		const resource_desc &d = desc_of(dev, resource{ st.dsv });
		st.dsv_main = d.type == resource_type::texture_2d && d.texture.format == format::r32_typeless && d.texture.samples == 1 &&
			d.texture.width >= 1280 && d.texture.width >= d.texture.height;
		if (st.dsv_main) ++d_rtds_main;
	}
}

void note_draw(command_list *cmd)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	cmd_state &st = g_cmd[cmd];
	++d_draw;
	if (st.dsv) ++d_dsv_draws[st.dsv];
	if (!st.dsv_main) return;
	++d_draw_main;
	if (!st.cam.valid) return;
	++d_draw_main_cam;
	if (st.pass_draws > 0 && !st.pass_cam.same(st.cam)) finish_pass(cmd, st); // camera changed mid-pass
	if (st.pass_draws == 0) { st.pass_cam = st.cam; st.pass_vp = st.vp; }
	++st.pass_draws;
}
bool on_draw(command_list *cmd, uint32_t, uint32_t, uint32_t, uint32_t) { note_draw(cmd); return false; }
bool on_draw_indexed(command_list *cmd, uint32_t, uint32_t, uint32_t, int32_t, uint32_t) { note_draw(cmd); return false; }

void on_viewports(command_list *cmd, uint32_t first, uint32_t count, const viewport *v)
{
	if (first != 0 || count == 0 || v == nullptr) return;
	std::lock_guard<std::recursive_mutex> l(g_lock);
	g_cmd[cmd].vp = v[0];
}

// Fires before the clear: the last moment the finished screen's depth still exists.
bool on_clear_ds(command_list *cmd, resource_view dsv, const float *depth, const uint8_t *, uint32_t, const rect *)
{
	if (depth == nullptr || dsv.handle == 0) return false;
	std::lock_guard<std::recursive_mutex> l(g_lock);
	if (g_main_dsv == 0 || cmd->get_device()->get_resource_from_view(dsv).handle != g_main_dsv) return false;
	cmd_state &st = g_cmd[cmd];
	if (st.pass_draws > 0 && st.dsv == g_main_dsv) finish_pass(cmd, st);
	flush_pending(cmd);
	return false;
}

void on_destroy_device(device *dev)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	if (dev == g_dev) { destroy_all(dev); g_dev = nullptr; }
	g_cmd.clear(); g_map_ptr.clear(); g_descs.clear(); g_cam_draws.clear(); g_pend = pending(); g_main_dsv = 0;
}

void on_destroy_command_list(command_list *cmd)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	g_cmd.erase(cmd);
}

// ---------- effect runtime ----------
void on_init_runtime(effect_runtime *rt) { std::lock_guard<std::recursive_mutex> l(g_lock); g_runtime = rt; g_semantics_dirty = true; }
void on_destroy_runtime(effect_runtime *rt) { std::lock_guard<std::recursive_mutex> l(g_lock); if (g_runtime == rt) g_runtime = nullptr; }
void on_reloaded_effects(effect_runtime *) { std::lock_guard<std::recursive_mutex> l(g_lock); g_semantics_dirty = true; }

bool ensure_pipeline(device *dev)
{
	if (g_pipe.handle) return true;
	if (g_pipe_failed) return false;
	const pipeline_layout_param params[3] = {
		constant_range{ 0, 0, 0, 116, shader_stage::compute },
		descriptor_range{ 0, 0, 0, 3, shader_stage::compute, 1, descriptor_type::shader_resource_view },
		descriptor_range{ 0, 0, 0, 2, shader_stage::compute, 1, descriptor_type::unordered_access_view },
	};
	if (!dev->create_pipeline_layout(3, params, &g_layout)) { logf("create_pipeline_layout failed"); g_pipe_failed = true; return false; }
	shader_desc cs = {}; cs.code = g_mv_cs; cs.code_size = sizeof(g_mv_cs);
	pipeline_subobject so = { pipeline_subobject_type::compute_shader, 1, &cs };
	if (!dev->create_pipeline(g_layout, 1, &so, &g_pipe)) { logf("create_pipeline (compute) failed"); g_pipe_failed = true; return false; }
	logf("compute pipeline ready");
	return true;
}

bool ensure_outputs(device *dev, uint32_t w, uint32_t h)
{
	if (g_mv.handle && g_out_w == w && g_out_h == h) return true;
	destroy_outputs(dev);
	const resource_usage u = resource_usage::shader_resource | resource_usage::unordered_access | resource_usage::copy_source;
	bool ok =
		dev->create_resource(resource_desc(w, h, 1, 1, format::r16g16_float, 1, memory_heap::default_, u), nullptr, resource_usage::unordered_access, &g_mv) &&
		dev->create_resource(resource_desc(w, h, 1, 1, format::r32_float, 1, memory_heap::default_, u), nullptr, resource_usage::unordered_access, &g_depth) &&
		dev->create_resource_view(g_mv, resource_usage::shader_resource, resource_view_desc(format::r16g16_float), &g_mv_srv) &&
		dev->create_resource_view(g_mv, resource_usage::unordered_access, resource_view_desc(format::r16g16_float), &g_mv_uav) &&
		dev->create_resource_view(g_depth, resource_usage::shader_resource, resource_view_desc(format::r32_float), &g_depth_srv) &&
		dev->create_resource_view(g_depth, resource_usage::unordered_access, resource_view_desc(format::r32_float), &g_depth_uav);
	if (!ok) { logf("could not create the %ux%u outputs", w, h); destroy_outputs(dev); return false; }
	g_out_w = w; g_out_h = h; g_semantics_dirty = true;
	logf("outputs created: %ux%u motion vectors (RG16F) + depth (R32F)", w, h);
	return true;
}

void on_begin_effects(effect_runtime *rt, command_list *cmd, resource_view rtv, resource_view)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	load_settings();
	device *dev = rt->get_device();
	g_dev = dev;
	const resource bb = dev->get_resource_from_view(rtv);
	const resource_desc bd = dev->get_resource_desc(bb);
	g_bb_w = bd.texture.width; g_bb_h = bd.texture.height;
	if (!ensure_pipeline(dev) || !ensure_outputs(dev, g_bb_w, g_bb_h)) return;

	// hand the outputs to the effects (and so to the bridge) under their names
	if (g_semantics_dirty)
	{
		rt->update_texture_bindings("AMS2_MV", g_mv_srv, g_mv_srv);
		rt->update_texture_bindings("DEPTH", g_depth_srv, g_depth_srv);
		g_semantics_dirty = false;
		logf("bound AMS2_MV and DEPTH");
	}

	// the last screen has no clear after it; then pick the scene depth for the next frame
	for (auto &kv : g_cmd) if (kv.second.pass_draws > 0) finish_pass(cmd, kv.second);
	flush_pending(cmd);
	uint64_t best = 0; uint32_t best_draws = 0;
	for (const auto &kv : g_cam_draws) if (kv.second > best_draws) { best = kv.first; best_draws = kv.second; }
	g_cam_draws.clear();
	if (best && best != g_main_dsv)
	{
		const resource_desc &d = desc_of(dev, resource{ best });
		logf("scene depth: %ux%u (%u camera draws)", d.texture.width, d.texture.height, best_draws);
		g_main_dsv = best;
	}

	float c[116] = {};
	resource_view srvs[3];
	for (int t = 0; t < 3; ++t)
	{
		screen &s = g_scr[t];
		srvs[t] = s.srv;
		const bool ok = s.have_cur && s.have_prev;
		mat inv;
		if (ok && invert(s.cur.vp, inv))
		{
			for (int i = 0; i < 16; ++i) { c[t * 32 + i] = (float)inv.m[i]; c[t * 32 + 16 + i] = (float)s.prev.vp.m[i]; }
			c[96 + t] = 1.0f;
		}
		c[104 + t * 4] = s.vp.width; c[105 + t * 4] = s.vp.height; c[106 + t * 4] = s.vp.x; c[107 + t * 4] = s.vp.y;
	}
	c[99] = (float)g_near;
	c[100] = g_set.cockpit; c[101] = (float)g_bb_w; c[102] = (float)g_bb_h; c[103] = g_set.mv_enabled ? 0.0f : 1.0f;

	cmd->bind_pipeline(pipeline_stage::compute_shader, g_pipe);
	cmd->push_constants(shader_stage::compute, g_layout, 0, 0, 116, c);
	cmd->push_descriptors(shader_stage::compute, g_layout, 1, descriptor_table_update{ {}, 0, 0, 3, descriptor_type::shader_resource_view, srvs });
	const resource_view uavs[2] = { g_mv_uav, g_depth_uav };
	cmd->push_descriptors(shader_stage::compute, g_layout, 2, descriptor_table_update{ {}, 0, 0, 2, descriptor_type::unordered_access_view, uavs });
	cmd->dispatch((g_bb_w + 7) / 8, (g_bb_h + 7) / 8, 1);
	const resource_view none[3] = {};
	cmd->push_descriptors(shader_stage::compute, g_layout, 2, descriptor_table_update{ {}, 0, 0, 2, descriptor_type::unordered_access_view, none });
	cmd->push_descriptors(shader_stage::compute, g_layout, 1, descriptor_table_update{ {}, 0, 0, 3, descriptor_type::shader_resource_view, none });
	++s_dispatch;

	// this frame's cameras become next frame's "previous"
	for (screen &s : g_scr)
	{
		if (s.have_cur) { s.prev = s.cur; s.have_prev = true; }
		else s.have_prev = false; // screen not rendered this frame: no valid history
		s.have_cur = false;
	}
}

void on_present(command_queue *, swapchain *, const rect *, const rect *, uint32_t, const rect *)
{
	std::lock_guard<std::recursive_mutex> l(g_lock);
	++s_frames;
	const bool down = (GetAsyncKeyState(g_set.hotkey_vk) & 0x8000) && ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) == g_set.hk_ctrl &&
		((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0) == g_set.hk_shift && ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0) == g_set.hk_alt;
	if (down && !g_key_down)
	{
		g_set.mv_enabled = !g_set.mv_enabled;
		save_mv_enabled(g_set.mv_enabled);
		logf("hotkey: motion vectors %s", g_set.mv_enabled ? "ON" : "OFF (zero)");
		MessageBeep(g_set.mv_enabled ? MB_OK : MB_ICONHAND);
	}
	g_key_down = down;

	const ULONGLONG now = GetTickCount64();
	if (g_stats_ms == 0) g_stats_ms = now;
	if (now - g_stats_ms >= 10000 && s_frames > 0)
	{
		logf("[stats] %.1f fps | depth copies per frame L %.2f C %.2f R %.2f | textures created %u | MV passes %u | MV %s",
			s_frames * 1000.0 / (now - g_stats_ms), s_copies[0] / double(s_frames), s_copies[1] / double(s_frames), s_copies[2] / double(s_frames),
			s_creates, s_dispatch, g_set.mv_enabled ? "on" : "off");
		const double fr = double(s_frames);
		logf("[diag] per frame: slot12 binds %.0f (no Map %.1f, null %.1f, small %.1f, fault %.1f, camera %.1f) | target binds %.0f (main depth %.1f) | draws %.0f (main %.0f, main+camera %.0f) | passes ended %.1f (side before centre %.1f)",
			d_cb12 / fr, d_cb12_nomap / fr, d_cb12_null / fr, d_cb12_small / fr, d_cb12_fault / fr, d_cb12_valid / fr, d_rtds / fr, d_rtds_main / fr,
			d_draw / fr, d_draw_main / fr, d_draw_main_cam / fr, d_pass_end / fr, d_side_nocentre / fr);
		std::string top; int n = 0;
		for (auto &kv : d_dsv_draws)
		{
			if (kv.second / fr < 5 || n >= 10) continue;
			auto di = g_descs.find(kv.first);
			if (di == g_descs.end()) continue;
			const resource_desc &dd = di->second;
			char t[96]; snprintf(t, sizeof(t), " %ux%u/f%u/s%u=%.0f", dd.texture.width, dd.texture.height, (unsigned)dd.texture.format, (unsigned)dd.texture.samples, kv.second / fr);
			top += t; ++n;
		}
		logf("[diag] depth targets with draws per frame (back buffer %ux%u):%s", g_bb_w, g_bb_h, top.c_str());
		d_cb12 = d_cb12_nomap = d_cb12_small = d_cb12_fault = d_cb12_valid = d_cb12_null = 0;
		d_rtds = d_rtds_main = d_draw = d_draw_main = d_draw_main_cam = d_pass_end = d_side_nocentre = 0;
		d_dsv_draws.clear();
		s_frames = s_dispatch = s_creates = 0; s_copies[0] = s_copies[1] = s_copies[2] = 0; g_stats_ms = now;
	}
}

void init_paths()
{
	wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
	std::wstring dir(exe); dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
	g_ini = dir + L"ams2-camera-mv.ini";
	g_dir = dir + L"ams2-dlss-mv";
	CreateDirectoryW(g_dir.c_str(), nullptr);
	const std::wstring logp = g_dir + L"\\camera_mv.log", prevp = g_dir + L"\\camera_mv.prev.log";
	MoveFileExW(logp.c_str(), prevp.c_str(), MOVEFILE_REPLACE_EXISTING);
	g_log = _wfopen(logp.c_str(), L"w");
	logf("ams2-camera-mv loaded (%s %s)", __DATE__, __TIME__);
	g_ini_checked = 0; load_settings();
}
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
	if (reason == DLL_PROCESS_ATTACH)
	{
		if (!reshade::register_addon(mod)) return FALSE;
		init_paths();
		reshade::register_event<reshade::addon_event::map_buffer_region>(on_map);
		reshade::register_event<reshade::addon_event::destroy_resource>(on_destroy_resource);
		reshade::register_event<reshade::addon_event::push_descriptors>(on_push_descriptors);
		reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(on_bind_rtds);
		reshade::register_event<reshade::addon_event::draw>(on_draw);
		reshade::register_event<reshade::addon_event::draw_indexed>(on_draw_indexed);
		reshade::register_event<reshade::addon_event::bind_viewports>(on_viewports);
		reshade::register_event<reshade::addon_event::clear_depth_stencil_view>(on_clear_ds);
		reshade::register_event<reshade::addon_event::destroy_device>(on_destroy_device);
		reshade::register_event<reshade::addon_event::destroy_command_list>(on_destroy_command_list);
		reshade::register_event<reshade::addon_event::init_effect_runtime>(on_init_runtime);
		reshade::register_event<reshade::addon_event::destroy_effect_runtime>(on_destroy_runtime);
		reshade::register_event<reshade::addon_event::reshade_reloaded_effects>(on_reloaded_effects);
		reshade::register_event<reshade::addon_event::reshade_begin_effects>(on_begin_effects);
		reshade::register_event<reshade::addon_event::present>(on_present);
	}
	else if (reason == DLL_PROCESS_DETACH)
	{
		reshade::unregister_addon(mod);
		if (g_log) fclose(g_log);
	}
	return TRUE;
}
