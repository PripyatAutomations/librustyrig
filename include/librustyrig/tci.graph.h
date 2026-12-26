/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_TCI_GRAPH_H
#define LIBRUSTYRIG_TCI_GRAPH_H
#include <librustyrig/audio.graph.h>
/* Stable transport pin IDs for both rrclient and rrserver; connections
 * carry no independent PTT authority. Listeners bind to a VRig identity. */
enum { RR_TCI_L=1u, RR_TCI_R=2u, RR_TCI_PTT=3u };
enum { RR_TCI_IQ=1u, RR_TCI_WF_IN=1u, RR_TCI_WF_OUT=2u };
/* Adds dormant/connected block descriptors, not executable DSP wiring.
 * identity must be a persistent graph-safe rig or VRig identifier.
 * Actual formats/rates and worker state come from the runtime. */
bool rr_tci_graph_add_blocks(rr_audio_graph_t *graph, const char *identity,
                             bool connected, bool tx_enabled,
                             unsigned pcm_rate_hz, unsigned iq_rate_hz);
#endif
