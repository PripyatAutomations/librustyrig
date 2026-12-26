/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RUSTYRIG_TCI_ROLE_H
#define RUSTYRIG_TCI_ROLE_H
#include <stdbool.h>
/* Roles are independent: a process or virtual rig may listen, connect,
 * or do both at the same time. Never infer transmit authority from role. */
typedef enum {
   RR_TCI_ROLE_DISABLED=0u,
   RR_TCI_ROLE_CONNECT=1u,
   RR_TCI_ROLE_LISTEN=2u,
   RR_TCI_ROLE_BOTH=3u
} rr_tci_role_t;
static inline bool rr_tci_role_valid(unsigned role) {
   return role<=RR_TCI_ROLE_BOTH;
}
static inline bool rr_tci_role_connect(unsigned role) {
   return rr_tci_role_valid(role) && (role&RR_TCI_ROLE_CONNECT)!=0;
}
static inline bool rr_tci_role_listen(unsigned role) {
   return rr_tci_role_valid(role) && (role&RR_TCI_ROLE_LISTEN)!=0;
}
#endif
