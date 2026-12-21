/*
 * A short sound when a tap does something: sound.conf "tap=" off (the
 * standard), click, beep or the name of a WAV file in SOUND_DIR (without
 * .wav), at the volume of the sound setting ("volume=").
 *
 * Played from here, not by starting toon-sound, so that it comes with the
 * tap: toon-sound takes about 70 ms on a Toon 2 and 330 ms on a Toon 1.
 * In a thread of its own, so the screen does not wait for the sound:
 *   Toon 2: the samples go straight into the co-processor's sound ring
 *     (as toon-sound does, see toon-m4's shared.h).
 *   Toon 1: ALSA, through libasound loaded when it is first needed.
 * Both take toon-sound's lock without waiting: while another sound plays
 * (a notification, an app) the tap makes none.
 *
 * "Does something": the object tapped, or the one its tap goes to, has a
 * handler for a click, a long press or a changed value. A tap on an empty
 * part of a page, scrolling and the touch that wakes the screen make none.
 */
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ui.h"
#include "src/misc/lv_event_private.h"	/* the filter of a handler (LVGL 9.2) */

#define SOUND_CONF	"/mnt/data/toon-os/config/sound.conf"
#define SOUND_DIR	"/mnt/data/toon-os/sounds"
#define LOCKFILE	"/run/toon/sound.lock"
#define RATE		16000
#define MAX_SAMPLES	(RATE / 2)	/* an own sound: at most half a second */

/* Toon 2: the co-processor's mailbox (toon-m4's shared.h) */
#define M4_A9ADDR	0x00800000u
#define M4_MAPLEN	0x2000u
#define OFF_MAGIC	0x00
#define OFF_FW		0x04
#define OFF_SND_WR	0xb4
#define OFF_SND_RD	0xb8
#define OFF_SND_RATE	0xc0
#define M4_MAGIC	0xB007C0DEu
#define SND_RING_OFF	0x400u
#define SND_SIZE	4096u
#define RAMP		(RATE / 50)	/* 20 ms to and from the buzzer's middle */

static int16_t *snd;		/* the sound, mono, at RATE, at its volume */
static int nsnd;
static struct timespec mt_conf = { -1, 0 };
static uint32_t t_look;
static int toon1 = -1;
static int lock_fd = -1;
static atomic_bool playing;	/* the thread still plays */

/* ---- the sound ------------------------------------------------------------ */

static bool conf_value(const char *key, char *buf, size_t len)
{
	return !file_value(SOUND_CONF, key, buf, len);
}

static void add_tone(float hz, int ms, float vol)
{
	int n = RATE * ms / 1000, att = RATE / 500, rel = RATE / 200;	/* 2 ms, 5 ms */

	snd = malloc(n * sizeof(*snd));
	if (!snd)
		return;
	for (int i = 0; i < n; i++) {
		float env = 1;

		if (i < att)
			env = (float)i / att;
		if (n - i < rel)
			env = (float)(n - i) / rel;
		snd[i] = (int16_t)(sinf(2 * (float)M_PI * hz * i / RATE) * env * vol * 32000);
	}
	nsnd = n;
}

/* the click: 900 Hz that dies away within a few ms, driven hard (clipped)
   so the short sound is loud enough: a "tock" rather than a beep, which a
   tone at the buzzer's resonance (2400 Hz) sounds like. The Toon 1's
   speaker needs it longer (15 ms) to be heard; the buzzer 7 ms */
static void add_click(float vol)
{
	int n = RATE * (toon1 ? 15 : 7) / 1000;
	float tau = RATE * (toon1 ? 0.005f : 0.003f);

	snd = malloc(n * sizeof(*snd));
	if (!snd)
		return;
	for (int i = 0; i < n; i++) {
		float x = 3 * sinf(2 * (float)M_PI * 900 * i / RATE) * expf(-(float)i / tau);

		snd[i] = (int16_t)(LV_CLAMP(-1.0f, x, 1.0f) * vol * 32000);
	}
	nsnd = n;
}

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }

