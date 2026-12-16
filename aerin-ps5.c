// Aerin's PS5 helper, built on chiaki-ng's engine. Talks to a PS5 for Aerin, without a window.
// Copyright (C) 2026 the Aerin authors. Licensed under the GNU Affero General Public License v3 (see LICENSE);
// source: https://github.com/Fallen443/aerin-ps5
//   aerin-ps5 find <ip>                              is the PS5 there, and awake?
//   aerin-ps5 pair <ip> <account id base64> <code>   pairs this PC with the PS5, using the 8-digit code from its Remote Play settings
//   aerin-ps5 stream <ip> <regist key hex> <rp key hex> [720|1080]
//                                                    plays the PS5: writes what it sends to stdout, until stdin closes or says "stop"
//   aerin-ps5 psn-list                               the PS5s on a PlayStation account, for playing them over the internet
//   aerin-ps5 psn-stream <console id hex> <account id base64> [720|1080]
//                                                    plays a PS5 anywhere, through PlayStation's servers, like stream
//      Both take a PlayStation sign-in (an OAuth access token) in the environment variable AERIN_PSN_TOKEN, never on the command line.
//      Over the internet the PS5 needs no pairing code: it lets in its own account, and pairs itself as it connects.
//      stdin lines: "pad <buttons> <L2> <R2> <left x> <left y> <right x> <right y>" (chiaki-ng's buttons; triggers 0-255; sticks
//      -32768 to 32767, down and right positive), "idr" (a whole picture, please), "pin <digits>" (the PS5 user's login passcode,
//      after {"pinNeeded":true}), "stop"
// find and pair answer with one line of JSON. stream writes packets: one letter, the length (4 bytes, little-endian), then the data:
//   J  JSON about the session: {"connected":true}, {"audio":{channels, rate, frameSize}}, {"quit":"why", "error":bool}
//   V  one picture, H.264 with start codes, exactly as the PS5 sent it
//   A  one Opus packet of sound
#include <chiaki/discovery.h>
#include <chiaki/regist.h>
#include <chiaki/base64.h>
#include <chiaki/log.h>
#include <chiaki/session.h>
#include <chiaki/remote/holepunch.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static void hex(const uint8_t *b, size_t n, char *out) { for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]); out[2 * n] = 0; }
static void quiet(ChiakiLogLevel level, const char *msg, void *user) { (void)user; if (level & CHIAKI_LOG_ERROR) fprintf(stderr, "%s\n", msg); }

static volatile int found_it = 0;
static void found(ChiakiDiscoveryHost *host, void *user) {
	(void)user;
	if (found_it) return;
	found_it = 1;
	printf("{\"found\":true,\"name\":\"%s\",\"ps5\":%s,\"state\":\"%s\",\"firmware\":\"%s\",\"id\":\"%s\"}\n", host->host_name ? host->host_name : "", chiaki_discovery_host_is_ps5(host) ? "true" : "false",
		chiaki_discovery_host_state_string(host->state), host->system_version ? host->system_version : "", host->host_id ? host->host_id : "");
	fflush(stdout);
}

static int find(const char *ip, ChiakiLog *log) {
	ChiakiDiscovery discovery;
	if (chiaki_discovery_init(&discovery, log, AF_INET) != CHIAKI_ERR_SUCCESS) { puts("{\"error\":\"network\"}"); return 1; }
	ChiakiDiscoveryThread thread;
	chiaki_discovery_thread_start_oneshot(&thread, &discovery, found, NULL);
	struct sockaddr_in to = { 0 };
	to.sin_family = AF_INET;
	to.sin_port = htons(CHIAKI_DISCOVERY_PORT_PS5);
	to.sin_addr.s_addr = inet_addr(ip);
	ChiakiDiscoveryPacket packet = { 0 };
	packet.cmd = CHIAKI_DISCOVERY_CMD_SRCH;
	packet.protocol_version = CHIAKI_DISCOVERY_PROTOCOL_VERSION_PS5;
	for (int i = 0; i < 4 && !found_it; i++) { chiaki_discovery_send(&discovery, &packet, (struct sockaddr *)&to, sizeof(to)); Sleep(500); }
	chiaki_discovery_thread_stop(&thread);
	chiaki_discovery_fini(&discovery);
	if (!found_it) puts("{\"found\":false}");
	return 0;
}

