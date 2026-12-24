/*
 * ds-preflight - static arm64 anti-brick preflight for the Xring O1
 * Droidspaces KernelSU payloads.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The tool implements eight hard gates that must all pass before any kernel
 * module is handed to the KernelSU loader.  Every path is resolved below an
 * optional --root prefix so the whole gate set can be exercised on an x86_64
 * host against a mock /proc and /sys tree.
 *
 * Gate map (stable order, also the order printed by the tool):
 *   1 release        uname -r must match a whitelisted release string
 *   2 btf            /sys/kernel/btf/vmlinux SHA-256 must match the recorded one
 *   3 symbols        every imported symbol must exist in /proc/kallsyms
 *   4 selinux        Enforcing / Permissive accepted, Disabled rejected
 *   5 panic_on_warn  must be 0, otherwise a dedicated exit code is returned
 *   6 panic_on_oops  1 downgrades the run to L0 only (DOWNGRADE_L0_ONLY)
 *   7 backend        droid_lkm / native PID namespace mutual exclusion
 *   8 payload        .ko SHA-256 plus > 64 MiB free on /data
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "import-symbols.h"

/* ------------------------------------------------------------------ */
/* Exit codes                                                          */
/* ------------------------------------------------------------------ */

enum {
	DS_OK = 0,
	DS_E_USAGE = 2,
	DS_E_INTERNAL = 3,
	DS_E_RELEASE = 10,
	DS_E_BTF = 11,
	DS_E_SYMBOLS = 12,
	DS_E_SELINUX = 13,
	DS_E_PANIC_ON_WARN = 14,
	DS_E_PANIC_ON_OOPS = 15,
	DS_E_BACKEND = 16,
	DS_E_PAYLOAD = 17,
	DS_E_SPACE = 18,
};

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static const char *g_root = "";
static int g_json;
static int g_verbose;

static void msg(const char *fmt, ...)
{
	va_list ap;

	if (g_json)
		return;
	va_start(ap, fmt);
	vfprintf(stdout, fmt, ap);
	va_end(ap);
	fflush(stdout);
}

static void json_escape(const char *in, char *out, size_t outlen)
{
	size_t o = 0;

	for (; in && *in && o + 2 < outlen; in++) {
		unsigned char c = (unsigned char)*in;

		if (c == '"' || c == '\\') {
			out[o++] = '\\';
			out[o++] = (char)c;
		} else if (c < 0x20) {
			out[o++] = ' ';
		} else {
			out[o++] = (char)c;
		}
	}
	out[o] = '\0';
}

/* Join the mock root with an absolute device path. */
static const char *rooted(const char *path)
{
	static char buf[4][PATH_MAX];
	static int slot;
	char *out = buf[slot];

	slot = (slot + 1) & 3;
	if (!g_root[0] || strcmp(g_root, "/") == 0)
		snprintf(out, PATH_MAX, "%s", path);
	else
		snprintf(out, PATH_MAX, "%s%s", g_root, path);
	return out;
}

static int read_file(const char *path, char *buf, size_t buflen)
{
	int fd;
	ssize_t n;
	size_t total = 0;

	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	while (total + 1 < buflen) {
		n = read(fd, buf + total, buflen - 1 - total);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			return -1;
		}
		if (n == 0)
			break;
		total += (size_t)n;
	}
	close(fd);
	buf[total] = '\0';
	return (int)total;
}

/* Read a single-line sysctl style file and strip trailing whitespace. */
static int read_trimmed(const char *path, char *buf, size_t buflen)
{
	int n;
	size_t len;

	n = read_file(path, buf, buflen);
	if (n < 0)
		return -1;
	len = strlen(buf);
	while (len && (buf[len - 1] == '\n' || buf[len - 1] == '\r' ||
		       buf[len - 1] == ' ' || buf[len - 1] == '\t'))
		buf[--len] = '\0';
	return (int)len;
}

/* ------------------------------------------------------------------ */
/* SHA-256                                                             */
/* ------------------------------------------------------------------ */

struct sha256_ctx {
	uint32_t h[8];
	uint64_t len;
	unsigned char buf[64];
	size_t fill;
};