/* a PCM WAV (8 or 16 bit, mono or stereo, any rate) to RATE, mono */
static void add_wav(const char *path, float vol)
{
	FILE *f = fopen(path, "rb");
	uint8_t h[12], ch[8], *data = NULL;
	int fmt = 0, chans = 0, bits = 0, rate = 0;
	uint32_t len = 0;

	if (!f)
		return;
	if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
		goto out;
	while (fread(ch, 1, 8, f) == 8) {
		uint32_t n = rd32(ch + 4);

		if (!memcmp(ch, "fmt ", 4)) {
			uint8_t b[40];

			if (n < 16 || n > sizeof(b) || fread(b, 1, n, f) != n)
				goto out;
			fmt = rd16(b), chans = rd16(b + 2), rate = rd32(b + 4), bits = rd16(b + 14);
			if (n & 1)
				fgetc(f);
		} else if (!memcmp(ch, "data", 4)) {
			len = n;
			break;
		} else if (fseek(f, n + (n & 1), SEEK_CUR)) {
			goto out;
		}
	}
	if (fmt != 1 || (bits != 8 && bits != 16) || chans < 1 || chans > 2 ||
	    rate < 4000 || rate > 96000 || !len)
		goto out;
	int frame = chans * bits / 8;
	uint32_t want = (uint32_t)((uint64_t)MAX_SAMPLES * rate / RATE + 2) * frame;

	if (len > want)
		len = want;
	len -= len % frame;
	if (!(data = malloc(len)) || fread(data, 1, len, f) != len)
		goto out;
	int frames = len / frame, n = (int)((int64_t)frames * RATE / rate);

	if (n < 1 || !(snd = malloc(n * sizeof(*snd))))
		goto out;
	for (int i = 0; i < n; i++) {
		int k = (int)((int64_t)i * rate / RATE), v = 0;

		for (int c = 0; c < chans; c++) {
			const uint8_t *p = data + k * frame + c * bits / 8;

			v += bits == 16 ? (int16_t)rd16(p) : (*p - 128) << 8;
		}
		snd[i] = (int16_t)(v / chans * vol);
	}
	nsnd = n;
out:
	free(data);
	fclose(f);
}

/* the setting, again when sound.conf changed (looked at once a second) */
static void load(void)
{
	struct stat sb;
	char tap[64] = "", buf[16];
	float vol;

	if (now_ms() - t_look < 1000 && t_look)
		return;
	t_look = now_ms();
	if (stat(SOUND_CONF, &sb))
		memset(&sb, 0, sizeof(sb));
	if (sb.st_mtim.tv_sec == mt_conf.tv_sec && sb.st_mtim.tv_nsec == mt_conf.tv_nsec)
		return;
	if (atomic_load(&playing))
		return;		/* the thread still uses the sound: next time */
	mt_conf = sb.st_mtim;
	free(snd);
	snd = NULL;
	nsnd = 0;
	if (toon1 < 0) {
		FILE *m = fopen("/proc/device-tree/model", "r");
		char model[64] = "";

		if (m) {
			if (!fgets(model, sizeof(model), m))
				model[0] = 0;
			fclose(m);
		}
		toon1 = strstr(model, "Toon 1") != NULL;
	}
	/* the Toon 1's speaker is much louder than the buzzer (toon-sound) */
	vol = (conf_value("volume", buf, sizeof(buf)) ? LV_CLAMP(0, atoi(buf), 100) : toon1 ? 30 : 70) / 100.0f;
	if (!conf_value("tap", tap, sizeof(tap)) || !strcmp(tap, "off") || vol <= 0)
		return;
	/* the beep at the buzzer's resonance; both the same on the Toon 1 */
	if (!strcmp(tap, "click")) {
		add_click(vol);
	} else if (!strcmp(tap, "beep")) {
		add_tone(2400, 60, vol);
	} else {
		char path[128];

		for (const char *p = tap; *p; p++)
			if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_')
				return;
		snprintf(path, sizeof(path), SOUND_DIR "/%s.wav", tap);
		add_wav(path, vol);
	}
}

/* toon-sound's lock, without waiting: false while another sound plays */
static bool lock_try(void)
{
	if (lock_fd < 0) {
		mkdir("/run/toon", 0755);
		lock_fd = open(LOCKFILE, O_CREAT | O_RDWR | O_CLOEXEC, 0644);
	}
	return lock_fd >= 0 && !flock(lock_fd, LOCK_EX | LOCK_NB);
}

static void lock_free(void)
{
	flock(lock_fd, LOCK_UN);
}

/* ---- Toon 2: the co-processor --------------------------------------------- */

static volatile uint32_t *mb;
static volatile uint8_t *ring;
static uint32_t wr;

static bool m4_open(void)
{
	static bool tried;

	if (!mb && !tried) {
		int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
		void *p = fd < 0 ? MAP_FAILED :
			  mmap(NULL, M4_MAPLEN, PROT_READ | PROT_WRITE, MAP_SHARED, fd, M4_A9ADDR);

		tried = true;
		if (fd >= 0)
			close(fd);
		if (p != MAP_FAILED) {
			mb = p;
			ring = (volatile uint8_t *)p + SND_RING_OFF;
		}
	}
	return mb && mb[OFF_MAGIC / 4] == M4_MAGIC && mb[OFF_FW / 4] >= 0x00020400u &&
	       mb[OFF_SND_RATE / 4];
}

/* one sample into the ring; waits while it is full (as toon-sound) */
static void m4_put(uint8_t v)
{
	while (wr - mb[OFF_SND_RD / 4] >= SND_SIZE - 1) {
		mb[OFF_SND_WR / 4] = wr;
		usleep(5000);
	}
	ring[wr++ % SND_SIZE] = v;
}

