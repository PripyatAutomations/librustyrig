// SPDX-License-Identifier: GPL-2.0-only
/* Windows modem/DSP worker transport. The fwdsp audio codec/PCM worker
 * uses the fully mapped CreateProcessW transport in fwdsp-mgr.c. These
 * additional decoder workers require a full-duplex serial IPC channel,
 * not a pair of unidirectional CRT pipes. Keep them unavailable until
 * that transport can preserve modem control, PTT, and audio framing. */
#ifdef _WIN32
#include <libfwdspmgr/dsp-worker.h>
#include <glib.h>
#include <stddef.h>

static bool valid_pcm(rr_dsp_audio_format_t pcm) {
   return (pcm.format == RR_DSP_PCM_S16LE || pcm.format == RR_DSP_PCM_F32LE) &&
          pcm.sample_rate >= 8000 && pcm.sample_rate <= 192000 &&
          pcm.channels >= 1 && pcm.channels <= 2;
}

bool rr_dsp_worker_ports_valid(const rr_dsp_worker_ports_t *ports) {
   return ports && ports->application >= RR_DSP_PORT_BYTES &&
          ports->application <= RR_DSP_PORT_PCM &&
          ports->radio == RR_DSP_PORT_PCM && valid_pcm(ports->radio_pcm) &&
          (ports->application != RR_DSP_PORT_PCM || valid_pcm(ports->application_pcm));
}

rr_dsp_worker_ports_t rr_dsp_worker_modem_ports(void) {
   return (rr_dsp_worker_ports_t){
      .application = RR_DSP_PORT_BYTES, .radio = RR_DSP_PORT_PCM,
      .radio_pcm = {.format = RR_DSP_PCM_S16LE, .sample_rate = 16000, .channels = 1}
   };
}

void rr_dsp_worker_init(rr_dsp_worker_t *worker) {
   if (worker) {
      *worker = (rr_dsp_worker_t){
         .pid = -1, .serial_fd = -1, .control_fd = -1,
         .rx_pcm_fd = -1, .tx_pcm_fd = -1
      };
   }
}

bool rr_dsp_worker_spawn_ports(rr_dsp_worker_t *worker, const char *command,
                               const rr_dsp_worker_ports_t *ports) {
   (void)worker;
   (void)command;
   (void)ports;
   g_warning("Windows modem worker requires a native full-duplex IPC backend (not available yet)");
   return false;
}

bool rr_dsp_worker_spawn(rr_dsp_worker_t *worker, const char *command) {
   rr_dsp_worker_ports_t ports = rr_dsp_worker_modem_ports();
   return rr_dsp_worker_spawn_ports(worker, command, &ports);
}

void rr_dsp_worker_stop(rr_dsp_worker_t *worker) {
   rr_dsp_worker_init(worker);
}
#endif
