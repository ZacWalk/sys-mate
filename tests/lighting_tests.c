/* SysMate by Zac Walker
 *
 * Lighting suite: pure-C unit tests for hex/HSV color conversion, EVision V1 packet framing, checksums and 126-LED
 * custom fill chunks, Xenta 1D57 and RGB Fusion reports, cross-device sync mapping, and telemetry load-band
 * hysteresis. Runs headlessly on all platforms without touching real USB hardware. */

#include "sm_test.h"

#include "native.h"

#include <string.h>

static void test_hex_and_hsv_roundtrip(dd_test* t)
{
	char hex[8];
	sm_rgb_color c = {0};
	double h = 0.0;
	double s = 0.0;
	double v = 0.0;

	DD_EXPECT_EQ_U64(t, 7, sm_rgb_format_hex((sm_rgb_color){0, 180, 255, 0}, hex));
	DD_EXPECT_STR(t, "#00B4FF", dd_string_cstr(hex));

	DD_EXPECT(t, sm_rgb_parse_hex(dd_string_cstr("  #00b4ff  "), &c));
	DD_EXPECT_EQ_U64(t, 0, c.r);
	DD_EXPECT_EQ_U64(t, 180, c.g);
	DD_EXPECT_EQ_U64(t, 255, c.b);

	DD_EXPECT(t, sm_rgb_parse_hex(dd_string_cstr("FF6000"), &c));
	DD_EXPECT_EQ_U64(t, 255, c.r);
	DD_EXPECT_EQ_U64(t, 96, c.g);
	DD_EXPECT_EQ_U64(t, 0, c.b);

	DD_EXPECT(t, !sm_rgb_parse_hex(dd_string_cstr("#12345"), &c));
	DD_EXPECT(t, !sm_rgb_parse_hex(dd_string_cstr("#GGGGGG"), &c));
	DD_EXPECT(t, !sm_rgb_parse_hex(dd_string_cstr(""), &c));

	c = sm_hsv_to_rgb(180.0, 1.0, 1.0);
	DD_EXPECT_EQ_U64(t, 0, c.r);
	DD_EXPECT_EQ_U64(t, 255, c.g);
	DD_EXPECT_EQ_U64(t, 255, c.b);

	sm_rgb_to_hsv(c, &h, &s, &v);
	DD_EXPECT_NEAR(t, 180.0, h, 0.5);
	DD_EXPECT_NEAR(t, 1.0, s, 1e-6);
	DD_EXPECT_NEAR(t, 1.0, v, 1e-6);

	c = sm_hsv_to_rgb(-60.0, 1.0, 1.0); /* wraps to 300 deg magenta */
	DD_EXPECT_EQ_U64(t, 255, c.r);
	DD_EXPECT_EQ_U64(t, 0, c.g);
	DD_EXPECT_EQ_U64(t, 255, c.b);

	sm_rgb_to_hsv((sm_rgb_color){128, 128, 128, 0}, &h, &s, &v);
	DD_EXPECT_NEAR(t, 0.0, s, 1e-6);
	DD_EXPECT_NEAR(t, 128.0 / 255.0, v, 1e-4);
}