static HANDLE done;
static int paired = 0;
static void regist_done(ChiakiRegistEvent *event, void *user) {
	(void)user;
	if (event->type == CHIAKI_REGIST_EVENT_TYPE_FINISHED_SUCCESS) {
		ChiakiRegisteredHost *h = event->registered_host;
		char regist_key[2 * CHIAKI_SESSION_AUTH_SIZE + 1], rp_key[33], mac[13];
		hex((const uint8_t *)h->rp_regist_key, CHIAKI_SESSION_AUTH_SIZE, regist_key);
		hex(h->rp_key, 16, rp_key);
		hex(h->server_mac, 6, mac);
		printf("{\"paired\":true,\"target\":%d,\"nickname\":\"%s\",\"mac\":\"%s\",\"registKey\":\"%s\",\"rpKey\":\"%s\",\"rpKeyType\":%u}\n", (int)h->target, h->server_nickname, mac, regist_key, rp_key, h->rp_key_type);
		paired = 1;
	} else printf("{\"paired\":false,\"why\":\"%s\"}\n", event->type == CHIAKI_REGIST_EVENT_TYPE_FINISHED_CANCELED ? "canceled" : "refused");
	fflush(stdout);
	SetEvent(done);
}

static int pair(const char *ip, const char *account, const char *code, ChiakiLog *log) {
	ChiakiRegistInfo info = { 0 };
	info.target = CHIAKI_TARGET_PS5_1;
	info.host = ip;
	info.broadcast = false;
	size_t n = sizeof(info.psn_account_id);
	if (chiaki_base64_decode(account, strlen(account), info.psn_account_id, &n) != CHIAKI_ERR_SUCCESS || n != sizeof(info.psn_account_id)) { puts("{\"paired\":false,\"why\":\"account\"}"); return 1; }
	if (strlen(code) != 8 || strspn(code, "0123456789") != 8) { puts("{\"paired\":false,\"why\":\"code\"}"); return 1; }
	info.pin = (uint32_t)strtoul(code, NULL, 10);
	done = CreateEventA(NULL, TRUE, FALSE, NULL);
	ChiakiRegist regist;
	if (chiaki_regist_start(&regist, log, &info, regist_done, NULL) != CHIAKI_ERR_SUCCESS) { puts("{\"paired\":false,\"why\":\"start\"}"); return 1; }
	if (WaitForSingleObject(done, 30000) != WAIT_OBJECT_0) { chiaki_regist_stop(&regist); puts("{\"paired\":false,\"why\":\"timeout\"}"); }
	chiaki_regist_fini(&regist);
	return paired ? 0 : 1;
}

