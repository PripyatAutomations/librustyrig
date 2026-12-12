//
// libfwdspmgr/fwdsp-ctl.c: Support for sending messages to fwdsp to control it
//
//    This is part of rustyrig-fw.
// https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
#include <stddef.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#ifndef _WIN32
#include <sys/wait.h>
#include <sys/socket.h>
#include <libfwdspmgr/socket.compat.h>
#endif
#include <librustyaxe/core.h>
#include <librrprotocol/rrprotocol.h>
#include <libfwdspmgr/fwdsp-mgr.h>
#include <libfwdspmgr/fwdsp-ctl.h>

/* Control channel is AF_UNIX on POSIX and a binary UCRT pipe on Windows.
 * A quality hint is best-effort; never block the event loop waiting to
 * enqueue one on a Windows pipe without overlapped-write support. */
static ssize_t fwdsp_control_send(int fd, const void *data, size_t bytes, bool no_wait) {
#ifdef _WIN32
   if (no_wait) {
      errno = EAGAIN;
      return -1;
   }
   return write(fd, data, bytes);
#else
   return send(fd, data, bytes, MSG_NOSIGNAL | (no_wait ? MSG_DONTWAIT : 0));
#endif
}

bool fwdsp_cmd_setvol(const char codec_id[5], bool is_tx, int percent) {
   struct fwdsp_subproc *sp = fwdsp_find_instance(codec_id, is_tx);
   struct fwdsp_control_msg msg = {.magic = FWDSP_CTRL_MAGIC,
                                   .type = FWDSP_CTRL_SET_VOLUME,
                                   .value = (uint8_t)(percent < 0     ? 0
                                                      : percent > 100 ? 100
                                                                      : percent)};

   if (!sp || sp->fw_control <= 0) {
      return true;
   }

   return fwdsp_control_send(sp->fw_control, &msg, sizeof(msg), false) == (ssize_t)sizeof(msg) ? false : true;
}

bool fwdsp_cmd_shutdown(const char codec_id[5], bool is_tx, int unused1) {
   struct fwdsp_subproc *sp = fwdsp_find_instance(codec_id, is_tx);
   struct fwdsp_control_msg msg = {.magic = FWDSP_CTRL_MAGIC, .type = FWDSP_CTRL_SHUTDOWN, .value = (uint8_t)1};

   if (!sp || sp->fw_control <= 0) {
      return true;
   }

   return fwdsp_control_send(sp->fw_control, &msg, sizeof(msg), false) == (ssize_t)sizeof(msg) ? false : true;
}

static bool fwdsp_cmd_record(const char codec_id[5], bool is_tx, const char *channel_uuid, bool start) {
   struct fwdsp_subproc *sp = NULL;

   if (channel_uuid && *channel_uuid) {
      sp = fwdsp_find_channel_instance(codec_id, is_tx, channel_uuid);
   } else {
      sp = fwdsp_find_instance(codec_id, is_tx);
   }

   struct fwdsp_control_msg msg = {.magic = FWDSP_CTRL_MAGIC, .type = start ? FWDSP_CTRL_START_RECORD : FWDSP_CTRL_STOP_RECORD, .value = start ? 1 : 0};

   if (!sp || sp->fw_control <= 0) {
      return true;
   }

   if (start && sp->recording_active) {
      return false;
   }

   bool failed = fwdsp_control_send(sp->fw_control, &msg, sizeof(msg), false) != (ssize_t)sizeof(msg);

   if (!failed) {
      sp->recording_active = start;
   }

   return failed;
}

bool fwdsp_cmd_start_record_channel(const char codec_id[5], bool is_tx, const char *channel_uuid) {
   return fwdsp_cmd_record(codec_id, is_tx, channel_uuid, true);
}

bool fwdsp_cmd_start_record_named(const char codec_id[5], bool is_tx, const char *channel_uuid, const char *username, bool record_tx) {
   return fwdsp_cmd_start_record_named_id(codec_id, is_tx, channel_uuid, username, record_tx, NULL);
}

bool fwdsp_cmd_start_record_named_id(const char codec_id[5], bool is_tx, const char *channel_uuid, const char *username, bool record_tx,
                                     const char *recording_id) {
   return fwdsp_cmd_start_record_named_file(codec_id, is_tx, channel_uuid, username, record_tx, recording_id, NULL);
}

bool fwdsp_cmd_start_record_named_file(const char codec_id[5], bool is_tx, const char *channel_uuid, const char *username, bool record_tx,
                                       const char *recording_id, const char *record_file) {
   struct fwdsp_subproc *sp = channel_uuid && *channel_uuid ? fwdsp_find_channel_instance(codec_id, is_tx, channel_uuid) : fwdsp_find_instance(codec_id, is_tx);
   struct fwdsp_control_msg msg = {.magic = FWDSP_CTRL_MAGIC, .type = FWDSP_CTRL_START_RECORD, .value = 1, .record_direction = record_tx ? 2 : 1};

   if (!sp || sp->fw_control <= 0 || !username || !*username || strlen(username) >= sizeof(msg.record_user) ||
       (recording_id && strlen(recording_id) >= sizeof(msg.record_id)) || (record_file && strlen(record_file) >= sizeof(msg.record_file))) {
      return true;
   }

   if (sp->recording_active) {
      return false;
   }
   snprintf(msg.record_user, sizeof(msg.record_user), "%s", username);

   if (recording_id) {
      snprintf(msg.record_id, sizeof(msg.record_id), "%s", recording_id);
   }

   if (record_file) {
      snprintf(msg.record_file, sizeof(msg.record_file), "%s", record_file);
   }
   bool failed = fwdsp_control_send(sp->fw_control, &msg, sizeof(msg), false) != (ssize_t)sizeof(msg);

   if (!failed) {
      sp->recording_active = true;
   }

   return failed;
}

bool fwdsp_cmd_stop_record_channel(const char codec_id[5], bool is_tx, const char *channel_uuid) {
   return fwdsp_cmd_record(codec_id, is_tx, channel_uuid, false);
}

bool fwdsp_cmd_start_record(const char codec_id[5], bool is_tx, int unused1) {
   (void)unused1;

   return fwdsp_cmd_start_record_channel(codec_id, is_tx, NULL);
}

bool fwdsp_cmd_stop_record(const char codec_id[5], bool is_tx, int unused1) {
   (void)unused1;

   return fwdsp_cmd_stop_record_channel(codec_id, is_tx, NULL);
}

// A hint must not block the network event loop if the child is busy.
bool fwdsp_set_quality_hint(struct fwdsp_subproc *sp, unsigned percent) {
   if (!sp || sp->fw_control < 0 || percent < 25 || percent > 100) {
      return true;
   }

   if (sp->quality_hint == percent) {
      return false;
   }
   struct fwdsp_control_msg message = {.magic = FWDSP_CTRL_MAGIC, .type = FWDSP_CTRL_SET_QUALITY, .value = (uint8_t)percent};

   if (fwdsp_control_send(sp->fw_control, &message, sizeof(message), true) != (ssize_t)sizeof(message)) {
      return true;
   }
   sp->quality_hint = percent;

   return false;
}