static void test_evision_packet_and_config(dd_test* t)
{
	uint8_t pkt[SM_EVISION_PACKET_SIZE];
	uint8_t cfg[SM_EVISION_CONFIG_SIZE];
	sm_lighting_state in;
	sm_lighting_state out;
	uint16_t sum = 0;
	size_t i;

	memset(&in, 0, sizeof in);
	in.mode = SM_EVISION_MODE_BREATHING;
	in.color = (sm_rgb_color){0, 180, 255, 0};
	in.brightness = 4;
	in.speed = 4; /* wire speed = 5 - 4 = 1 */
	in.direction = 1;
	in.random_color = true;

	sm_evision_encode_config(&in, cfg);
	DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_BREATHING, cfg[0]);
	DD_EXPECT_EQ_U64(t, 4, cfg[1]);
	DD_EXPECT_EQ_U64(t, 1, cfg[2]);
	DD_EXPECT_EQ_U64(t, 1, cfg[3]);
	DD_EXPECT_EQ_U64(t, 1, cfg[4]);
	DD_EXPECT_EQ_U64(t, 0, cfg[5]);
	DD_EXPECT_EQ_U64(t, 180, cfg[6]);
	DD_EXPECT_EQ_U64(t, 255, cfg[7]);

	out = sm_evision_decode_config(cfg, sizeof cfg);
	DD_EXPECT_EQ_U64(t, in.mode, out.mode);
	DD_EXPECT_EQ_U64(t, in.brightness, out.brightness);
	DD_EXPECT_EQ_U64(t, in.speed, out.speed);
	DD_EXPECT_EQ_U64(t, in.direction, out.direction);
	DD_EXPECT(t, out.random_color);
	DD_EXPECT_EQ_U64(t, in.color.r, out.color.r);
	DD_EXPECT_EQ_U64(t, in.color.g, out.color.g);
	DD_EXPECT_EQ_U64(t, in.color.b, out.color.b);

	/* Synthetic Off encodes Static with brightness 0 and decodes back to Off. */
	in.mode = SM_EVISION_MODE_OFF;
	in.brightness = 5;
	sm_evision_encode_config(&in, cfg);
	DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_STATIC, cfg[0]);
	DD_EXPECT_EQ_U64(t, 0, cfg[1]);
	out = sm_evision_decode_config(cfg, sizeof cfg);
	DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_OFF, out.mode);
	DD_EXPECT_EQ_U64(t, 0, out.brightness);

	/* Wire packet layout and 16-bit LE checksum over bytes 3..63. */
	sm_evision_build_packet(0x06, 0x0000, 8, cfg, sizeof cfg, pkt);
	DD_EXPECT_EQ_U64(t, 0x04, pkt[0]);
	DD_EXPECT_EQ_U64(t, 0x06, pkt[3]);
	DD_EXPECT_EQ_U64(t, 0x08, pkt[4]);
	for (i = 3; i < SM_EVISION_PACKET_SIZE; ++i)
	{
		sum = (uint16_t)(sum + pkt[i]);
	}
	DD_EXPECT_EQ_U64(t, (uint64_t)(sum & 0xFFu), pkt[1]);
	DD_EXPECT_EQ_U64(t, (uint64_t)((sum >> 8) & 0xFFu), pkt[2]);

	/* 7 custom fill chunks covering 126 LEDs x 3 bytes = 378 bytes. */
	for (i = 0; i < SM_EVISION_CUSTOM_CHUNKS; ++i)
	{
		const uint16_t expected_offset = (uint16_t)(i * SM_EVISION_CUSTOM_CHUNK_SIZE);
		sm_evision_build_custom_fill_packet((sm_rgb_color){0x12, 0x34, 0x56, 0}, i, pkt);
		DD_EXPECT_EQ_U64(t, 0x04, pkt[0]);
		DD_EXPECT_EQ_U64(t, 0x11, pkt[3]);
		DD_EXPECT_EQ_U64(t, SM_EVISION_CUSTOM_CHUNK_SIZE, pkt[4]);
		DD_EXPECT_EQ_U64(t, expected_offset, (uint64_t)(pkt[5] | ((uint16_t)pkt[6] << 8)));
		DD_EXPECT_EQ_U64(t, 0x12, pkt[8]);
		DD_EXPECT_EQ_U64(t, 0x34, pkt[9]);
		DD_EXPECT_EQ_U64(t, 0x56, pkt[10]);
	}
}

