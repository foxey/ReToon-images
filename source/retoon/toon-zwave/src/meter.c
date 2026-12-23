// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Meter adapters read on the side: the bytes the chip sends to the client
 * (Z-Wave JS) are looked at as they pass. A node that sends Meter Table
 * Monitor reports (command class 0x3D) is a meter adapter, such as the one
 * that came with the Toon for the P1 port of a smart meter. The readings of
 * the adapters the user turned on are published as retoon/meter, where the
 * rest of ReToon finds them as its own values (MQTT, Home Assistant, the
 * screen). Nothing is sent to the network: what Z-Wave JS sees is unchanged.
 *
 *   retoon/meters   found=<nodes>        every meter adapter seen
 *   retoon/meter    n<node>_<what>=<value> for the ones turned on
 *
 * Which ones are turned on: "meters=" in config/zwave.conf.
 *
 * A meter total (kWh, m3) only goes up, and only as fast as a house can use
 * it. A reading that goes down, or rises more than that, is held back until
 * three readings in a row agree with it (a new meter, or an adapter that was
 * away for a long time). One wrong reading from an adapter, such as one with
 * a single bit flipped, never reaches Home Assistant, where a total that
 * jumps up and back counts twice as usage.
 *
 * The adapter sends a value only when it changes, so one that stands still
 * (the other tariff, the export) would not be there for days. So:
 *   - an adapter that is ticked while this runs (not at the start: a
 *     restart asks nothing) is asked once for all its ports, with no client
 *     (Z-Wave JS) connected; with one, when it has left. Every value of the
 *     answer counts, also a 0 of a port with nothing on it;
 *   - toon-mqttd keeps the values on Home Assistant's broker and gives back
 *     what this does not have (after a restart) on retoon/meter/restore.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "meter.h"
#include <toonbus.h>

#ifndef CONF	/* other paths for a test */
#define CONF	"/mnt/data/toon-os/config/zwave.conf"
#define FOUND	"meters"	/* on the Toon's own MQTT broker (libtoonbus) */
#define VALUES	"meter"
#endif
#define MAX_NODES	8
#define MAX_VALUES	64

static int found[MAX_NODES], nfound;
static int enabled[MAX_NODES], nenabled;
static time_t conf_mtime = -1;
static struct value {
	int node;
	char what[24];
	char text[24];
	int have;		/* totals: a reading was accepted */
	double ok, t_ok;	/* the last accepted reading and when */
	int npend;		/* readings in a row that agree with pend */
	double pend, t_pend;
} values[MAX_VALUES];
static int nvalues;

/* adapters ticked while this runs, to be asked once (see the top) */
#define READ_EPS	9	/* endpoints 1..9: an adapter without one ignores it */
static int toread[MAX_NODES], ntoread;
static int read_ep, read_tries, read_done;
static double read_t;
static unsigned char read_fid;

static int is_enabled(int node)
{
	for (int i = 0; i < nenabled; i++)
		if (enabled[i] == node)
			return 1;
	return 0;
}

int meter_any_enabled(void)
{
	return nenabled > 0;
}

/* config/zwave.conf "meters=5 17": the adapters whose readings are used */
void meter_reload(void)
{
	struct stat sb;
	char line[160];
	FILE *f;

	if (stat(CONF, &sb))
		sb.st_mtime = 0;
	if (sb.st_mtime == conf_mtime)
		return;
	int first = conf_mtime == -1, was[MAX_NODES], nwas = nenabled;

	memcpy(was, enabled, sizeof(was));
	conf_mtime = sb.st_mtime;
	nenabled = 0;
	f = fopen(CONF, "r");
	while (f && fgets(line, sizeof(line), f)) {
		char *p = line;

		if (strncmp(line, "meters=", 7))
			continue;
		p += 7;
		while (*p && nenabled < MAX_NODES) {
			char *end;
			long n = strtol(p, &end, 10);

			if (end == p) {
				p++;
				continue;
			}
			if (n > 0 && n < 233)
				enabled[nenabled++] = (int)n;
			p = end;
		}
	}
	if (f)
		fclose(f);
	/* ticked now: ask it once; one no longer ticked is not asked */
	for (int i = 0; i < ntoread; )
		if (!is_enabled(toread[i])) {
			memmove(toread + i, toread + i + 1, (--ntoread - i) * sizeof(int));
			if (!i)
				read_ep = 0;
		} else {
			i++;
		}
	for (int i = 0; i < nenabled && !first; i++) {
		int k, n = enabled[i];

		for (k = 0; k < nwas && was[k] != n; k++)
			;
		if (k < nwas)
			continue;
		for (k = 0; k < ntoread && toread[k] != n; k++)
			;
		if (k == ntoread && ntoread < MAX_NODES) {
			toread[ntoread++] = n;
			fprintf(stderr, "toon-zwaved: node %d ticked: asked once for all its values\n", n);
		}
	}
	/* readings of an adapter turned off are no longer ReToon's */
	for (int i = 0; i < nvalues; )
		if (!is_enabled(values[i].node))
			values[i] = values[--nvalues];
		else
			i++;
	meter_write();
}