// ---- stream ----
static CRITICAL_SECTION out_lock;
static void packet(char kind, const void *data, size_t size) {
	uint32_t n = (uint32_t)size;
	EnterCriticalSection(&out_lock);
	fwrite(&kind, 1, 1, stdout);
	fwrite(&n, 4, 1, stdout);
	if (size) fwrite(data, 1, size, stdout);
	fflush(stdout);
	LeaveCriticalSection(&out_lock);
}
static void say(const char *json) { packet('J', json, strlen(json)); }
static bool on_video(uint8_t *buf, size_t size, int32_t lost, bool recovered, void *user) { (void)lost; (void)recovered; (void)user; packet('V', buf, size); return true; }
static void on_audio_header(ChiakiAudioHeader *h, void *user) {
	(void)user;
	char json[160];
	snprintf(json, sizeof(json), "{\"audio\":{\"channels\":%u,\"rate\":%u,\"frameSize\":%u}}", h->channels, h->rate, h->frame_size);
	say(json);
}
static void on_audio(uint8_t *buf, size_t size, void *user) { (void)user; packet('A', buf, size); }
static HANDLE ended;
static void on_event(ChiakiEvent *e, void *user) {
	(void)user;
	char json[400];
	switch (e->type) {
		case CHIAKI_EVENT_CONNECTED: say("{\"connected\":true}"); break;
		case CHIAKI_EVENT_QUIT:
			snprintf(json, sizeof(json), "{\"quit\":\"%s\",\"error\":%s}", chiaki_quit_reason_string(e->quit.reason), chiaki_quit_reason_is_error(e->quit.reason) ? "true" : "false");
			say(json);
			SetEvent(ended);
			break;
		// The PS5's user has a login passcode: Aerin sends it back with "pin <digits>". wrong: the one before was wrong.
		case CHIAKI_EVENT_LOGIN_PIN_REQUEST: say(e->login_pin_request.pin_incorrect ? "{\"pinNeeded\":true,\"wrong\":true}" : "{\"pinNeeded\":true}"); break;
		default: break;
	}
}
static int unhex(const char *s, uint8_t *out, size_t n) {
	if (strlen(s) != 2 * n) return 0;
	for (size_t i = 0; i < n; i++) { unsigned v; if (sscanf(s + 2 * i, "%2x", &v) != 1) return 0; out[i] = (uint8_t)v; }
	return 1;
}
static DWORD WINAPI read_commands(LPVOID session) {
	char line[256];
	ChiakiControllerState pad;
	chiaki_controller_state_set_idle(&pad);
	int8_t finger = -1; // a real touchpad press always has a finger on the pad, and the PS5 ignores the press without one
	while (fgets(line, sizeof(line), stdin)) {
		if (!strncmp(line, "stop", 4)) break;
		unsigned buttons, l2, r2;
		int lx, ly, rx, ry;
		if (sscanf(line, "pad %u %u %u %d %d %d %d", &buttons, &l2, &r2, &lx, &ly, &rx, &ry) == 7) {
			pad.buttons = buttons & 0xffff;
			pad.l2_state = (uint8_t)(l2 > 255 ? 255 : l2);
			pad.r2_state = (uint8_t)(r2 > 255 ? 255 : r2);
			#define STICK(v) (int16_t)((v) < -32768 ? -32768 : (v) > 32767 ? 32767 : (v))
			pad.left_x = STICK(lx); pad.left_y = STICK(ly); pad.right_x = STICK(rx); pad.right_y = STICK(ry);
			int clicked = !!(pad.buttons & CHIAKI_CONTROLLER_BUTTON_TOUCHPAD);
			if (clicked && finger < 0) { // finger down first, then the click, like a real controller
				pad.buttons &= ~CHIAKI_CONTROLLER_BUTTON_TOUCHPAD;
				finger = chiaki_controller_state_start_touch(&pad, 960, 540); // the middle of the DualSense's 1920 x 1080 pad
				chiaki_session_set_controller_state((ChiakiSession *)session, &pad);
				Sleep(10);
				pad.buttons |= CHIAKI_CONTROLLER_BUTTON_TOUCHPAD;
			}
			chiaki_session_set_controller_state((ChiakiSession *)session, &pad);
			if (!clicked && finger >= 0) { // the click is let go, then the finger lifts
				Sleep(10);
				chiaki_controller_state_stop_touch(&pad, (uint8_t)finger);
				finger = -1;
				chiaki_session_set_controller_state((ChiakiSession *)session, &pad);
			}
			continue;
		}
		if (!strncmp(line, "idr", 3)) chiaki_session_request_idr((ChiakiSession *)session);
		if (!strncmp(line, "pin ", 4)) { // the login passcode: digits only
			char pin[16] = { 0 };
			size_t n = 0;
			for (const char *c = line + 4; *c && n < sizeof(pin) - 1; c++) if (*c >= '0' && *c <= '9') pin[n++] = *c;
			if (n) chiaki_session_set_login_pin((ChiakiSession *)session, (const uint8_t *)pin, n);
		}
	}
	SetEvent(ended); // stdin closed: Aerin is done with it
	return 0;
}
static DWORD WINAPI give_up(LPVOID unused) { (void)unused; Sleep(3000); fflush(stdout); ExitProcess(0); return 0; }
// ---- waking it ----
// How the PS5 answers right now: 0 no answer, 1 in rest mode, 2 awake.
static volatile int heard = 0;
static void heard_state(ChiakiDiscoveryHost *host, void *user) { (void)user; if (!heard) heard = host->state == CHIAKI_DISCOVERY_HOST_STATE_READY ? 2 : 1; }
static int state_of(const char *ip, ChiakiLog *log) {
	ChiakiDiscovery discovery;
	if (chiaki_discovery_init(&discovery, log, AF_INET) != CHIAKI_ERR_SUCCESS) return 0;
	heard = 0;
	ChiakiDiscoveryThread thread;
	chiaki_discovery_thread_start_oneshot(&thread, &discovery, heard_state, NULL);
	struct sockaddr_in to = { 0 };
	to.sin_family = AF_INET;
	to.sin_port = htons(CHIAKI_DISCOVERY_PORT_PS5);
	to.sin_addr.s_addr = inet_addr(ip);
	ChiakiDiscoveryPacket packet = { 0 };
	packet.cmd = CHIAKI_DISCOVERY_CMD_SRCH;
	packet.protocol_version = CHIAKI_DISCOVERY_PROTOCOL_VERSION_PS5;
	for (int i = 0; i < 4 && !heard; i++) { chiaki_discovery_send(&discovery, &packet, (struct sockaddr *)&to, sizeof(to)); Sleep(250); }
	chiaki_discovery_thread_stop(&thread);
	chiaki_discovery_fini(&discovery);
	return heard;
}
// A PS5 in rest mode is woken the way Remote Play apps do it (its "Enable Turning On PS5 from Network" must be on), with
// the pairing's key as the credential. Returns 1 once it's awake.
static int wake(const char *ip, const uint8_t *regist_key, ChiakiLog *log) {
	int now = state_of(ip, log);
	if (now == 2) return 1;
	char key[CHIAKI_SESSION_AUTH_SIZE + 1] = { 0 };
	memcpy(key, regist_key, CHIAKI_SESSION_AUTH_SIZE);
	uint64_t credential = strtoull(key, NULL, 16);
	say(now == 1 ? "{\"waking\":true}" : "{\"waking\":true,\"silent\":true}");
	for (int tries = 0; tries < 45; tries++) { // about a minute: a PS5 takes 15-30 seconds to wake
		if (tries % 5 == 0) chiaki_discovery_wakeup(log, NULL, ip, credential, true);
		Sleep(1000);
		if (state_of(ip, log) == 2) { Sleep(8000); return 1; } // awake; Remote Play is ready several seconds later (2 was too few)
	}
	return 0;
}