static void test_xenta_grant_rmw_and_decode(dd_test* t)
{
	uint8_t grant[SM_XENTA_GRANT_REPORT_SIZE];
	uint8_t report[SM_XENTA_LIGHT_REPORT_SIZE];
	const uint8_t base[SM_XENTA_LIGHT_REPORT_SIZE] = {0x05, 0x0F, 0x02, 0x01, 0xA3, 0xB8, 0xFF, 0x00,
	                                                  0x00, 0x07, 0x06, 0x00, 0x00, 0x00, 0x00};
	sm_lighting_state st;
	sm_lighting_state decoded;
	uint16_t sum = 0;
	size_t i;

	sm_xenta_build_read_grant(0x05, SM_XENTA_LIGHT_REPORT_SIZE, grant);
	DD_EXPECT_EQ_U64(t, 0xA0, grant[0]);
	DD_EXPECT_EQ_U64(t, 0x05, grant[1]);
	DD_EXPECT_EQ_U64(t, SM_XENTA_LIGHT_REPORT_SIZE, grant[2]);
	DD_EXPECT_EQ_U64(t, 0x01, grant[4]);

	memset(&st, 0, sizeof st);
	st.mode = SM_XENTA_MODE_NEON;
	st.color = (sm_rgb_color){0x10, 0xA0, 0xF0, 0};
	st.brightness = 6;
	st.speed = 4;

	/* Low-nibble mode (Rapture Cobra 1D57:FA61) preserves profile, deep-sleep nibbles, sleep & debounce. */
	sm_xenta_build_lighting_report(&st, base, sizeof base, false, report);
	DD_EXPECT_EQ_U64(t, 0x05, report[0]);
	DD_EXPECT_EQ_U64(t, 0x0F, report[1]);
	DD_EXPECT_EQ_U64(t, 0x02, report[2]); /* profile preserved */
	DD_EXPECT_EQ_U64(t, 0x03, report[3]); /* low nibble Neon */
	DD_EXPECT_EQ_U64(t, 0xA4, report[4]); /* upper nibble 0xA preserved, speed=4 */
	DD_EXPECT_EQ_U64(t, 0xB6, report[5]); /* upper nibble 0xB preserved, brightness=6 */
	DD_EXPECT_EQ_U64(t, 0x10, report[6]);
	DD_EXPECT_EQ_U64(t, 0xA0, report[7]);
	DD_EXPECT_EQ_U64(t, 0xF0, report[8]);
	DD_EXPECT_EQ_U64(t, 0x07, report[9]);  /* sleep timer preserved */
	DD_EXPECT_EQ_U64(t, 0x06, report[10]); /* debounce preserved */
	for (i = 3; i <= 10; ++i)
	{
		sum = (uint16_t)(sum + report[i]);
	}
	DD_EXPECT_EQ_U64(t, (uint64_t)((sum >> 8) & 0xFFu), report[11]);
	DD_EXPECT_EQ_U64(t, (uint64_t)(sum & 0xFFu), report[12]);

	DD_EXPECT(t, sm_xenta_decode_lighting_report(report, sizeof report, false, &decoded));
	DD_EXPECT_EQ_U64(t, SM_XENTA_MODE_NEON, decoded.mode);
	DD_EXPECT_EQ_U64(t, 4, decoded.speed);
	DD_EXPECT_EQ_U64(t, 6, decoded.brightness);
	DD_EXPECT_EQ_U64(t, 0x10, decoded.color.r);
	DD_EXPECT_EQ_U64(t, 0xA0, decoded.color.g);
	DD_EXPECT_EQ_U64(t, 0xF0, decoded.color.b);

	/* High-nibble variant (1D57:FA60) encodes mode in upper nibble and auto-decodes cleanly. */
	sm_xenta_build_lighting_report(&st, base, sizeof base, true, report);
	DD_EXPECT_EQ_U64(t, 0x30, report[3]);
	DD_EXPECT(t, sm_xenta_decode_lighting_report(report, sizeof report, false, &decoded));
	DD_EXPECT_EQ_U64(t, SM_XENTA_MODE_NEON, decoded.mode);
}

