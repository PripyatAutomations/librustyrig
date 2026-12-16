// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/addon.h>
bool rr_addon_init_v1(const rr_addon_host_v1_t *host) {
   if(!host || host->abi_major != RR_ADDON_ABI_MAJOR ||
      host->struct_size < sizeof(*host) || !host->register_type) return false;
   const rr_block_descriptor_t type={
      .plugin_id="org.example:test/processor",.label="Test processor",
      .category=RR_BLOCK_DSP,.description="Add-on ABI fixture"
   };
   return host->register_type(host->context,&type);
}