static int play(ChiakiConnectInfo *connect, int lines, ChiakiLog *log);
static int stream(const char *ip, const char *regist_key, const char *rp_key, int lines, ChiakiLog *log) {
	_setmode(_fileno(stdout), _O_BINARY);
	InitializeCriticalSection(&out_lock);
	ended = CreateEventA(NULL, TRUE, FALSE, NULL);
	ChiakiConnectInfo info;
	memset(&info, 0, sizeof(info));
	info.ps5 = true;
	info.host = ip;
	if (!unhex(regist_key, (uint8_t *)info.regist_key, sizeof(info.regist_key)) || !unhex(rp_key, info.morning, sizeof(info.morning))) { say("{\"quit\":\"bad keys\",\"error\":true}"); return 1; }
	if (!wake(ip, (const uint8_t *)info.regist_key, log)) { say("{\"quit\":\"The PS5 didn't wake up\",\"error\":true}"); return 1; }
	return play(&info, lines, log);
}
// What both ways of playing share, once the connection is set up.
static int play(ChiakiConnectInfo *connect, int lines, ChiakiLog *log) {
	ChiakiConnectInfo info = *connect;
	chiaki_connect_video_profile_preset(&info.video_profile, lines == 720 ? CHIAKI_VIDEO_RESOLUTION_PRESET_720p : CHIAKI_VIDEO_RESOLUTION_PRESET_1080p, CHIAKI_VIDEO_FPS_PRESET_60);
	info.video_profile.codec = CHIAKI_CODEC_H264; // every browser plays it
	info.video_profile_auto_downgrade = true;
	info.enable_dualsense = true;
	info.packet_loss_max = 0.05;
	info.enable_idr_on_fec_failure = true;
	static ChiakiSession session;
	if (chiaki_session_init(&session, &info, log) != CHIAKI_ERR_SUCCESS) { say("{\"quit\":\"init\",\"error\":true}"); return 1; }
	chiaki_session_set_event_cb(&session, on_event, NULL);
	chiaki_session_set_video_sample_cb(&session, on_video, NULL);
	ChiakiAudioSink sink = { .user = NULL, .header_cb = on_audio_header, .frame_cb = on_audio };
	chiaki_session_set_audio_sink(&session, &sink);
	if (chiaki_session_start(&session) != CHIAKI_ERR_SUCCESS) { say("{\"quit\":\"start\",\"error\":true}"); return 1; }
	CreateThread(NULL, 0, read_commands, &session, 0, NULL);
	WaitForSingleObject(ended, INFINITE);
	CreateThread(NULL, 0, give_up, NULL, 0, NULL); // stopping must never hang: Aerin waits for this to exit
	chiaki_session_stop(&session);
	chiaki_session_join(&session);
	chiaki_session_fini(&session);
	return 0;
}