static void test_modes_palette_and_sync_mapping(dd_test* t)
{
	size_t count = 0;
	sm_lighting_device kb;
	sm_lighting_device mouse;
	sm_lighting_state src;
	sm_lighting_state mapped;

	DD_EXPECT(t, sm_lighting_modes(SM_LIGHTING_EVISION_V1, &count) != NULL && count == 20);
	DD_EXPECT(t, sm_lighting_modes(SM_LIGHTING_XENTA_1D57, &count) != NULL && count == 7);
	DD_EXPECT(t, sm_lighting_palette(&count) != NULL && count == SM_LIGHTING_PALETTE_COUNT);
	DD_EXPECT(t, sm_lighting_find_mode_id(SM_LIGHTING_EVISION_V1, dd_string_cstr("BREATHING")) != NULL);
	DD_EXPECT(t, sm_lighting_find_mode_id(SM_LIGHTING_XENTA_1D57, dd_string_cstr("Neon")) != NULL);

	memset(&kb, 0, sizeof kb);
	kb.kind = SM_LIGHTING_KEYBOARD;
	kb.protocol = SM_LIGHTING_EVISION_V1;
	kb.min_brightness = 0;
	kb.max_brightness = 5;
	kb.min_speed = 1;
	kb.max_speed = 5;

	memset(&mouse, 0, sizeof mouse);
	mouse.kind = SM_LIGHTING_MOUSE;
	mouse.protocol = SM_LIGHTING_XENTA_1D57;
	mouse.min_brightness = 1;
	mouse.max_brightness = 8;
	mouse.min_speed = 1;
	mouse.max_speed = 5;

	memset(&src, 0, sizeof src);
	src.mode = SM_EVISION_MODE_BREATHING;
	src.color = (sm_rgb_color){255, 32, 48, 0};
	src.brightness = 5;
	src.speed = 4;

	mapped = sm_lighting_map_synced(&kb, &src, &mouse);
	DD_EXPECT_EQ_U64(t, SM_XENTA_MODE_BREATHING, mapped.mode);
	DD_EXPECT_EQ_U64(t, 8, mapped.brightness);
	DD_EXPECT_EQ_U64(t, 4, mapped.speed);
	DD_EXPECT_EQ_U64(t, 255, mapped.color.r);

	src.mode = SM_EVISION_MODE_OFF;
	src.brightness = 0;
	mapped = sm_lighting_map_synced(&kb, &src, &mouse);
	DD_EXPECT_EQ_U64(t, SM_XENTA_MODE_OFF, mapped.mode);
	DD_EXPECT_EQ_U64(t, 1, mapped.brightness);

	/* Reverse: Xenta Neon -> EVision Wave Long. */
	src.mode = SM_XENTA_MODE_NEON;
	src.brightness = 4;
	mapped = sm_lighting_map_synced(&mouse, &src, &kb);
	DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_WAVE_LONG, mapped.mode);
	DD_EXPECT(t, mapped.brightness >= 2 && mapped.brightness <= 3);
}

static void test_lamparray_solid_and_sync(dd_test* t)
{
	const sm_lighting_device lamp = {.kind = SM_LIGHTING_CHASSIS,
	                                 .protocol = SM_LIGHTING_LAMP_ARRAY,
	                                 .max_brightness = 100};
	const sm_lighting_device keyboard = {.protocol = SM_LIGHTING_EVISION_V1,
	                                     .max_brightness = 5,
	                                     .max_speed = 5,
	                                     .min_speed = 1};
	const sm_lighting_state wave = {.mode = SM_EVISION_MODE_WAVE_LONG,
	                                .color = {15, 80, 255, 0},
	                                .brightness = 3,
	                                .speed = 5,
	                                .direction = 1,
	                                .random_color = true};
	sm_lighting_state mapped = sm_lighting_map_synced(&keyboard, &wave, &lamp);
	sm_lighting_state back = sm_lighting_map_synced(&lamp, &mapped, &keyboard);
	DD_EXPECT_EQ_U64(t, SM_LIGHTING_SOLID_STATIC, mapped.mode);
	DD_EXPECT_EQ_U64(t, 60, mapped.brightness);
	DD_EXPECT_EQ_U64(t, 80, mapped.color.g);
	DD_EXPECT_EQ_U64(t, 0, mapped.speed);
	DD_EXPECT_EQ_U64(t, 0, mapped.direction);
	DD_EXPECT(t, !mapped.random_color);
	DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_STATIC, back.mode);
	DD_EXPECT_EQ_U64(t, 3, back.brightness);
	DD_EXPECT_EQ_U64(t, 80, back.color.g);

	sm_lighting_state_off(&lamp, &mapped);
	DD_EXPECT(t, sm_lighting_state_is_off(&lamp, &mapped));
	back = sm_lighting_map_synced(&lamp, &mapped, &keyboard);
	DD_EXPECT_EQ_U64(t, SM_EVISION_MODE_OFF, back.mode);
	DD_EXPECT_EQ_U64(t, 0, back.brightness);
	sm_lighting_state_solid(&lamp, &mapped);
	DD_EXPECT(t, !sm_lighting_state_is_off(&lamp, &mapped));
	DD_EXPECT_EQ_U64(t, 100, mapped.brightness);
	DD_EXPECT_EQ_U64(t, 80, mapped.color.g);
}