static const uint32_t sha256_k[64] = {
	0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
	0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
	0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
	0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
	0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
	0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
	0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
	0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
	0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
	0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
	0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
	0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
	0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t ror32(uint32_t x, int n)
{
	return (x >> n) | (x << (32 - n));
}

static void sha256_block(struct sha256_ctx *c, const unsigned char *p)
{
	uint32_t w[64], a, b, d, e, f, g, h, cc, t1, t2;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
		       ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
	for (i = 16; i < 64; i++) {
		uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3];
	e = c->h[4]; f = c->h[5]; g = c->h[6]; h = c->h[7];
	for (i = 0; i < 64; i++) {
		uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
		uint32_t ch = (e & f) ^ ((~e) & g);
		uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
		uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);

		t1 = h + S1 + ch + sha256_k[i] + w[i];
		t2 = S0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = cc; cc = b; b = a; a = t1 + t2;
	}
	c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
	c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha256_init(struct sha256_ctx *c)
{
	c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u;
	c->h[2] = 0x3c6ef372u; c->h[3] = 0xa54ff53au;
	c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu;
	c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
	c->len = 0;
	c->fill = 0;
}

static void sha256_update(struct sha256_ctx *c, const void *data, size_t len)
{
	const unsigned char *p = data;

	c->len += len;
	while (len) {
		size_t take = 64 - c->fill;

		if (take > len)
			take = len;
		memcpy(c->buf + c->fill, p, take);
		c->fill += take;
		p += take;
		len -= take;
		if (c->fill == 64) {
			sha256_block(c, c->buf);
			c->fill = 0;
		}
	}
}

static void sha256_final(struct sha256_ctx *c, unsigned char out[32])
{
	uint64_t bits = c->len * 8;
	unsigned char pad = 0x80;
	unsigned char zero = 0;
	unsigned char lenbuf[8];
	int i;

	sha256_update(c, &pad, 1);
	while (c->fill != 56)
		sha256_update(c, &zero, 1);
	for (i = 0; i < 8; i++)
		lenbuf[i] = (unsigned char)(bits >> (56 - 8 * i));
	sha256_update(c, lenbuf, 8);
	for (i = 0; i < 8; i++) {
		out[i * 4] = (unsigned char)(c->h[i] >> 24);
		out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
		out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
		out[i * 4 + 3] = (unsigned char)c->h[i];
	}
}

/* Hash a file; returns 0 on success and fills hex (65 bytes). */
static int sha256_file(const char *path, char *hex)
{
	struct sha256_ctx c;
	unsigned char buf[65536];
	unsigned char dig[32];
	ssize_t n;
	int fd, i;

	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	sha256_init(&c);
	for (;;) {
		n = read(fd, buf, sizeof(buf));
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			return -1;
		}
		if (n == 0)
			break;
		sha256_update(&c, buf, (size_t)n);
	}
	close(fd);
	sha256_final(&c, dig);
	for (i = 0; i < 32; i++)
		snprintf(hex + i * 2, 3, "%02x", dig[i]);
	hex[64] = '\0';
	return 0;
}

/* ------------------------------------------------------------------ */
/* Symbol set                                                          */
/* ------------------------------------------------------------------ */

struct sym_slot {
	char *name;
	struct sym_slot *next;
};

#define SYM_BUCKETS 262144

static struct sym_slot *g_symtab[SYM_BUCKETS];
static size_t g_sym_count;

static unsigned sym_hash(const char *s)
{
	unsigned h = 2166136261u;

	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 16777619u;
	}
	return h % SYM_BUCKETS;
}

static int sym_add(const char *name)
{
	unsigned b = sym_hash(name);
	struct sym_slot *s;

	for (s = g_symtab[b]; s; s = s->next)
		if (strcmp(s->name, name) == 0)
			return 0;
	s = calloc(1, sizeof(*s));
	if (!s)
		return -1;
	s->name = strdup(name);
	if (!s->name) {
		free(s);
		return -1;
	}
	s->next = g_symtab[b];
	g_symtab[b] = s;
	g_sym_count++;
	return 0;
}

static int sym_has(const char *name)
{
	struct sym_slot *s;

	for (s = g_symtab[sym_hash(name)]; s; s = s->next)
		if (strcmp(s->name, name) == 0)
			return 1;
	return 0;
}

/* Load /proc/kallsyms: "<addr> <type> <name> [module]". */
static int load_kallsyms(const char *path)
{
	FILE *f;
	char line[1024];

	f = fopen(path, "r");
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		char *p = line, *name;
		int field = 0;

		while (*p && field < 2) {
			while (*p && *p != ' ')
				p++;
			while (*p == ' ')
				p++;
			field++;
		}
		name = p;
		while (*p && *p != ' ' && *p != '\n' && *p != '\t')
			p++;
		*p = '\0';
		if (*name && sym_add(name) < 0) {
			fclose(f);
			return -1;
		}
	}
	fclose(f);
	return 0;
}

/* ------------------------------------------------------------------ */
/* Configuration                                                       */
/* ------------------------------------------------------------------ */

#define MAX_ALLOW 16
#define MAX_BTF 16

struct btf_expect {
	char release[128];
	char sha[65];
};

static const char *g_allow_release[MAX_ALLOW];
static int g_allow_count;
static struct btf_expect g_btf[MAX_BTF];
static int g_btf_count;

static const char *g_release_override;
static const char *g_symbols_file;
static const char *g_payload;
static const char *g_payload_sha;
static const char *g_for_backend;
static const char *g_data_dir = "/data";
static const char *g_pidns_expect = "4026531836";
static unsigned long long g_min_free_mib = 64;
static int g_all_gates;
static int g_skip_btf;
static int g_skip_symbols;
static int g_skip_backend;
static int g_strict_oops;
static int g_require_l1;
static int g_downgrade_l0;

