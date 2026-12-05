/* SPDX-FileCopyrightText: 2026 The odi-oss contributors */
/* SPDX-License-Identifier: GPL-2.0-or-later */

/* The TK extended OAM (OUI 00:0D:B6), as the ONT of a KT line answers it.
 *
 * It is the extended OAM of the Teknovus EPON chips, which an OLT of that
 * family manages an ONU with whatever chip the ONU has. The stock firmware
 * of this stick holds a fixed table of 60 requests and their answers for
 * it, in a part of its OAM daemon that it never runs: all it has, and it
 * leaves an OLT without an answer as soon as it asks for one attribute
 * more, or sets another value. This file answers the way the ONT of a KT
 * line does: that way was taken from the firmware of such an ONT, analysed
 * as a black box like the stock firmware of this stick (docs/EPON.md), and
 * is held against a trace of that ONT on its line.
 *
 * A request is an opcode and what belongs to it:
 *
 *   01 get, 03 set   descriptors: branch 06 names the object the ones
 *                    behind it are about, branch 07 is an attribute, branch
 *                    09 an action. A get has three bytes a descriptor, a
 *                    set a length and a value behind them. The list is
 *                    walked as that ONT walks it: the same order, the same
 *                    bytes where it has nothing to say, the same places
 *                    where it stops. The answer (opcode 02, 04) repeats
 *                    each descriptor with its value, or with the one byte 80.
 *                    One request is answered where that ONT is silent: a
 *                    set of an object and nothing in it (tk_set()). And
 *                    one reads more than that ONT has there: action 0094
 *                    in a set, the queues an OLT wrote with action 0093.
 *   00               the information message: answered with what this ONU
 *                    is (a firmware number, a name, the MAC address of the
 *                    link, how many ports it has).
 *   05, 06           the multicast request: answered with four of its own
 *                    bytes.
 *
 * What the values are: for an attribute that ONT was seen to answer on its
 * line, what it answered; for the others it has, what it answers when
 * nothing was set.
 *
 * A set is answered and nothing is programmed, as everywhere in this
 * daemon (docs/EPON.md). What it asked for is kept the way that ONT keeps
 * it, so that the gets behind it read what they read there, and it is told
 * in the log and the status (util.h). A request that gets no answer is
 * counted and kept there too.
 *
 * KT OAM, which Korea Telecom runs on top of this, is kt.h.
 *
 * No syscall, no clock. test/epon_tk_test.c runs it on the host, against
 * every request and answer of the stock table and of the trace
 * (test/epon_pairs.c) among others.
 */
#ifndef ODI_EPON_TK_H
#define ODI_EPON_TK_H

#include "util.h"

#define TK_PORTS        UTIL_PORTS
#define TK_SETS         96      /* places for what the OLT set */
#define TK_SET_KEEP     44      /* bytes of a value that are kept */
#define TK_NAME_MAX     63      /* the name of an information answer: 64 bytes, NUL ended */
#define TK_VLANS        8       /* VLANs of a port that are kept for a read back */
#define TK_QUEUES_MAX   127     /* the queues an OLT writes: all the bytes a width can say */

/* The software download of a TK OLT (tk_sw_sink(), OLT_SW_DOWNLOAD), as a
 * line shows it; no document was at hand:
 *
 *   OLT  0a <file, 1 byte>                    a write request
 *   ONU  0c <block 0> <code 0>                go on, from block 0
 *   OLT  0b <block> <length> <data>           a block: two bytes each, then
 *                                             that many bytes of the image
 *                                             (512 where it was seen)
 *   ONU  0c <the block expected next> <0>     after every block
 *   ...
 *   OLT  0c <block> <code>                    its own acknowledgement ends
 *                                             the transfer: code 0 the file
 *                                             is complete, any other code
 *                                             the OLT calls it off
 *   ONU  0c <that block> <0>                  to a complete file only
 *
 * An acknowledgement that names the block just received instead of the
 * next one was seen to make the OLT call the transfer off. sw_data is
 * called with one of these three as its op.
 */
#define TK_OP_SW_REQ    0x0a
#define TK_OP_SW_DATA   0x0b
#define TK_OP_SW_ACK    0x0c

struct tk_vlan {
	uint16_t vid;
	uint8_t  mode;                  /* 2 or 1, as it was set */
};

struct tk_counters {
	uint32_t gets, sets;            /* requests answered */
	uint32_t attrs;                 /* descriptors answered with a value */
	uint32_t unknown;               /* descriptors answered 80: no such attribute */
	uint32_t others;                /* information messages and multicast requests answered */
	uint32_t sw_frames;             /* frames of a software download taken (tk_sw_sink()) */
	uint32_t sw_blocks;             /* of them, blocks of an image, each once and in order */
	uint32_t sw_bytes;              /* the bytes of the image in those blocks */
	uint32_t sw_images;             /* downloads the OLT ended as complete */
};