static void test_rgb_fusion_reports(dd_test* t)
{
	uint8_t reports[SM_RGB_FUSION_REPORT_COUNT][SM_RGB_FUSION_REPORT_SIZE];
	uint8_t expected[64] = {0xCC, [11] = 0x01, [12] = 45, [14] = 0xCD, [15] = 0x5E, [16] = 0x27};
	const uint8_t apply[64] = {0xCC, 0x28, 0xFF};
	const uint8_t channel_masks[] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80};
	sm_lighting_state state = {.mode = SM_LIGHTING_SOLID_STATIC, .color = {0x27, 0x5E, 0xCD, 0}, .brightness = 50};

	memset(reports, 0xA5, sizeof reports);
	DD_EXPECT(t, sm_rgb_fusion_build_reports(&state, reports));
	for (size_t i = 0; i < sizeof channel_masks; ++i)
	{
		expected[1] = (uint8_t)(0x20 + i);
		expected[2] = channel_masks[i];
		DD_EXPECT(t, memcmp(expected, reports[i], sizeof expected) == 0);
	}
	DD_EXPECT(t, memcmp(apply, reports[8], sizeof apply) == 0);

	state.brightness = 100;
	DD_EXPECT(t, sm_rgb_fusion_build_reports(&state, reports));
	DD_EXPECT_EQ_U64(t, 90, reports[7][12]);

	state.mode = SM_LIGHTING_SOLID_OFF;
	DD_EXPECT(t, sm_rgb_fusion_build_reports(&state, reports));
	expected[12] = expected[14] = expected[15] = expected[16] = 0;
	DD_EXPECT(t, memcmp(expected, reports[7], sizeof expected) == 0);
	state.mode = SM_LIGHTING_SOLID_STATIC;
	state.brightness = 0;
	DD_EXPECT(t, sm_rgb_fusion_build_reports(&state, reports));
	DD_EXPECT(t, memcmp(expected, reports[7], sizeof expected) == 0);

	state.brightness = 101;
	DD_EXPECT(t, !sm_rgb_fusion_build_reports(&state, reports));
	state.brightness = 100;
	state.mode = SM_EVISION_MODE_BREATHING;
	DD_EXPECT(t, !sm_rgb_fusion_build_reports(&state, reports));
}

static void test_rgb_fusion_sync(dd_test* t)
{
	const sm_lighting_device board = {.protocol = SM_LIGHTING_RGB_FUSION, .max_brightness = 100};
	const sm_lighting_device keyboard = {.protocol = SM_LIGHTING_EVISION_V1, .max_brightness = 5};
	sm_lighting_state wave = {.mode = SM_EVISION_MODE_WAVE_LONG, .color = {15, 80, 255, 0}, .brightness = 2};
	sm_lighting_state mapped = sm_lighting_map_synced(&keyboard, &wave, &board);
	DD_EXPECT_EQ_U64(t, SM_LIGHTING_SOLID_STATIC, mapped.mode);
	DD_EXPECT_EQ_U64(t, 40, mapped.brightness);
	DD_EXPECT_EQ_U64(t, 80, mapped.color.g);
	sm_lighting_state_off(&keyboard, &wave);
	mapped = sm_lighting_map_synced(&keyboard, &wave, &board);
	DD_EXPECT_EQ_U64(t, SM_LIGHTING_SOLID_OFF, mapped.mode);
	DD_EXPECT_EQ_U64(t, 0, mapped.brightness);
}