/* Keys an explicit CLI option already set: a config file must never clobber
 * them, no matter where --config sits on the command line. */
#define CLI_PAYLOAD     (1u << 0)
#define CLI_PAYLOAD_SHA (1u << 1)
#define CLI_SYMBOLS     (1u << 2)
#define CLI_DATA_DIR    (1u << 3)
#define CLI_MIN_FREE    (1u << 4)
#define CLI_PIDNS       (1u << 5)
#define CLI_STRICT      (1u << 6)
static unsigned g_cli_keys;
/* Config files are queued during argument parsing and applied afterwards, so
 * their relative order to the CLI options cannot affect precedence. */
#define MAX_CONFIGS 8
static const char *g_config_paths[MAX_CONFIGS];
static int g_config_count;

/* Built in whitelist: the two audited Android 17 / 6.18.21 O1 releases. */
static const char *const g_builtin_release[] = {
	"6.18.21-android17-5-g284297031c53-abogki553682993-4k",
	"6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k",
};

/* Measured on the accepted g284 device. */
static const char *const g_builtin_btf_release =
	"6.18.21-android17-5-g284297031c53-abogki553682993-4k";
static const char *const g_builtin_btf_sha =
	"12d583a3afc87e1929df179977c8f8e6de8789afd521acdf99fafcad6c93b79d";

static void add_allow(const char *rel)
{
	if (g_allow_count >= MAX_ALLOW) {
		fprintf(stderr, "ds-preflight: too many --allow-release entries\n");
		exit(DS_E_USAGE);
	}
	g_allow_release[g_allow_count++] = rel;
}

static void add_btf(const char *rel, const char *sha)
{
	if (g_btf_count >= MAX_BTF) {
		fprintf(stderr, "ds-preflight: too many btf_sha256 entries\n");
		exit(DS_E_USAGE);
	}
	snprintf(g_btf[g_btf_count].release, sizeof(g_btf[0].release), "%s", rel ? rel : "*");
	snprintf(g_btf[g_btf_count].sha, sizeof(g_btf[0].sha), "%s", sha);
	g_btf_count++;
}

static int release_allowed(const char *rel)
{
	int i;

	for (i = 0; i < (int)(sizeof(g_builtin_release) / sizeof(g_builtin_release[0])); i++)
		if (strcmp(rel, g_builtin_release[i]) == 0)
			return 1;
	for (i = 0; i < g_allow_count; i++)
		if (strcmp(rel, g_allow_release[i]) == 0)
			return 1;
	return 0;
}

/* Resolve the expected BTF digest for a release; NULL when unknown. */
static const char *btf_expected(const char *rel)
{
	int i;

	for (i = 0; i < g_btf_count; i++)
		if (strcmp(g_btf[i].release, "*") == 0 ||
		    strcmp(g_btf[i].release, rel) == 0)
			return g_btf[i].sha;
	if (strcmp(rel, g_builtin_btf_release) == 0)
		return g_builtin_btf_sha;
	return NULL;
}

static void load_config(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[512];

	if (!f) {
		fprintf(stderr, "ds-preflight: cannot read config %s: %s\n",
			path, strerror(errno));
		exit(DS_E_USAGE);
	}
	while (fgets(line, sizeof(line), f)) {
		char *eq, *key = line, *val;
		size_t len;

		while (*key == ' ' || *key == '\t')
			key++;
		if (*key == '#' || *key == '\n' || !*key)
			continue;
		len = strlen(key);
		while (len && (key[len - 1] == '\n' || key[len - 1] == '\r' ||
			       key[len - 1] == ' ' || key[len - 1] == '\t'))
			key[--len] = '\0';
		eq = strchr(key, '=');
		if (!eq)
			continue;
		*eq = '\0';
		val = eq + 1;
		while (*val == ' ' || *val == '\t')
			val++;
		len = strlen(key);
		while (len && (key[len - 1] == ' ' || key[len - 1] == '\t'))
			key[--len] = '\0';

		if (strcmp(key, "allow_release") == 0) {
			add_allow(strdup(val));
		} else if (strncmp(key, "btf_sha256", 10) == 0) {
			const char *rel = "*";

			if (key[10] == '.')
				rel = key + 11;
			add_btf(rel, val);
		} else if (strcmp(key, "symbols") == 0) {
			if (!(g_cli_keys & CLI_SYMBOLS))
				g_symbols_file = strdup(val);
		} else if (strcmp(key, "payload") == 0) {
			if (!(g_cli_keys & CLI_PAYLOAD))
				g_payload = strdup(val);
		} else if (strcmp(key, "payload_sha256") == 0) {
			if (!(g_cli_keys & CLI_PAYLOAD_SHA))
				g_payload_sha = strdup(val);
		} else if (strcmp(key, "data_dir") == 0) {
			if (!(g_cli_keys & CLI_DATA_DIR))
				g_data_dir = strdup(val);
		} else if (strcmp(key, "min_free_mib") == 0) {
			if (!(g_cli_keys & CLI_MIN_FREE))
				g_min_free_mib = strtoull(val, NULL, 10);
		} else if (strcmp(key, "pidns_init_inode") == 0) {
			if (!(g_cli_keys & CLI_PIDNS))
				g_pidns_expect = strdup(val);
		} else if (strcmp(key, "strict_panic_on_oops") == 0) {
			if (!(g_cli_keys & CLI_STRICT))
				g_strict_oops = atoi(val) ? 1 : 0;
		}
	}
	fclose(f);
}

