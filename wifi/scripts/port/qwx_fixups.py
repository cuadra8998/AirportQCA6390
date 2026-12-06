#!/usr/bin/env python3
"""The C++ fixes cxx_casts.py cannot make in qwx.c, run after it.
Usage (from wifi/): scripts/port/qwx_fixups.py qwx/qwx.c
"""
import re, sys
fn = sys.argv[1]
t = open(fn).read()
n = 0
def sub(pat, rep, flags=0):
    global t, n
    t, k = re.subn(pat, rep, t, flags=flags); n += k
    return k

# cxx_casts turns `p += x` on a void * into an lvalue cast: write it out.
sub(r"\(\(uint8_t \*\)([A-Za-z_][\w\[\].>-]*)\) \+= ([^;]+);", r"\1 = (uint8_t *)\1 + \2;")
# void * arithmetic inside memcpy/strnlen arguments of the QMI codec.
sub(r"\b(memcpy\((?:[^,]+, )?)(input|output) \+ ", r"\1((uint8_t *)\2) + ")
sub(r"strnlen\(input, input_len\)", "strnlen((const char *)input, input_len)")
# (void *)((uint8_t *)x) + N parses as void * arithmetic: cast the sum instead.
sub(r"\(void \*\)\(\(uint8_t \*\)(sbuf\[\w+\]\.vaddr)\) \+(\s*)(HAL_WBM_IDLE_SCATTER_BUF_SIZE)",
    r"(struct ath11k_buffer_addr *)(((uint8_t *)\1) +\2\3)")
sub(r"\bptr - begin\b", "(const uint8_t *)ptr - (const uint8_t *)begin")
sub(r"mtod\(\(uint8_t \*\)\(m, void \*\)\)", "mtod(m, uint8_t *)")
sub(r"mtod\(m, void \*\) \+ ", "mtod(m, uint8_t *) + ")
sub(r"status_desc = \(\(uint8_t \*\)desc\) \+ HTT_TX_WBM_COMP_STATUS_OFFSET;",
    "status_desc = (struct htt_tx_wbm_completion *)(((uint8_t *)desc) + HTT_TX_WBM_COMP_STATUS_OFFSET);")
sub(r"return sc->hw_params\.hw_ops->rx_desc_get_encrypt_type\(desc\);",
    "return (enum hal_encrypt_type)sc->hw_params.hw_ops->rx_desc_get_encrypt_type(desc);")
# integer -> enum arguments
sub(r"qwx_bd_ie_type_str\(ie_id\)", "qwx_bd_ie_type_str((enum ath11k_bd_ie_type)ie_id)")
sub(r"qwx_qmi_wlanfw_mode_send\(sc, ATH11K_FIRMWARE_MODE_OFF\)",
    "qwx_qmi_wlanfw_mode_send(sc, (enum ath11k_firmware_mode)ATH11K_FIRMWARE_MODE_OFF)")
sub(r"qwx_wmi_service_bitmap_copy\(wmi_handle, ptr\)", "qwx_wmi_service_bitmap_copy(wmi_handle, (const uint32_t *)ptr)")
sub(r"qwx_wmi_cc_setting_code_to_reg\((\s*)chan_list_event_hdr->status_code\)",
    r"qwx_wmi_cc_setting_code_to_reg(\1(enum wmi_reg_cc_setting_code)chan_list_event_hdr->status_code)")
sub(r"qwx_pull_chan_info_ev\(sc, mtod\(m, void \*\)", "qwx_pull_chan_info_ev(sc, mtod(m, uint8_t *)")
sub(r"qwx_htc_service_name\(service_id\)", "qwx_htc_service_name((enum ath11k_htc_svc_id)service_id)")
sub(r"qwx_hal_srng_update_shadow_config\(sc, ring_type,", "qwx_hal_srng_update_shadow_config(sc, (enum hal_ring_type)ring_type,")
sub(r"(qwx_htc_process_trailer\(htc, trailer,\s*trailer_len, )eid\)", r"\1(enum ath11k_htc_ep_id)eid)")
sub(r"(qwx_ce_completed_recv_next\(pipe, &transfer_context,\s*)&nbytes\)", r"\1(int *)&nbytes)")
sub(r"(qwx_dp_rx_link_desc_return\(sc, )desc,", r"\1(uint32_t *)desc,")
sub(r"(qwx_hal_rx_msdu_link_info_get\(link_desc_va, )&num_msdus,", r"\1(uint32_t *)&num_msdus,")
sub(r"host_mem_chunks = \(\(uint8_t \*\)ptr\) \+ TLV_HDR_SIZE;",
    "host_mem_chunks = (struct wlan_host_mem_chunk *)(((uint8_t *)ptr) + TLV_HDR_SIZE);")
sub(r"mtod\(m, uint8_t \*\) \+ 2, mtod\(m, void \*\),(\s*)\(void \*\)qos_ctl - mtod\(m, void \*\)\)",
    r"mtod(m, uint8_t *) + 2, mtod(m, void *),\1(uint8_t *)qos_ctl - mtod(m, uint8_t *))")
# if_qwx_pci.c
sub(r"QWX_DMA_KVA\(\(uint8_t \*\)\((\w+->dmamem)\)\) \+ offset", r"(uint8_t *)QWX_DMA_KVA(\1) + offset")
sub(r'(qwx_pcic_get_user_msi_vector\(sc, "CE", )&msi_data_count,', r"\1(int *)&msi_data_count,")
open(fn, "w").write(t)
print(f"{fn}: {n} fixups")