static void write_file(const char *name, const char *text)
{
	bus_put(name, text);
}

void meter_write(void)
{
	char buf[MAX_VALUES * 56 + 64];
	size_t n = 0;

	buf[0] = 0;
	for (int i = 0; i < nvalues && n < sizeof(buf); i++)
		n += snprintf(buf + n, sizeof(buf) - n, "n%d_%s=%s\n", values[i].node,
			      values[i].what, values[i].text);
	write_file(VALUES, buf);
}

static void saw_node(int node)
{
	char buf[16 * MAX_NODES + 16];
	size_t n;

	for (int i = 0; i < nfound; i++)
		if (found[i] == node)
			return;
	if (nfound == MAX_NODES)
		return;
	found[nfound++] = node;
	n = snprintf(buf, sizeof(buf), "found=");
	for (int i = 0; i < nfound; i++)
		n += snprintf(buf + n, sizeof(buf) - n, "%s%d", i ? " " : "", found[i]);
	snprintf(buf + n, sizeof(buf) - n, "\n");
	write_file(FOUND, buf);
	fprintf(stderr, "toon-zwaved: meter adapter at node %d\n", node);
}

static double now_s(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* the most a total can rise per hour: electricity 30 kW (more than a house
   on 3 x 40 A), gas 10 m3/h, water 6 m3/h; others as electricity */
static double max_per_hour(const char *what)
{
	if (!strcmp(what, "gas"))
		return 10;
	if (!strcmp(what, "water"))
		return 6;
	return 30;
}

static int can_follow(const char *what, double from, double to, double secs)
{
	return to >= from && to - from <= max_per_hour(what) * secs / 3600 + 0.1;
}

static void log_report(const char *why, int node, const char *what, double v,
		       const struct value *x, const unsigned char *p, int len)
{
	char hex[3 * 64 + 1];
	int n = 0;

	for (int i = 0; i < len && i < 64; i++)
		n += snprintf(hex + n, sizeof(hex) - n, "%02x", p[i]);
	fprintf(stderr, "toon-zwaved: node %d %s %s %.3f (last %.3f); report %s\n",
		node, what, why, v, x->ok, hex);
}

/* a total: may v be published? (see the top of this file) */
static int accept_total(struct value *x, double v, const unsigned char *p, int len)
{
	double now = now_s();

	if (!x->have || can_follow(x->what, x->ok, v, now - x->t_ok))
		goto accept;
	/* a little lower: the last one was a bit high; wait for the meter */
	if (v < x->ok && v >= x->ok * 0.9) {
		x->npend = 0;
		return 0;
	}
	if (x->npend && can_follow(x->what, x->pend, v, now - x->t_pend))
		x->npend++;
	else
		x->npend = 1;
	x->pend = v;
	x->t_pend = now;
	if (x->npend >= 3) {
		log_report("accepted after 3 readings", x->node, x->what, v, x, p, len);
		goto accept;
	}
	log_report("held back", x->node, x->what, v, x, p, len);
	return 0;
accept:
	x->have = 1;
	x->ok = v;
	x->t_ok = now;
	x->npend = 0;
	return 1;
}

static void set_value(int node, const char *what, double v, int decimals,
		      int total, const unsigned char *p, int len)
{
	struct value *x = NULL;

	for (int i = 0; i < nvalues; i++)
		if (values[i].node == node && !strcmp(values[i].what, what))
			x = &values[i];
	if (!x) {
		if (nvalues == MAX_VALUES)
			return;
		x = &values[nvalues++];
		memset(x, 0, sizeof(*x));
		x->node = node;
		snprintf(x->what, sizeof(x->what), "%s", what);
	}
	if (total && !accept_total(x, v, p, len))
		return;
	snprintf(x->text, sizeof(x->text), "%.*f", decimals, v);
}

/*
 * What an endpoint of the adapter measures. The adapter that came with the
 * Toon 2 (and the Engie EN00, which adds endpoint 9, water):
 *
 *   1 gas, 2 and 3 pulse/laser in and out, 4 and 5 in and out on tariff 2,
 *   6 and 7 in and out on tariff 1, 8 heat
 *
 * The older adapter (v2) has no second pulse endpoint, so its electricity
 * is one lower:
 *
 *   1 gas, 2 pulse/laser in, 3 and 4 in and out on tariff 2,
 *   5 and 6 in and out on tariff 1
 *
 * Each reading says whether it is electricity in or out (its rate type), so
 * endpoints 3 to 6 are named by that, and the same name comes out for both.
 * Other meters get their endpoint number.
 */
static const char *endpoint_name(int ep, int rate)
{
	static const char *const quby[] = { NULL, "gas", "pulse_import", "pulse_export",
		"import_t2", "export_t2", "import_t1", "export_t1", "heat", "water" };
	static char other[8];

	if (rate == 1 && (ep == 3 || ep == 5))		/* v2: in */
		return ep == 3 ? "import_t2" : "import_t1";
	if (rate == 2 && (ep == 4 || ep == 6))		/* v2: out */
		return ep == 4 ? "export_t2" : "export_t1";
	if (ep >= 1 && ep <= 9)
		return quby[ep];
	snprintf(other, sizeof(other), "ep%d", ep);
	return other;
}

/* a Current Data Report (after 0x3D 0x0D) from node, endpoint ep */
static void current_data(int node, int ep, const unsigned char *p, int len)
{
	unsigned int datasets;
	int off = 12, changed = 0;
	const char *base;

	if (len < 12)
		return;
	base = endpoint_name(ep, p[1] & 3);	/* rate type: 1 in, 2 out */
	datasets = (unsigned)p[2] << 16 | (unsigned)p[3] << 8 | p[4];
	for (int ds = 0; ds < 24; ds++) {
		int precision, scale;
		unsigned long raw;
		double v;
		char what[24];

		if (!(datasets & (1u << ds)))
			continue;
		if (off + 5 > len)
			return;
		precision = p[off] >> 5;
		scale = p[off] & 0x1f;
		raw = (unsigned long)p[off + 1] << 24 | (unsigned long)p[off + 2] << 16 |
		      (unsigned long)p[off + 3] << 8 | p[off + 4];
		off += 5;
		v = (double)raw;
		for (int i = 0; i < precision; i++)
			v /= 10;
		/* the total (kWh, m3) under the endpoint's name; the other
		   dataset is the current value: power (kW) or flow (m3/h) */
		if (scale == 0)
			snprintf(what, sizeof(what), "%s", base);
		else if (scale == 7)
			snprintf(what, sizeof(what), "%s_power", base);
		else if (scale == 8 && (ep == 1 || ep == 9))
			snprintf(what, sizeof(what), "%s_flow", base);
		else
			snprintf(what, sizeof(what), "%s_s%d", base, scale);
		set_value(node, what, v, precision, scale == 0, p, len);
		changed = 1;
	}
	if (changed)
		meter_write();
}

/* CRC-16 encapsulation: CRC-CCITT from 0x1D0F over 56 01 and the command */
static int crc_ok(const unsigned char *c, int len)
{
	unsigned int crc = 0x1d0f;

	for (int i = 0; i < len - 2; i++)
		for (int bit = 0x80; bit; bit >>= 1) {
			int x = !!(c[i] & bit) != !!(crc & 0x8000);

			crc = (crc << 1) & 0xffff;
			if (x)
				crc ^= 0x1021;
		}
	return crc == ((unsigned)c[len - 2] << 8 | c[len - 1]);
}

/* a command from a node: unpacked from CRC-16 and Multi Channel */
static void command(int node, const unsigned char *c, int len)
{
	int ep = 0;

	for (int depth = 0; depth < 3 && len >= 2; depth++) {
		if (c[0] == 0x56 && c[1] == 0x01 && len > 4) {	/* CRC-16 encapsulation */
			if (!crc_ok(c, len)) {
				fprintf(stderr, "toon-zwaved: node %d: bad CRC-16, report dropped\n", node);
				return;
			}
			c += 2;
			len -= 4;
		} else if (c[0] == 0x60 && c[1] == 0x0d && len > 4) {	/* Multi Channel */
			ep = c[2] & 0x7f;
			c += 4;
			len -= 4;
		} else {
			break;
		}
	}
	if (len < 2 || c[0] != 0x3d)
		return;
	saw_node(node);
	if (c[1] == 0x0d && is_enabled(node))
		current_data(node, ep, c + 2, len - 2);
}

/* one Serial API frame from the chip: SOF LEN TYPE FUNC DATA... CHECKSUM */
static void frame(const unsigned char *f, int n)
{
	unsigned char sum = 0xff;
	const unsigned char *d = f + 4;
	int dl = n - 5;

	for (int i = 1; i < n - 1; i++)
		sum ^= f[i];
	if (sum != f[n - 1] || f[2] != 0x00)	/* only requests */
		return;
	if (f[3] == 0x13 && dl >= 1 && read_ep && d[0] == read_fid)	/* our question went */
		read_done = 1;
	if (f[3] == 0x04 && dl >= 3 && 3 + d[2] <= dl)	/* ApplicationCommandHandler */
		command(d[1], d + 3, d[2]);
	else if (f[3] == 0xa8 && dl >= 4 && 4 + d[3] <= dl)	/* the bridge variant */
		command(d[2], d + 4, d[3]);
}

/* the chip's bytes as they pass; returns how many complete frames ended */
int meter_feed(const unsigned char *buf, int n)
{
	static unsigned char f[260];	/* LEN up to 255, plus SOF and LEN */
	static int have, want;
	int frames = 0;

	for (int i = 0; i < n; i++) {
		unsigned char b = buf[i];

		if (!have) {
			if (b != 0x01)	/* ACK, NAK, CAN or noise */
				continue;
			f[have++] = b;
			want = 0;
		} else if (have == 1) {
			if (b < 3) {
				have = 0;
				continue;
			}
			f[have++] = b;
			want = b + 2;
		} else {
			f[have++] = b;
			if (have == want) {
				frame(f, have);
				frames++;
				have = 0;
			}
		}
	}
	return frames;
}

/* the values toon-mqttd kept on Home Assistant's broker ("n<node>_<what>=
   <value>" lines): the ones not here (after a restart) are taken over */
void meter_restore(const char *kv)
{
	char line[96];
	int added = 0;

	while (kv && *kv) {
		size_t n = strcspn(kv, "\n");
		char *eq, *us, *end;
		int node;

		snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) ? n : sizeof(line) - 1), kv);
		kv += n + (kv[n] == '\n');
		eq = strchr(line, '=');
		us = strchr(line, '_');
		node = atoi(line + 1);
		if (line[0] != 'n' || !eq || !us || us > eq || !is_enabled(node) || nvalues == MAX_VALUES)
			continue;
		*eq = 0;
		strtod(eq + 1, &end);
		if (end == eq + 1 || *end || strlen(us + 1) >= sizeof(values[0].what) ||
		    strlen(eq + 1) >= sizeof(values[0].text))
			continue;
		int i;

		for (i = 0; i < nvalues && (values[i].node != node || strcmp(values[i].what, us + 1)); i++)
			;
		if (i < nvalues)
			continue;
		/* not "have": the adapter's next reading is taken as it comes */
		memset(&values[nvalues], 0, sizeof(values[0]));
		values[nvalues].node = node;
		snprintf(values[nvalues].what, sizeof(values[0].what), "%s", us + 1);
		snprintf(values[nvalues++].text, sizeof(values[0].text), "%s", eq + 1);
		added++;
	}
	if (added) {
		fprintf(stderr, "toon-zwaved: %d meter values back from Home Assistant's broker\n", added);
		meter_write();
	}
}