/* ------------------------------------------------------------------ */
/* Gate results                                                        */
/* ------------------------------------------------------------------ */

struct gate_result {
	const char *id;
	const char *status;	/* OK / FAIL / SKIP / WARN */
	char detail[512];
	int code;
};

static struct gate_result g_gates[8];

static void gate_set(int idx, const char *id, const char *status,
		     int code, const char *fmt, ...)
{
	va_list ap;

	g_gates[idx].id = id;
	g_gates[idx].status = status;
	g_gates[idx].code = code;
	va_start(ap, fmt);
	vsnprintf(g_gates[idx].detail, sizeof(g_gates[idx].detail), fmt, ap);
	va_end(ap);
}

static void gate_print(int idx)
{
	msg("[%d/8] %-14s %-5s %s\n", idx + 1, g_gates[idx].id,
	    g_gates[idx].status, g_gates[idx].detail);
}

/* ------------------------------------------------------------------ */
/* Gates                                                               */
/* ------------------------------------------------------------------ */

static char g_release[256];

static int gate_release(void)
{
	if (g_release_override) {
		snprintf(g_release, sizeof(g_release), "%s", g_release_override);
	} else if (g_root[0] && strcmp(g_root, "/") != 0) {
		if (read_trimmed(rooted("/proc/sys/kernel/osrelease"),
				 g_release, sizeof(g_release)) < 0) {
			gate_set(0, "release", "FAIL", DS_E_RELEASE,
				 "cannot read %s", rooted("/proc/sys/kernel/osrelease"));
			return DS_E_RELEASE;
		}
	} else {
		struct utsname u;

		if (uname(&u) < 0) {
			gate_set(0, "release", "FAIL", DS_E_RELEASE,
				 "uname failed: %s", strerror(errno));
			return DS_E_RELEASE;
		}
		snprintf(g_release, sizeof(g_release), "%s", u.release);
	}

	if (!release_allowed(g_release)) {
		gate_set(0, "release", "FAIL", DS_E_RELEASE,
			 "not whitelisted: %s", g_release);
		return DS_E_RELEASE;
	}
	gate_set(0, "release", "OK", 0, "%s", g_release);
	return 0;
}

static int gate_btf(void)
{
	char hex[65];
	const char *want;

	if (g_skip_btf) {
		gate_set(1, "btf", "SKIP", 0, "--no-btf-check");
		return 0;
	}
	want = btf_expected(g_release);
	if (!want) {
		gate_set(1, "btf", "FAIL", DS_E_BTF,
			 "no recorded BTF digest for %s (set btf_sha256.%s=...)",
			 g_release, g_release);
		return DS_E_BTF;
	}
	if (sha256_file(rooted("/sys/kernel/btf/vmlinux"), hex) < 0) {
		gate_set(1, "btf", "FAIL", DS_E_BTF,
			 "cannot hash %s: %s", rooted("/sys/kernel/btf/vmlinux"),
			 strerror(errno));
		return DS_E_BTF;
	}
	if (strcmp(hex, want) != 0) {
		gate_set(1, "btf", "FAIL", DS_E_BTF,
			 "mismatch: have %s want %s", hex, want);
		return DS_E_BTF;
	}
	gate_set(1, "btf", "OK", 0, "%s", hex);
	return 0;
}

