/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef LIBRUSTYRIG_TCI_SPECTRUM_H
#define LIBRUSTYRIG_TCI_SPECTRUM_H
#include <librustyrig/iq.h>
#include <librrprotocol/bridge.spectrum.row.h>
/* One explicit graph IQ->Waterfall processing frame. Native CF32 I/Q is
 * transformed with a Hann-windowed 1024-point FFT into RustyRig's existing
 * RF spectrum event. No resampling, retuning, CAT or implicit subscription.
 * Power is mapped from -120..0 dBFS to the standard 0..255 bins. */
bool rr_tci_spectrum_from_iq(const rr_iq_buffer_t *iq,
                             uint32_t sequence,rr_bridge_spectrum_row *row);
#endif
