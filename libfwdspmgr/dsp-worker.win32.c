// SPDX-License-Identifier: GPL-2.0-only
/* Windows modem/DSP worker transport using inherited UCRT binary pipes. */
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



rr_dsp_worker_ports_t rr_dsp_worker_packet_modem_ports(uint32_t actual_rate) {
   rr_dsp_worker_ports_t ports=rr_dsp_worker_modem_ports();
   ports.application=RR_DSP_PORT_PACKETS;
   ports.radio_pcm.sample_rate=actual_rate;
   return ports;
}

/* Each worker uses the same CRT fd layout as Unix: stdin=0,
 * stdout=1, control=3, RX PCM=4 and TX PCM=5. The parent owns
 * directional binary pipes. The shared subprocess launcher copies
 * the UCRT fd table into STARTUPINFOEXW and allowlists its handles. */
#include <io.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <limits.h>
#include <windows.h>
#include <librustyaxe/subproc.h>

void rr_dsp_worker_init(rr_dsp_worker_t *worker) {
   if (worker) {
      memset(worker, 0, sizeof(*worker));
      worker->pid = -1;
      worker->serial_fd = worker->serial_write_fd = -1;
      worker->serial_peek_fd = worker->rx_peek_fd = -1;
      worker->control_fd = worker->rx_pcm_fd = worker->tx_pcm_fd = -1;
      worker->process = (subproc_t)SUBPROC_INIT;
   }
}

static void close_fd(int *fd) {
   if (*fd >= 0) {
      _close(*fd);
      *fd = -1;
   }
}

bool rr_dsp_worker_spawn_ports(rr_dsp_worker_t *worker, const char *command,
                               const rr_dsp_worker_ports_t *ports) {
   if (!worker || worker->pid > 0 || !command || !*command || !rr_dsp_worker_ports_valid(ports)) return false;
   gchar **argv = NULL;
   gint argc = 0;
   GError *error = NULL;
   if (!g_shell_parse_argv(command, &argc, &argv, &error) || argc == 0) {
      g_clear_error(&error);
      g_strfreev(argv);
      return false;
   }
   int stdin_pipe[2] = {-1,-1}, stdout_pipe[2] = {-1,-1};
   int control_pipe[2] = {-1,-1}, rx_pipe[2] = {-1,-1}, tx_pipe[2] = {-1,-1};
   int null_fd = -1;
   rr_dsp_worker_init(worker);
   if (_pipe(stdin_pipe, 65536, _O_BINARY | _O_NOINHERIT) ||
       _pipe(stdout_pipe, 65536, _O_BINARY | _O_NOINHERIT) ||
       _pipe(control_pipe, 65536, _O_BINARY | _O_NOINHERIT) ||
       _pipe(rx_pipe, 65536, _O_BINARY | _O_NOINHERIT) ||
       _pipe(tx_pipe, 65536, _O_BINARY | _O_NOINHERIT)) goto fail;
   null_fd = _open("NUL", _O_WRONLY | _O_BINARY);
   if (null_fd < 0) goto fail;
   const subproc_fd_t mapping[] = {
      {stdin_pipe[0], 0}, {stdout_pipe[1], 1}, {null_fd, 2},
      {control_pipe[1], 3}, {rx_pipe[0], 4}, {tx_pipe[1], 5}
   };
   if (!subproc_spawn_fds(&worker->process, argv[0], (const char *const *)argv,
                          mapping, G_N_ELEMENTS(mapping), NULL, 0)) goto fail;
   worker->pid = worker->process.pid;
   worker->serial_write_fd = stdin_pipe[1]; stdin_pipe[1] = -1;
   worker->serial_fd = stdout_pipe[0]; stdout_pipe[0] = -1;
   worker->control_fd = control_pipe[0]; control_pipe[0] = -1;
   worker->rx_pcm_fd = rx_pipe[1]; rx_pipe[1] = -1;
   worker->tx_pcm_fd = tx_pipe[0]; tx_pipe[0] = -1;
   worker->serial_peek_fd = stdin_pipe[0]; stdin_pipe[0] = -1;
   worker->rx_peek_fd = rx_pipe[0]; rx_pipe[0] = -1;
   worker->ports = *ports;
   close_fd(&stdout_pipe[1]);
   close_fd(&control_pipe[1]); close_fd(&tx_pipe[1]);
   close_fd(&null_fd);
   g_strfreev(argv);
   return true;
fail:
   close_fd(&stdin_pipe[0]); close_fd(&stdin_pipe[1]);
   close_fd(&stdout_pipe[0]); close_fd(&stdout_pipe[1]);
   close_fd(&control_pipe[0]); close_fd(&control_pipe[1]);
   close_fd(&rx_pipe[0]); close_fd(&rx_pipe[1]);
   close_fd(&tx_pipe[0]); close_fd(&tx_pipe[1]);
   close_fd(&null_fd);
   subproc_stop(&worker->process, 0);
   rr_dsp_worker_init(worker);
   g_strfreev(argv);
   return false;
}
ssize_t rr_dsp_worker_write_nowait(const rr_dsp_worker_t *worker, int fd,
                                   const void *data, size_t bytes) {
   if (!worker || !data || !bytes || bytes > INT_MAX) {
      errno = EINVAL;
      return -1;
   }
   int peer = fd == worker->rx_pcm_fd ? worker->rx_peek_fd :
              fd == worker->serial_write_fd ? worker->serial_peek_fd : -1;
   if (peer < 0) {
      errno = EBADF;
      return -1;
   }
   intptr_t native = _get_osfhandle(peer);
   if (native == -1 || native == -2) {
      errno = EBADF;
      return -1;
   }
   DWORD unread = 0;
   if (!PeekNamedPipe((HANDLE)native, NULL, 0, NULL, &unread, NULL)) {
      errno = EPIPE;
      return -1;
   }
   /* Pipes are created with 64 KiB capacity; an 8 KiB soft limit
    * leaves plenty of headroom so _write cannot stall the core tick
    * when the worker stops consuming PCM. */
   if (bytes > 8192 || unread > 8192 - bytes) {
      errno = EAGAIN;
      return -1;
   }
   return _write(fd, data, (unsigned)bytes);
}

bool rr_dsp_worker_spawn(rr_dsp_worker_t *worker, const char *command) {
   rr_dsp_worker_ports_t ports = rr_dsp_worker_modem_ports();
   return rr_dsp_worker_spawn_ports(worker, command, &ports);
}
void rr_dsp_worker_stop(rr_dsp_worker_t *worker) {
   if (!worker) return;
   /* Close the producer first so a worker blocked on fd4 gets EOF. */
   close_fd(&worker->rx_pcm_fd);
   close_fd(&worker->rx_peek_fd);
   close_fd(&worker->serial_write_fd);
   close_fd(&worker->serial_peek_fd);
   close_fd(&worker->serial_fd);
   close_fd(&worker->control_fd);
   close_fd(&worker->tx_pcm_fd);
   subproc_stop(&worker->process, 0);
   rr_dsp_worker_init(worker);
}
#endif