// ---- over the internet, through PlayStation's servers ----
static void json_text(const char *s) {
	putchar('"');
	for (; *s; s++) { if (*s == '"' || *s == '\\') printf("\\%c", *s); else if ((unsigned char)*s < 0x20) printf("\\u%04x", *s); else putchar(*s); }
	putchar('"');
}
static int psn_list(ChiakiLog *log) {
	const char *token = getenv("AERIN_PSN_TOKEN");
	if (!token || !*token) { puts("{\"error\":\"no sign-in\"}"); return 1; }
	ChiakiHolepunchDeviceInfo *devices = NULL;
	size_t n = 0;
	ChiakiErrorCode err = chiaki_holepunch_list_devices(token, CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS5, &devices, &n, log);
	if (err != CHIAKI_ERR_SUCCESS) { printf("{\"error\":"); json_text(chiaki_error_string(err)); puts("}"); return 1; }
	printf("{\"consoles\":[");
	for (size_t i = 0; i < n; i++) {
		char id[65];
		hex(devices[i].device_uid, sizeof(devices[i].device_uid), id);
		char name[33];
		memcpy(name, devices[i].device_name, 32);
		name[32] = 0;
		printf("%s{\"id\":\"%s\",\"name\":", i ? "," : "", id);
		json_text(name);
		printf(",\"remotePlay\":%s}", devices[i].remoteplay_enabled ? "true" : "false");
	}
	puts("]}");
	fflush(stdout);
	if (devices) chiaki_holepunch_free_device_list(&devices);
	return 0;
}
static int psn_stream(const char *console, const char *account, int lines, ChiakiLog *log) {
	_setmode(_fileno(stdout), _O_BINARY);
	InitializeCriticalSection(&out_lock);
	ended = CreateEventA(NULL, TRUE, FALSE, NULL);
	const char *token = getenv("AERIN_PSN_TOKEN");
	if (!token || !*token) { say("{\"quit\":\"Sign in to PlayStation first\",\"error\":true}"); return 1; }
	ChiakiConnectInfo info;
	memset(&info, 0, sizeof(info));
	info.ps5 = true;
	info.host = "psn"; // not used: PlayStation's servers say where the PS5 is
	uint8_t duid[32];
	if (!unhex(console, duid, sizeof(duid))) { say("{\"quit\":\"bad console id\",\"error\":true}"); return 1; }
	size_t account_size = sizeof(info.psn_account_id);
	if (chiaki_base64_decode(account, strlen(account), info.psn_account_id, &account_size) != CHIAKI_ERR_SUCCESS || account_size != sizeof(info.psn_account_id)) {
		say("{\"quit\":\"bad account id\",\"error\":true}");
		return 1;
	}
	say("{\"reaching\":true}"); // finding the PS5 through PlayStation's servers, and waking it: up to half a minute
	ChiakiHolepunchSession hp = chiaki_holepunch_session_init(token, log);
	if (!hp) { say("{\"quit\":\"PlayStation's servers couldn't be reached\",\"error\":true}"); return 1; }
	ChiakiErrorCode err;
	const char *step = "";
	if ((err = chiaki_holepunch_upnp_discover(hp)) != CHIAKI_ERR_SUCCESS) step = "looking for the router";
	else if ((err = chiaki_holepunch_session_create(hp)) != CHIAKI_ERR_SUCCESS) step = "starting with PlayStation's servers";
	else if ((err = holepunch_session_create_offer(hp)) != CHIAKI_ERR_SUCCESS) step = "starting with PlayStation's servers";
	else if ((err = chiaki_holepunch_session_start(hp, duid, CHIAKI_HOLEPUNCH_CONSOLE_TYPE_PS5)) != CHIAKI_ERR_SUCCESS) step = "asking the PS5";
	else if ((err = chiaki_holepunch_session_punch_hole(hp, CHIAKI_HOLEPUNCH_PORT_TYPE_CTRL)) != CHIAKI_ERR_SUCCESS) step = "connecting to the PS5";
	if (err != CHIAKI_ERR_SUCCESS) {
		char why[200];
		snprintf(why, sizeof(why), "{\"quit\":\"Couldn't reach the PS5 (%s: %s)\",\"error\":true,\"psn\":true}", step, chiaki_error_string(err));
		say(why);
		chiaki_holepunch_session_fini(hp);
		return 1;
	}
	info.holepunch_session = hp; // the session pairs itself through it, then plays; it finishes hp too
	return play(&info, lines, log);
}

