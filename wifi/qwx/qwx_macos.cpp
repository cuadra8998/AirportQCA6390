/*
 * qwx_macos.cpp - what the shared macOS layer (airport/, qwz_sysctl.cpp)
 * expects from the driver core, for the qwx(4) / QCA6390 build.
 *
 * The WCN7850 build gets these from qwz_mon.c (monitor capture, the native
 * AWDL cell behind AirDrop), qwz_life.cpp and qwz.c. None of that is ported
 * to ath11k: the monitor and AWDL entry points answer "no cell, not
 * supported", so the airport layer and the debug.qwz.* sysctls see a chip
 * without a capture cell, and AirDrop stays off.
 *
 * GPL-2.0-or-later (see LICENSE).
 */
#include "qwz_compat.h"
#include "qwz_mon.h"
#include "qwz_life.h"

/* ---- qwz_life ----------------------------------------------------------- */

const char *const qwz_dead_names[] = { "none", "RDDM", "SYS_ERR", "LINK", "WMI_SILENT", "DEADLINE", "INJECT", "USER", "INTERFACE_INIT" };

/*
 * WPA3 (SAE) runs in itl80211's net80211 and needs the firmware to pass
 * host-built authentication frames; that path is verified for qwz only. Keep
 * qwx on WPA2 whatever debug.qwz.wpa3 says. Management frame protection stays
 * as qwx(4) set it at attach (IEEE80211_C_MFP), as on OpenBSD.
 */
void
qwz_wpa3_sync(struct ieee80211com *ic)
{
	ic->ic_wpa3 = 0;
}

/* qwx(4) does not do 802.11ax (HE) yet, so 160 MHz never applies. */
void
qwz_he160_sync(struct ieee80211com *ic)
{
	(void)ic;
}

/* ---- qwz_mon: no capture cell on this chip ------------------------------ */

uint32_t qwz_mon_flags;
uint32_t qwz_mon_hold;
uint32_t qwz_mon_tx_mode;
char qwz_mon_bssid_str[32];

int qwz_mon_set(int chan) { return chan == 0 ? 0 : ENOTSUP; }
int qwz_mon_user_set(int chan) { return chan == 0 ? 0 : ENOTSUP; }
int qwz_mon_status(void) { return 0; }
int qwz_mon_holding(struct ieee80211com *ic) { (void)ic; return 0; }
int qwz_mon_scan_hold(struct ieee80211com *ic) { (void)ic; return 0; }
int qwz_mon_coex_running_ic(struct ieee80211com *ic) { (void)ic; return 0; }
int qwz_mon_native_pause(struct ieee80211com *ic) { (void)ic; return ENOTSUP; }
int qwz_mon_awdlif(const char *cmd) { (void)cmd; return ENOTSUP; }
int qwz_mon_peer(const char *cmd) { (void)cmd; return ENOTSUP; }
int qwz_mon_tx(int ops) { (void)ops; return ENOTSUP; }
int qwz_mon_tx_frame(const void *buf, size_t len) { (void)buf; (void)len; return ENOTSUP; }
int qwz_mon_tx_raw(const uint8_t *frame, size_t len) { (void)frame; (void)len; return ENOTSUP; }
int qwz_mon_tx_room(void) { return 0; }
int qwz_mon_native_tx_ready(void) { return 0; }
int qwz_mon_native_busy(void) { return 0; }
void qwz_mon_native_auto_enable(int enable) { (void)enable; }
void qwz_mon_native_auto_tick(void) {}
const char *qwz_mon_native_auto_state(void) { return "unsupported"; }
int qwz_mon_native_preferred_channel(void) { return 0; }
int qwz_mon_native_set_preferred_channel(int chan) { (void)chan; return ENOTSUP; }
int qwz_mon_native_resend_first(unsigned int from, uint8_t *dest) { (void)from; (void)dest; return -1; }
int qwz_mon_native_resend_blocks(const uint8_t *dest) { (void)dest; return 0; }
int qwz_mon_native_resend_send(unsigned int index) { (void)index; return ENOTSUP; }
void qwz_mon_set_native_rx(qwz_mon_native_rx_fn fn, void *arg) { (void)fn; (void)arg; }
void qwz_mon_set_native_plan(qwz_mon_native_plan_fn fn, void *arg) { (void)fn; (void)arg; }
void qwz_mon_native_get_tx_stats(struct qwz_mon_native_tx_stats *st) { memset(st, 0, sizeof(*st)); }
void qwz_mon_scanfix_get(struct qwz_scanfix_state *s) { memset(s, 0, sizeof(*s)); }
void qwz_mon_radio_get_info(struct qwz_mon_radio_info *ri) { memset(ri, 0, sizeof(*ri)); }
void qwz_mon_mac_str(char *out, size_t len) { if (len) out[0] = '\0'; }
size_t qwz_mon_cap_pending(void) { return 0; }
size_t qwz_mon_cap_drain(void *buf, size_t max) { (void)buf; (void)max; return 0; }