static int gate_symbols(void)
{
	const char *const *list = ds_import_symbols;
	unsigned count = ds_import_symbol_count;
	char missing[256];
	int missing_count = 0;
	unsigned i;
	FILE *f = NULL;

	if (g_skip_symbols) {
		gate_set(2, "symbols", "SKIP", 0, "--no-symbol-check");
		return 0;
	}
	if (g_symbols_file) {
		static char *ext[4096];
		static char storage[4096][128];
		char line[128];

		f = fopen(g_symbols_file, "r");
		if (!f) {
			gate_set(2, "symbols", "FAIL", DS_E_SYMBOLS,
				 "cannot read %s: %s", g_symbols_file, strerror(errno));
			return DS_E_SYMBOLS;
		}
		count = 0;
		while (fgets(line, sizeof(line), f) && count < 4096) {
			char *p = line, *name;
			int field = 0;

			while (*p && field < 2) {
				while (*p && *p != ' ')
					p++;
				while (*p == ' ')
					p++;
				field++;
			}
			name = p;
			while (*p && *p != ' ' && *p != '\n' && *p != '\t')
				p++;
			*p = '\0';
			if (!*name)
				continue;
			snprintf(storage[count], sizeof(storage[0]), "%s", name);
			ext[count] = storage[count];
			count++;
		}
		fclose(f);
		list = (const char *const *)ext;
	}

	if (load_kallsyms(rooted("/proc/kallsyms")) < 0) {
		gate_set(2, "symbols", "FAIL", DS_E_SYMBOLS,
			 "cannot read %s: %s", rooted("/proc/kallsyms"), strerror(errno));
		return DS_E_SYMBOLS;
	}

	missing[0] = '\0';
	for (i = 0; i < count; i++) {
		if (sym_has(list[i]))
			continue;
		if (missing_count < 4) {
			size_t used = strlen(missing);

			snprintf(missing + used, sizeof(missing) - used, "%s%s",
				 used ? "," : "", list[i]);
		}
		missing_count++;
	}
	if (missing_count) {
		gate_set(2, "symbols", "FAIL", DS_E_SYMBOLS,
			 "%d/%u missing (%s%s)", missing_count, count, missing,
			 missing_count > 4 ? ",..." : "");
		return DS_E_SYMBOLS;
	}
	gate_set(2, "symbols", "OK", 0, "%u/%u present", count, count);
	return 0;
}

static int gate_selinux(void)
{
	char buf[64];
	const char *enforce = rooted("/sys/fs/selinux/enforce");
	struct stat st;
	int n;

	if (stat(rooted("/sys/fs/selinux"), &st) < 0 && errno == ENOENT) {
		gate_set(3, "selinux", "FAIL", DS_E_SELINUX,
			 "SELinux disabled: %s absent", rooted("/sys/fs/selinux"));
		return DS_E_SELINUX;
	}
	n = read_trimmed(enforce, buf, sizeof(buf));
	if (n < 0) {
		gate_set(3, "selinux", "FAIL", DS_E_SELINUX,
			 "SELinux disabled: %s unreadable", enforce);
		return DS_E_SELINUX;
	}
	if (strcmp(buf, "1") == 0) {
		gate_set(3, "selinux", "OK", 0, "Enforcing");
		return 0;
	}
	if (strcmp(buf, "0") == 0) {
		gate_set(3, "selinux", "OK", 0, "Permissive");
		return 0;
	}
	gate_set(3, "selinux", "FAIL", DS_E_SELINUX,
		 "unexpected %s content: %s", enforce, buf);
	return DS_E_SELINUX;
}

static int gate_panic_on_warn(void)
{
	char buf[32];
	const char *path = rooted("/proc/sys/kernel/panic_on_warn");
	int n = read_trimmed(path, buf, sizeof(buf));

	if (n < 0) {
		gate_set(4, "panic_on_warn", "FAIL", DS_E_PANIC_ON_WARN,
			 "unreadable %s; refusing to load", path);
		return DS_E_PANIC_ON_WARN;
	}
	if (strcmp(buf, "0") != 0) {
		gate_set(4, "panic_on_warn", "FAIL", DS_E_PANIC_ON_WARN,
			 "panic_on_warn=%s; a single WARN would restart the device", buf);
		return DS_E_PANIC_ON_WARN;
	}
	gate_set(4, "panic_on_warn", "OK", 0, "0");
	return 0;
}

static int gate_panic_on_oops(void)
{
	char buf[32];
	const char *path = rooted("/proc/sys/kernel/panic_on_oops");
	int n = read_trimmed(path, buf, sizeof(buf));

	if (n < 0) {
		gate_set(5, "panic_on_oops", "WARN", 0,
			 "unreadable %s; assuming 0", path);
		return 0;
	}
	if (strcmp(buf, "1") == 0) {
		g_downgrade_l0 = 1;
		msg("DOWNGRADE_L0_ONLY\n");
		if (g_strict_oops) {
			gate_set(5, "panic_on_oops", "FAIL", DS_E_PANIC_ON_OOPS,
				 "1 and --strict-panic-on-oops forbids L0 only");
			return DS_E_PANIC_ON_OOPS;
		}
		gate_set(5, "panic_on_oops", "WARN", 0,
			 "1 -> DOWNGRADE_L0_ONLY");
		return 0;
	}
	gate_set(5, "panic_on_oops", "OK", 0, "%s", buf);
	return 0;
}