struct tk {
	struct util u;                  /* the hooks, what the OLT set, what got no answer (util.h) */
	struct util_set set[TK_SETS];
	uint8_t mac[6];                 /* the address of the link, for the information answer */
	uint8_t fw[2];                  /* the firmware number */
	uint8_t info_oui[3];            /* the information answer: the OUI, its bytes 2 to 4 */
	uint8_t info_product[4];        /* the product numbers, its bytes 5 to 8 */
	uint8_t info_chip[8];           /* what it ends with, of the chip: its bytes 91 to 98 */
	char name[TK_NAME_MAX + 1];     /* the name of the information answer */
	/* The OLT enabled (1) or disabled (0) user traffic: actions 00a2
	 * and 00a3. NULL: acknowledged like every other set. */
	void (*traffic)(void *ctx, int on);
	void *traffic_ctx;
	/* The reset action (09/0087), where it is allowed: tk_reboot(). */
	void (*reboot)(void *ctx);
	void *reboot_ctx;
	uint8_t  reboot_pending;        /* 2 asked in this request, 1 armed, with the time */
	uint32_t reboot_at_ms;
	/* The software download an OLT starts (tk_sw_sink()): 0 its frames
	 * go unanswered as every unknown one does, else the transfer is
	 * taken to its end and sw_data is told each step. sw_open while one
	 * runs, sw_next the block expected next. Nothing of an image is
	 * run. */
	uint8_t  sw_mode;
	uint8_t  sw_open;
	uint16_t sw_next;
	void (*sw_data)(void *ctx, uint8_t op, const uint8_t *data, uint32_t n);
	void *sw_ctx;

	/* What a get reads back, as that ONT keeps it. Index 0 of the
	 * per-port ones is the ONU as a whole (port 0 or 16). */
	uint16_t report_threshold;
	uint16_t mac_limit[TK_PORTS + 1];
	uint16_t age;
	uint8_t  learn_mode;
	uint8_t  bridge_mode;
	uint8_t  admin[TK_PORTS + 1];
	uint8_t  autoneg[TK_PORTS + 1];
	uint8_t  pause[TK_PORTS + 1];
	uint16_t tech[TK_PORTS + 1];
	uint8_t  shaper[TK_PORTS + 1][13];
	uint8_t  policer[TK_PORTS + 1][7];
	uint16_t pvid[TK_PORTS + 1];
	uint8_t  vlans[TK_PORTS + 1];
	struct tk_vlan vlan[TK_PORTS + 1][TK_VLANS];
	uint8_t  mc_robust, mc_groups, mc_queue[TK_PORTS];
	/* The queues an OLT wrote with action 0093, as they came, for it to
	 * read with action 0094 (tk_set()); queues_n 0: none yet. They are
	 * no queues of this ONU, and a lost link does not forget them: an
	 * ONT has them where they outlast the reset that OLT orders. */
	uint8_t  queues_n;
	uint8_t  queues[TK_QUEUES_MAX];
	struct tk_counters cnt;
};

/* mac is the address of the link (NULL: zeros), fw (two bytes) and name
 * (at most TK_NAME_MAX characters, cut there) what this ONU calls itself in
 * the information answer and in the attributes of that name: NULL for what
 * the stock firmware of this stick says, 6716 and 4GEONU. The hooks of
 * t->u (util_note(), util_hw()) are set after it. */
void tk_init(struct tk *t, const uint8_t mac[6], const uint8_t *fw, const char *name);
/* The one thing a TK set does besides being acknowledged, for who asks for
 * it: the ONT of the line passes no user frame before its OLT enables
 * traffic, and fn is told when that happens; and told 0 when the link
 * starts over. */
void tk_traffic(struct tk *t, void (*fn)(void *ctx, int on), void *ctx);
/* And the one order that is carried out, for who allows it: the reset
 * action (09/0087). That ONT answers 80 and reboots. Without fn this
 * answers 80 and stays, as before it was asked; with it, fn is called a
 * second after the answer left (tk_tick()), and the line of the set reads
 * "applied". */
void tk_reboot(struct tk *t, void (*fn)(void *ctx), void *ctx);
/* The software download (OLT_SW_DOWNLOAD). mode 0 (reject) leaves its frames
 * unanswered, as every unknown request; any other mode takes the transfer
 * to its end (the exchange is above) and counts it. fn, where there is one,
 * is told each step: op TK_OP_SW_REQ a transfer starts; TK_OP_SW_DATA n
 * bytes of the image, in order and each block once; TK_OP_SW_ACK the OLT
 * ended it, n its code (0: the file is complete). What becomes of the bytes
 * is fn's business; nothing of the image is run here. */
void tk_sw_sink(struct tk *t, uint8_t mode,
		void (*fn)(void *ctx, uint8_t op, const uint8_t *data, uint32_t n), void *ctx);
/* The three other places of the information answer where an ONU says what
 * it is, each as the bytes that go there: oui its bytes 2 to 4, product
 * (four bytes) its bytes 5 to 8, chip (eight bytes) its bytes 91 to 98.
 * NULL leaves a place as tk_init() made it: what the stock firmware of this
 * stick holds, 00 13 25, 80 32 80 32 and 02 03 d8 04 00 00 80 32. An ONT
 * fills them from its own hardware and settings; nothing here says what
 * each byte means, so they are set as bytes and not as numbers. Two things
 * are known of them: the stock bytes hold one number, 80 32, three times
 * (twice in product, once at the end of chip), and the last two bytes of
 * chip are what attribute 07/0081 reads, the low byte first. */
void tk_info_id(struct tk *t, const uint8_t *oui, const uint8_t *product, const uint8_t *chip);

/* The extension, for oam_link_org_add(): o is filled, t is its priv. */
void tk_org(struct oam_org *o, struct tk *t);
/* The pdu handler of struct oam_org, for a test to call directly. */
uint32_t tk_pdu(struct oam_link *l, void *priv, const uint8_t *data, uint32_t len,
		uint8_t *out, uint32_t room, uint32_t now_ms);
/* The tick of the extension: the reboot a reset action armed. */
void tk_tick(struct oam_link *l, void *priv, uint32_t now_ms);
/* The link starts over: what the OLT set is forgotten. */
void tk_reset(struct oam_link *l, void *priv);

#endif