/* a Current Data Get for all datasets to an endpoint: SendData, Multi Channel */
static void ask(int tty, int node, int ep)
{
	unsigned char f[18] = { 0x01, 0x10, 0x00, 0x13, (unsigned char)node, 9,
		0x60, 0x0d, 0x00, (unsigned char)ep, 0x3d, 0x0c, 0xff, 0xff, 0xff,
		0x25, 0, 0 };	/* ACK, auto route, explore */
	unsigned char sum = 0xff;

	read_fid = (unsigned char)(0xe0 + ep);
	f[16] = read_fid;
	for (int i = 1; i < 17; i++)
		sum ^= f[i];
	f[17] = sum;
	if (write(tty, f, sizeof(f)) != (ssize_t)sizeof(f))
		fprintf(stderr, "toon-zwaved: could not ask node %d\n", node);
	read_t = now_s();
	read_done = 0;
}

/* the questions to a ticked adapter, one endpoint at a time; only with no
   client on the chip (its frames would get mixed with ours) */
void meter_tick(int tty, int client)
{
	double now = now_s();

	if (!ntoread || client)
		return;
	if (read_ep && !read_done && now - read_t < 3)
		return;		/* its callback has not come yet */
	if (read_ep && !read_done && read_tries < 2) {
		read_tries++;
		ask(tty, toread[0], read_ep);
		return;
	}
	if (++read_ep > READ_EPS) {
		fprintf(stderr, "toon-zwaved: node %d asked\n", toread[0]);
		memmove(toread, toread + 1, --ntoread * sizeof(int));
		read_ep = 0;
		return;
	}
	read_tries = 0;
	ask(tty, toread[0], read_ep);
}

int meter_asking(void)
{
	return ntoread > 0;
}