/* Gate 7: exactly one namespace backend may be resident. */
static int gate_backend(void)
{
	FILE *f;

	if (g_skip_backend) {
		gate_set(6, "backend", "SKIP", 0, "--no-backend-check");
		return 0;
	}
	char line[512];
	int droid_lkm = 0, droidspaces_ns = 0;
	char link[PATH_MAX];
	char expect[64];

	f = fopen(rooted("/proc/modules"), "r");
	if (!f) {
		gate_set(6, "backend", "FAIL", DS_E_BACKEND,
			 "cannot read %s: %s", rooted("/proc/modules"), strerror(errno));
		return DS_E_BACKEND;
	}
	while (fgets(line, sizeof(line), f)) {
		char name[128];
		size_t i = 0;

		while (line[i] && line[i] != ' ' && line[i] != '\n' &&
		       i + 1 < sizeof(name)) {
			name[i] = line[i];
			i++;
		}
		name[i] = '\0';
		if (strcmp(name, "droid_lkm") == 0)
			droid_lkm = 1;
		if (strcmp(name, "droidspaces_ns") == 0)
			droidspaces_ns = 1;
	}
	fclose(f);

	if (droid_lkm) {
		gate_set(6, "backend", "FAIL", DS_E_BACKEND,
			 "droid_lkm is resident; two PID/IPC backends cannot coexist");
		return DS_E_BACKEND;
	}

	{
		int want_droid_lkm = 0;

		if (g_for_backend) {
			want_droid_lkm = (strcmp(g_for_backend, "droid_lkm") == 0);
		} else if (g_payload) {
			const char *base = strrchr(g_payload, '/');

			base = base ? base + 1 : g_payload;
			if (strncmp(base, "droid_lkm", 9) == 0)
				want_droid_lkm = 1;
		}
		if (want_droid_lkm && droidspaces_ns) {
			gate_set(6, "backend", "FAIL", DS_E_BACKEND,
				 "droidspaces_ns is resident; two PID/IPC backends cannot coexist");
			return DS_E_BACKEND;
		}
	}

	/* Native PID namespaces already active: the prototype requires them absent. */
	{
		ssize_t n = readlink(rooted("/proc/self/ns/pid"), link,
				     sizeof(link) - 1);

		if (n < 0) {
			/* ENOENT is the state this tier exists to patch in: a kernel
			 * built without CONFIG_PID_NS exposes no per-process ns/pid
			 * symlink at all.
			 * Treating that as a hard failure made gate 7 reject every
			 * stock boot, which is exactly the target configuration.  Fall
			 * through to the kallsyms probe, the authoritative native
			 * PID_NS test; any other errno is still fatal. */
			if (errno != ENOENT) {
				gate_set(6, "backend", "FAIL", DS_E_BACKEND,
					 "cannot resolve %s: %s",
					 rooted("/proc/self/ns/pid"), strerror(errno));
				return DS_E_BACKEND;
			}
			link[0] = '\0';
		} else {
			link[n] = '\0';
			snprintf(expect, sizeof(expect), "pid:[%s]", g_pidns_expect);
			if (strcmp(link, expect) != 0) {
				gate_set(6, "backend", "FAIL", DS_E_BACKEND,
					 "%s -> %s, expected the initial namespace %s",
					 rooted("/proc/self/ns/pid"), link, expect);
				return DS_E_BACKEND;
			}
		}
	}
	/* Gate 3 may have been skipped; the kallsyms probe still needs a table. */
	if (g_sym_count == 0)
		load_kallsyms(rooted("/proc/kallsyms"));
	if (sym_has("pidns_operations")) {
		gate_set(6, "backend", "FAIL", DS_E_BACKEND,
			 "kernel already provides pidns_operations; native PID namespaces are enabled");
		return DS_E_BACKEND;
	}
	if (droidspaces_ns)
		gate_set(6, "backend", "OK", 0,
			 "droidspaces_ns already resident; load is idempotent");
	else
		gate_set(6, "backend", "OK", 0, "no competing backend");
	return 0;
}