int main(int argc, char **argv) {
	if (chiaki_lib_init() != CHIAKI_ERR_SUCCESS) { puts("{\"error\":\"engine\"}"); return 1; }
	ChiakiLog log;
	chiaki_log_init(&log, CHIAKI_LOG_ALL & ~CHIAKI_LOG_VERBOSE, quiet, NULL);
	if (argc == 3 && !strcmp(argv[1], "find")) return find(argv[2], &log);
	if (argc == 5 && !strcmp(argv[1], "pair")) return pair(argv[2], argv[3], argv[4], &log);
	if ((argc == 5 || argc == 6) && !strcmp(argv[1], "stream")) return stream(argv[2], argv[3], argv[4], argc == 6 ? atoi(argv[5]) : 1080, &log);
	if (argc == 2 && !strcmp(argv[1], "psn-list")) return psn_list(&log);
	if ((argc == 4 || argc == 5) && !strcmp(argv[1], "psn-stream")) return psn_stream(argv[2], argv[3], argc == 5 ? atoi(argv[4]) : 1080, &log);
	fputs("aerin-ps5 find <ip> | pair <ip> <account id> <code> | stream <ip> <regist key> <rp key> [720|1080] | psn-list | psn-stream <console id> <account id> [720|1080]\n", stderr);
	return 2;
}