static void test_a_draft_follows_the_first_read(dd_test* t)
{
	sm_lighting_device before = {.state = {.mode = 6, .color = {0, 180, 255, 0}, .brightness = 4, .speed = 3},
	                             .state_pending = true};
	sm_lighting_device after = {.state = {.mode = 2, .color = {10, 20, 30, 0}, .brightness = 2, .speed = 5}};
	sm_lighting_state draft = before.state;
	draft.color.r = 200;
	DD_EXPECT(t, sm_lighting_draft_outdated(&before, &after, &draft));

	/* Still being read: the edit stays until there is a state to replace it. */
	after.state_pending = true;
	DD_EXPECT(t, !sm_lighting_draft_outdated(&before, &after, &draft));

	/* A state that was read keeps the edit made to it, and an unedited draft follows a new reading. */
	before.state_pending = false;
	after.state_pending = false;
	DD_EXPECT(t, !sm_lighting_draft_outdated(&before, &after, &draft));
	draft = before.state;
	DD_EXPECT(t, sm_lighting_draft_outdated(&before, &after, &draft));
}

static void test_load_band_hysteresis(dd_test* t)
{
	const sm_rgb_color c0 = sm_lighting_load_color(0);
	const sm_rgb_color c1 = sm_lighting_load_color(1);
	const sm_rgb_color c2 = sm_lighting_load_color(2);
	const sm_rgb_color c3 = sm_lighting_load_color(3);

	DD_EXPECT_EQ_I64(t, 0, sm_lighting_load_band(10.0, -1));
	DD_EXPECT_EQ_I64(t, 1, sm_lighting_load_band(45.0, -1));
	DD_EXPECT_EQ_I64(t, 2, sm_lighting_load_band(70.0, -1));
	DD_EXPECT_EQ_I64(t, 3, sm_lighting_load_band(95.0, -1));

	/* Hysteresis (+/-3%) prevents chattering right around 30%, 60%, 82%. */
	DD_EXPECT_EQ_I64(t, 0, sm_lighting_load_band(32.5, 0));
	DD_EXPECT_EQ_I64(t, 1, sm_lighting_load_band(33.5, 0));
	DD_EXPECT_EQ_I64(t, 1, sm_lighting_load_band(27.5, 1));
	DD_EXPECT_EQ_I64(t, 0, sm_lighting_load_band(26.5, 1));
	DD_EXPECT_EQ_I64(t, 2, sm_lighting_load_band(84.5, 2));
	DD_EXPECT_EQ_I64(t, 3, sm_lighting_load_band(85.5, 2));

	DD_EXPECT(t, c0.g != c1.g || c0.b != c1.b);
	DD_EXPECT(t, c1.r != c2.r);
	DD_EXPECT(t, c2.g != c3.g);
}

static const dd_test_case lighting_cases[] = {
	{"hex_and_hsv_roundtrip", test_hex_and_hsv_roundtrip},
	{"evision_packet_and_config", test_evision_packet_and_config},
	{"xenta_grant_rmw_and_decode", test_xenta_grant_rmw_and_decode},
	{"modes_palette_and_sync_mapping", test_modes_palette_and_sync_mapping},
	{"lamparray_solid_and_sync", test_lamparray_solid_and_sync},
	{"rgb_fusion_reports", test_rgb_fusion_reports},
	{"rgb_fusion_sync", test_rgb_fusion_sync},
	{"a_draft_follows_the_first_read", test_a_draft_follows_the_first_read},
	{"load_band_hysteresis", test_load_band_hysteresis},
};

const dd_test_suite sm_lighting_suite = {"lighting", lighting_cases, sizeof lighting_cases / sizeof lighting_cases[0]};