static int gate_payload(void)
{
	struct statvfs vfs;
	unsigned long long free_mib;
	unsigned long long avail, frsize, bytes;
	char hex[65];
	const char *data = rooted(g_data_dir);

	if (g_payload) {
		if (!g_payload_sha) {
			gate_set(7, "payload", "FAIL", DS_E_PAYLOAD,
				 "--payload given without --payload-sha256");
			return DS_E_PAYLOAD;
		}
		if (sha256_file(g_payload, hex) < 0) {
			gate_set(7, "payload", "FAIL", DS_E_PAYLOAD,
				 "cannot hash %s: %s", g_payload, strerror(errno));
			return DS_E_PAYLOAD;
		}
		if (strcmp(hex, g_payload_sha) != 0) {
			gate_set(7, "payload", "FAIL", DS_E_PAYLOAD,
				 "%s mismatch: have %s want %s", g_payload, hex,
				 g_payload_sha);
			return DS_E_PAYLOAD;
		}
	}

	if (statvfs(data, &vfs) < 0) {
		gate_set(7, "payload", "FAIL", DS_E_SPACE,
			 "cannot statvfs %s: %s", data, strerror(errno));
		return DS_E_SPACE;
	}
	/* Fail closed on a filesystem that cannot report its free space: some
	 * sandboxed / FUSE / network layers fill unknown fields with ~0 (read
	 * back as a negative block count).  A naive (u64)f_bavail * f_frsize
	 * then overflows and the gate misreads "unknown" as "petabytes free". */
	frsize = (unsigned long long)vfs.f_frsize;
	avail = (unsigned long long)vfs.f_bavail;
	if (frsize == 0) {
		gate_set(7, "payload", "FAIL", DS_E_SPACE,
			 "%s: statvfs reported f_frsize=0; free space unknown", data);
		return DS_E_SPACE;
	}
	bytes = avail * frsize;
	if (avail != 0 && bytes / frsize != avail) {
		gate_set(7, "payload", "FAIL", DS_E_SPACE,
			 "%s: statvfs free block count is not trustworthy "
			 "(%llu blocks x %lu block size overflowed); free space unknown",
			 data, avail, vfs.f_frsize);
		return DS_E_SPACE;
	}
	free_mib = bytes / (1024ULL * 1024ULL);
	if (free_mib <= g_min_free_mib) {
		gate_set(7, "payload", "FAIL", DS_E_SPACE,
			 "%s has %llu MiB free, need > %llu MiB", data, free_mib,
			 g_min_free_mib);
		return DS_E_SPACE;
	}
	if (g_payload)
		gate_set(7, "payload", "OK", 0, "%s verified, %s free %llu MiB",
			 g_payload, data, free_mib);
	else
		gate_set(7, "payload", "OK", 0, "no payload requested, %s free %llu MiB",
			 data, free_mib);
	return 0;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

static void usage(FILE *out)
{
	fprintf(out,
"usage: ds-preflight [options]\n"
"\n"
"  --root DIR             resolve every device path below DIR (mock testing)\n"
"  --release STR          override the detected kernel release\n"
"  --allow-release STR    extend the release whitelist (repeatable)\n"
"  --btf-sha256[.REL]=S   record an expected BTF digest (config file only)\n"
"  --config FILE          read key=value settings\n"
"  --symbols FILE         read the import list from FILE instead of the build\n"
"  --payload FILE         kernel module to hash\n"
"  --payload-sha256 HEX   expected digest for --payload\n"
"  --for-backend NAME     target backend: droidspaces_ns (default) or droid_lkm\n"
"  --data-dir DIR         filesystem checked for free space (default /data)\n"
"  --min-free-mib N       required free space (default 64)\n"
"  --pidns-init-inode N   inode of the initial PID namespace\n"
"  --strict-panic-on-oops treat panic_on_oops=1 as fatal\n"
"  --require-l1           refuse to continue when only L0 is possible\n"
"  --no-btf-check         skip gate 2\n"
"  --no-symbol-check      skip gate 3\n"
"  --no-backend-check     skip gate 7 (install-time checks only)\n"
"  --all                  run every gate instead of stopping at the first failure\n"
"  --json                 machine readable result\n"
"  --verbose              echo gate details\n"
"  --help                 this text\n"
"\n"
"exit codes: 0 ok, 2 usage, 3 internal, 10 release, 11 btf, 12 symbols,\n"
"            13 selinux, 14 panic_on_warn, 15 panic_on_oops, 16 backend,\n"
"            17 payload, 18 free space\n");
}

static int parse_args(int argc, char **argv)
{
	int i;

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		const char *v = (i + 1 < argc) ? argv[i + 1] : NULL;

		if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
			usage(stdout);
			exit(DS_OK);
		} else if (strcmp(a, "--root") == 0 && v) {
			g_root = v; i++;
		} else if (strcmp(a, "--release") == 0 && v) {
			g_release_override = v; i++;
		} else if (strcmp(a, "--allow-release") == 0 && v) {
			add_allow(v); i++;
		} else if (strcmp(a, "--config") == 0 && v) {
			if (g_config_count < MAX_CONFIGS)
				g_config_paths[g_config_count++] = v;
			i++;
		} else if (strcmp(a, "--symbols") == 0 && v) {
			g_symbols_file = v; g_cli_keys |= CLI_SYMBOLS; i++;
		} else if (strcmp(a, "--payload") == 0 && v) {
			g_payload = v; g_cli_keys |= CLI_PAYLOAD; i++;
		} else if (strcmp(a, "--payload-sha256") == 0 && v) {
			g_payload_sha = v; g_cli_keys |= CLI_PAYLOAD_SHA; i++;
		} else if (strcmp(a, "--for-backend") == 0 && v) {
			if (strcmp(v, "droid_lkm") != 0 &&
			    strcmp(v, "droidspaces_ns") != 0) {
				fprintf(stderr, "ds-preflight: invalid --for-backend %s\n", v);
				usage(stderr);
				return DS_E_USAGE;
			}
			g_for_backend = v; i++;
		} else if (strcmp(a, "--data-dir") == 0 && v) {
			g_data_dir = v; g_cli_keys |= CLI_DATA_DIR; i++;
		} else if (strcmp(a, "--min-free-mib") == 0 && v) {
			g_min_free_mib = strtoull(v, NULL, 10);
			g_cli_keys |= CLI_MIN_FREE; i++;
		} else if (strcmp(a, "--pidns-init-inode") == 0 && v) {
			g_pidns_expect = v; g_cli_keys |= CLI_PIDNS; i++;
		} else if (strcmp(a, "--strict-panic-on-oops") == 0) {
			g_strict_oops = 1; g_cli_keys |= CLI_STRICT;
		} else if (strcmp(a, "--require-l1") == 0) {
			g_require_l1 = 1;
		} else if (strcmp(a, "--no-btf-check") == 0) {
			g_skip_btf = 1;
		} else if (strcmp(a, "--no-symbol-check") == 0) {
			g_skip_symbols = 1;
		} else if (strcmp(a, "--no-backend-check") == 0) {
			g_skip_backend = 1;
		} else if (strcmp(a, "--all") == 0) {
			g_all_gates = 1;
		} else if (strcmp(a, "--json") == 0) {
			g_json = 1;
		} else if (strcmp(a, "--verbose") == 0) {
			g_verbose = 1;
		} else {
			fprintf(stderr, "ds-preflight: unknown or incomplete option %s\n", a);
			usage(stderr);
			return DS_E_USAGE;
		}
	}

	/* Config files apply after the whole command line has been parsed: an
	 * explicit CLI option always wins over a config key, whatever the order
	 * in which both appear. */
	for (i = 0; i < g_config_count; i++)
		load_config(g_config_paths[i]);
	return 0;
}

