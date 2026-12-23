/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 mlody1212 <kudzo51@gmail.com> */
/* BCM4908 Runner (RDP) driver: what its own files share */
#ifndef _RDP_DRV_H_
#define _RDP_DRV_H_

#include <linux/seq_file.h>
#include <linux/types.h>

struct device;
struct seq_file;

/* a reserved-memory region of the Runner ("buffer": FPM pools, "flow": NAT cache and tables) */
struct rdp_mem {
	phys_addr_t phys;
	void *virt;
	u32 size;
};

extern struct rdp_mem rdp_buffer, rdp_flow;

int rdp_fpm_init(struct device *dev, void __iomem *regs, phys_addr_t pbase,
		 void *vbase, u32 size);

/* the Runner clock in MHz (rdp_main.c), for get_rdp_freq() */
extern unsigned int rdp_runner_mhz;

/* rdp_rx.c: the CPU RX rings on the crossbar UniMAC (rdpa_emac3, see bp_parse_mac_type()
 * of phy_bp_parsing_4908.c: Runner ports 0-2 face the SF2, port 3 is the crossbar's) */
#define RDP_EMAC	3
/* the CPU RX queue every reason goes to, as most reasons do on the stock; its ring raises
 * sub-interrupt RDP_RX_MAIN of the Runner's interrupt 0 */
#define RDP_RX_MAIN	3
struct platform_device;
int rdp_net_init(struct platform_device *pdev);
int rdp_wan_takeover(struct device *dev);
void rdp_wan_return(struct device *dev);
int rdp_rx_init(struct device *dev);
int rdp_rx_show(struct seq_file *s);
struct dentry;
void rdp_rx_diag_debugfs_init(struct dentry *dir);
void rdp_cfgdump_init(struct dentry *dir);
void rdp_fc_test_debugfs_init(struct dentry *dir);
void rdp_fpm_stats_show(struct seq_file *s);
struct net_device;
struct napi_struct;
struct sk_buff;
void rdp_rx_net_attach(bool on);
bool rdp_rx_pending(void);
int rdp_rx_poll(struct net_device *ndev, struct napi_struct *napi, int budget);
int rdp_emac_show(struct seq_file *s);

/* rdp_tx.c: transmitting from the CPU through the Runner to EMAC 3 */
int rdp_tm_init(struct device *dev);
int rdp_tx_test(struct device *dev, unsigned int n);
int rdp_tx_skb(struct device *dev, struct sk_buff *skb);
int rdp_tx_skb_lan(struct device *dev, struct sk_buff *skb, unsigned int port);
struct device *rdp_rx_dev_get(void);
void rdp_tx_reclaim_now(void);
void rdp_emac_loopback(struct device *dev, bool on);
void rdp_tx_stats_show(struct seq_file *s);

/* a reset of the Runner block with everything on top of it set up again; 0 or a negative error */
int rdp_restart(void);
#ifdef RDP_TEST
extern int rdp_test_fail[3];
void rdp_wd_test_give_up(void);
int rdp_test_lan(bool runner);
#endif
/* rdp_lan.c */
int rdp_lan_tables(void);
void rdp_lan_emac(bool rx);
int rdp_lan_cutover(void);
void rdp_lan_quiesce(void);
int rdp_lan_restart(void);
void rdp_lan_back(void);
void rdp_lan_show(struct seq_file *s);
u8 rdp_lan_lookup(unsigned int sf2_port);
/* rdp_flow.c */
enum tc_setup_type;
struct net_device;
int rdp_flow_setup_tc(struct net_device *dev, enum tc_setup_type type, void *type_data);
void rdp_flow_tos_note(const u8 *frame, u32 len, bool tagged);
int rdp_flow_init(void);
void rdp_flow_exit(void);
void rdp_flow_quiesce(void);
void rdp_flow_restart(void);
void rdp_flow_show(struct seq_file *s);
/* rdp_net.c: the WAN socket's interface, when the Runner has one */
struct net_device *rdp_net_wan(void);
void rdp_net_lan_needs_ring(bool on);
extern struct net_device *rdp_lan_conduit;
/* rdp_fpm.c */
u32 rdp_fpm_free_tokens(void);
/* rdp_rx.c: frames longer than a frame can be, the sign of a list gone wrong */
extern u64 rdp_rx_overlong;
extern u32 rdp_rx_overlong_len, rdp_rx_overlong_port, rdp_rx_overlong_reason;
void rdp_emac_link(int speed, bool full, bool rx_pause, bool tx_pause);
void rdp_rx_counters_show(struct seq_file *s);
void rdp_rx_coalesce(void);
void rdp_emac_stats_update(void);
struct rtnl_link_stats64;
void rdp_emac_stats_get(struct rtnl_link_stats64 *s);
int rdp_hw_lock(void);
void rdp_hw_unlock(void);
void rdp_fc_test_forget(void);
void rdp_traffic_read(u32 *in, u32 *dropped, u64 *out);
u32 rdp_emac_tx_frames(unsigned int way);
u32 rdp_emac_pause_frames(unsigned int way);
u64 rdp_lan_tx_frames(void);
u64 rdp_net_tx_frames(void);
bool rdp_tx_free_list_ok(void);
bool rdp_wd_active(void);
void rdp_tx_release(void);
/* Wi-Fi through the Runner: only with the interface of brcmfmac to it in the kernel (Kbuild sets RDP_WIFI) */
#ifdef RDP_WIFI
int rdp_dhd_start(unsigned int radio);
bool rdp_dhd_ready(unsigned int radio);
void rdp_dhd_quiesce(void);
void rdp_dhd_release(void);
void rdp_dhd_resume(void);
void rdp_dhd_hold(bool hold);
bool rdp_dhd_stalled(unsigned int ticks);
void rdp_dhd_auto(void);
void rdp_dhd_exit(void);
void rdp_dhd_show(struct seq_file *s);
#else
static inline int rdp_dhd_start(unsigned int radio) { return -EOPNOTSUPP; }
static inline bool rdp_dhd_ready(unsigned int radio) { return false; }
static inline void rdp_dhd_quiesce(void) {}
static inline void rdp_dhd_release(void) {}
static inline void rdp_dhd_resume(void) {}
static inline void rdp_dhd_hold(bool hold) {}
static inline bool rdp_dhd_stalled(unsigned int ticks) { return false; }
static inline void rdp_dhd_auto(void) {}
static inline void rdp_dhd_exit(void) {}
static inline void rdp_dhd_show(struct seq_file *s) { seq_puts(s, "wifi_supported=0\n"); }
#endif
void rdp_flow_wifi_ring_closing(unsigned int radio, u16 ring_id);
void rdp_flow_wifi_radio_off(unsigned int radio);
extern bool rdp_emac0_up;
int rdp_core_ping(unsigned int core, u32 *us);
int rdp_rx_restart(struct device *dev);
void rdp_rx_quiesce(void);
void rdp_tx_quiesce(void);
void rdp_tx_qos_show(struct seq_file *s);
void rdp_net_quiesce(void);
void rdp_net_resume(void);

/* rdp_glue.c: what the GPL code calls without a declaration of its own in scope */
/* as bdmf_interface.h of BDMF declares it */
void bdmf_trace(const char *format, ...) __printf(1, 2);
int BcmMemReserveGetByName(char *name, void **addr, uint32_t *size);
void rdd_dhd_mode_enable_init(void);

#endif /* _RDP_DRV_H_ */