static void *m4_thread(void *arg)
{
	(void)arg;
	if (lock_try()) {
		wr = mb[OFF_SND_WR / 4];
		if (wr == mb[OFF_SND_RD / 4]) {	/* nothing left to play */
			/* the buzzer rests at 0 % duty: a ramp to the middle, the
			   sound around it, and back */
			for (int i = 0; i < RAMP; i++)
				m4_put((uint8_t)(128 * (i + 1) / RAMP));
			for (int i = 0; i < nsnd; i++) {
				m4_put((uint8_t)(128 + snd[i] / 258));
				if (!(wr & 255))
					mb[OFF_SND_WR / 4] = wr;
			}
			for (int i = 0; i < RAMP; i++)
				m4_put((uint8_t)(128 - 128 * (i + 1) / RAMP));
			mb[OFF_SND_WR / 4] = wr;
			/* the lock until it has played, or toon-sound cuts it off */
			for (int i = 0; i < 100 && mb[OFF_SND_RD / 4] != wr; i++)
				usleep(10000);
		}
		lock_free();
	}
	atomic_store(&playing, false);
	return NULL;
}

/* ---- Toon 1: ALSA ----------------------------------------------------------- */

static struct {
	int (*open)(void **, const char *, int, int);
	int (*set_params)(void *, int, int, unsigned, unsigned, int, unsigned);
	long (*writei)(void *, const void *, unsigned long);
	int (*drain)(void *);
	int (*close)(void *);
} alsa;

static bool alsa_load(void)
{
	static int state;	/* 0 not tried, 1 there, -1 not */
	void *h;

	if (state)
		return state > 0;
	state = -1;
	if (!(h = dlopen("libasound.so.2", RTLD_NOW)))
		return false;
	*(void **)&alsa.open = dlsym(h, "snd_pcm_open");
	*(void **)&alsa.set_params = dlsym(h, "snd_pcm_set_params");
	*(void **)&alsa.writei = dlsym(h, "snd_pcm_writei");
	*(void **)&alsa.drain = dlsym(h, "snd_pcm_drain");
	*(void **)&alsa.close = dlsym(h, "snd_pcm_close");
	if (alsa.open && alsa.set_params && alsa.writei && alsa.drain && alsa.close)
		state = 1;
	return state > 0;
}

static void *alsa_thread(void *arg)
{
	void *pcm;
	/* stereo, and 50 ms of silence after it so its end is heard (toon-sound) */
	int frames = nsnd + RATE / 20;
	int16_t *buf = calloc(frames * 2, sizeof(int16_t));

	(void)arg;
	if (buf && lock_try()) {
		for (int i = 0; i < nsnd; i++)
			buf[2 * i] = buf[2 * i + 1] = snd[i];
		/* SND_PCM_STREAM_PLAYBACK 0, SND_PCM_FORMAT_S16_LE 2,
		   SND_PCM_ACCESS_RW_INTERLEAVED 3; 60 ms of buffer */
		if (!alsa.open(&pcm, "hw:0,0", 0, 0)) {
			if (!alsa.set_params(pcm, 2, 3, 2, RATE, 0, 60000) &&
			    alsa.writei(pcm, buf, frames) > 0)
				alsa.drain(pcm);
			alsa.close(pcm);
		}
		lock_free();
	}
	free(buf);
	atomic_store(&playing, false);
	return NULL;
}

/* in a thread of its own: the screen does not wait for the sound */
static void play(void *(*fn)(void *))
{
	pthread_t t;
	pthread_attr_t a;

	if (atomic_load(&playing))
		return;
	atomic_store(&playing, true);
	pthread_attr_init(&a);
	pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&t, &a, fn, NULL))
		atomic_store(&playing, false);
	pthread_attr_destroy(&a);
}

/* ---- the tap ---------------------------------------------------------------- */

static bool does_something(lv_obj_t *o)
{
	for (; o; o = lv_obj_get_parent(o)) {
		uint32_t n = lv_obj_get_event_count(o);

		for (uint32_t i = 0; i < n; i++) {
			lv_event_dsc_t *d = lv_obj_get_event_dsc(o, i);
			uint32_t f = d ? d->filter & ~LV_EVENT_PREPROCESS : 0;

			if (f == LV_EVENT_CLICKED || f == LV_EVENT_SHORT_CLICKED ||
			    f == LV_EVENT_LONG_PRESSED || f == LV_EVENT_VALUE_CHANGED)
				return true;
		}
		/* the tap goes on to the parent only when it bubbles */
		if (!lv_obj_has_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE))
			break;
	}
	return false;
}

static void on_clicked(lv_event_t *ev)
{
	load();
	if (!nsnd || !does_something(lv_event_get_param(ev)))
		return;
	if (toon1 ? alsa_load() : m4_open())
		play(toon1 ? alsa_thread : m4_thread);
}

void tapsound_init(lv_indev_t *indev)
{
	lv_indev_add_event_cb(indev, on_clicked, LV_EVENT_CLICKED, NULL);
}
