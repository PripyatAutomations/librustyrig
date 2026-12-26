/* SPDX-License-Identifier: GPL-2.0-only */
#include <librustyrig/tci.role.h>
#include <assert.h>
int main(void) {
   assert(rr_tci_role_valid(RR_TCI_ROLE_DISABLED));
   assert(rr_tci_role_valid(RR_TCI_ROLE_BOTH));
   assert(!rr_tci_role_valid(4u));
   assert(!rr_tci_role_connect(RR_TCI_ROLE_LISTEN));
   assert(!rr_tci_role_listen(RR_TCI_ROLE_CONNECT));
   assert(rr_tci_role_connect(RR_TCI_ROLE_BOTH));
   assert(rr_tci_role_listen(RR_TCI_ROLE_BOTH));
   return 0;
}