int main(int argc, char **argv)
{
	int rc = 0, first = 0, i;
	char rel_json[512], det_json[512];

	memset(g_gates, 0, sizeof(g_gates));
	if (parse_args(argc, argv) != 0)
		return DS_E_USAGE;

	/* Gate 1 must run first: later gates key off the release string. */
	rc = gate_release();
	if (rc && !g_all_gates)
		goto done;

	if (!rc || g_all_gates) {
		rc = gate_btf();
		if (rc && !g_all_gates)
			goto done;
		rc = gate_symbols();
		if (rc && !g_all_gates)
			goto done;
		rc = gate_selinux();
		if (rc && !g_all_gates)
			goto done;
		rc = gate_panic_on_warn();
		if (rc && !g_all_gates)
			goto done;
		rc = gate_panic_on_oops();
		if (rc && !g_all_gates)
			goto done;
		rc = gate_backend();
		if (rc && !g_all_gates)
			goto done;
		rc = gate_payload();
		if (rc && !g_all_gates)
			goto done;
	}

done:
	/* First failing gate decides the exit code; a strict gate that returned
	 * a code without being marked FAIL still has to block the run. */
	for (i = 0; i < 8; i++) {
		if (g_gates[i].status && strcmp(g_gates[i].status, "FAIL") == 0) {
			first = g_gates[i].code;
			break;
		}
	}
	if (!first && rc && !g_all_gates)
		first = rc;
	if (g_require_l1 && g_downgrade_l0) {
		first = DS_E_PANIC_ON_OOPS;
		if (g_gates[5].status && strcmp(g_gates[5].status, "WARN") == 0) {
			g_gates[5].status = "FAIL";
			g_gates[5].code = DS_E_PANIC_ON_OOPS;
		}
	}

	if (g_json) {
		json_escape(g_release, rel_json, sizeof(rel_json));
		printf("{\"release\":\"%s\",\"downgrade_l0_only\":%s,\"exit\":%d,\"gates\":[",
		       rel_json, g_downgrade_l0 ? "true" : "false", first);
		for (i = 0; i < 8; i++) {
			json_escape(g_gates[i].detail, det_json, sizeof(det_json));
			printf("%s{\"gate\":%d,\"id\":\"%s\",\"status\":\"%s\",\"code\":%d,\"detail\":\"%s\"}",
			       i ? "," : "", i + 1,
			       g_gates[i].id ? g_gates[i].id : "",
			       g_gates[i].status ? g_gates[i].status : "SKIP",
			       g_gates[i].code, det_json);
		}
		printf("]}\n");
	} else {
		for (i = 0; i < 8; i++) {
			if (!g_gates[i].status)
				continue;
			gate_print(i);
		}
		if (first)
			msg("RESULT: BLOCKED (exit %d)\n", first);
		else if (g_downgrade_l0)
			msg("RESULT: OK L0_ONLY\n");
		else
			msg("RESULT: OK\n");
	}
	return first;
}
