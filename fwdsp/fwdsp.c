// fwdsp-main.c: firmware DSP bridge Shared fwdsp worker, built by librustyrig.
//    https://github.com/pripyatautomations/rustyrig-fw
//
// SPDX-License-Identifier: GPL-2.0-only
//
//
// Here we handle moving audio between gstreamer and the firmwre.
// You will typically have two instances running of fwdsp.bin
// One with the -t argument and another without, for TX and RX, respectively
//
// XXX: We need to try our best to stay running after errors
// XXX: - Auto-reconnect, with increasing backoff
//
// BUGS: A gstreamer wizard could certainly make this a lot better.. Feel free
// to jump in! ;)
//
// src/rrserver/fwdsp-mgr.c handles spawning and stopping (en|de)coders as
// needed
//
#include <stdint.h>
#include <inttypes.h>
#include <limits.h>
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#ifndef _WIN32
#include <poll.h>
#else
#include <windows.h>
#include <io.h>
/* Win32 CRT pipe fds are not Winsock sockets. */
struct pollfd {
   int fd;
   short events, revents;
};
#define POLLIN  0x0001
#define POLLOUT 0x0004
#define POLLERR 0x0008
#define POLLHUP 0x0010
#define POLLNVAL 0x0020
static int rr_fwdsp_win_poll(struct pollfd *fds, size_t count, int timeout_ms) {
   DWORD start = GetTickCount();
   for (;;) {
      int ready = 0;
      for (size_t i = 0; i < count; i++) {
         fds[i].revents = 0;
         if (fds[i].fd < 0) {
            continue;
         }
         intptr_t native = _get_osfhandle(fds[i].fd);
         if (native == -1) {
            fds[i].revents = POLLNVAL;
         } else {
            if (fds[i].events & POLLIN) {
               DWORD available = 0;
               if (!PeekNamedPipe((HANDLE)native, NULL, 0, NULL, &available, NULL)) {
                  DWORD error = GetLastError();
                  fds[i].revents |= error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED
                                         ? POLLHUP : POLLERR;
               } else if (available) {
                  fds[i].revents |= POLLIN;
               }
            }
            /* Only best-effort stderr diagnostics ask for POLLOUT here.
             * Actual audio writes remain under the manager's bounded
             * backlog/restart controls. */
            if (fds[i].events & POLLOUT) {
               fds[i].revents |= POLLOUT;
            }
         }
         ready += fds[i].revents != 0;
      }
      if (ready || timeout_ms == 0 ||
          (timeout_ms > 0 && (DWORD)(GetTickCount() - start) >= (DWORD)timeout_ms)) {
         return ready;
      }
      Sleep(2);
   }
}
#endif
#include <signal.h>
#ifdef _WIN32
#define rr_fwdsp_poll rr_fwdsp_win_poll
#else
#define rr_fwdsp_poll poll
#endif
#include <stdbool.h>
#include <math.h>
#include <sys/stat.h>
#include <pthread.h>
#if !defined(__FWDSP)
#define __FWDSP
#endif
#include <librustyaxe/core.h>
#include <librustyaxe/json.h>
#include <librustyaxe/util.file.h>
#include <libfwdspmgr/fwdsp-mgr.h>
#include <fwdsp/fwdsp-shared.h>
#include <fwdsp/quality.h>
#include <libfwdspmgr/pcm-backlog.h>
#include <librrprotocol/cfg.fwdsp.h>

extern const char **configs;
extern const int num_configs;
extern defconfig_t defcfg[];
extern bool log_stdout;

extern const char *config_file; /* Owned by librustyaxe/config.c. */
const char *config_codec = "pc16";
static int control_fd = -1;
const char *logfile = NULL;
bool codec_tx_mode = false;
bool config_video = false;
static bool pcm_hub_mode = false; // is this audio or video stream?
enum pcm_processor_mode {
   PCM_PROCESSOR_MODE_AUTO = 0,
   PCM_PROCESSOR_MODE_BIDIRECTIONAL,
   PCM_PROCESSOR_MODE_CAPTURE,
   PCM_PROCESSOR_MODE_PLAYBACK,
   PCM_PROCESSOR_MODE_RESAMPLE,
   PCM_PROCESSOR_MODE_NATIVE
};

static bool processor_mode = false;
static enum pcm_processor_mode processor_io_mode = PCM_PROCESSOR_MODE_AUTO;
static unsigned processor_device_rate_hz; /* -R, restricted to capture/playback */
static char processor_name[64];           // qualified pipeline name: proc.*, src.*, sink.*, or
                                          // recode.*
bool dying = false;
bool restarting = false;
bool empty_config = true;
static GstElement *pipeline = NULL;
static fwdsp_proc_stats_t metrics;
static gint64 metrics_reported_us;
/* A single small, best-effort line on stderr keeps stats out of framed media stdout and the realtime processing path. No allocation or blocking. */
static void metrics_publish(void) {
   gint64 now_us = g_get_monotonic_time();

   if (metrics_reported_us && now_us - metrics_reported_us < G_USEC_PER_SEC) {
      return;
   }
   metrics_reported_us = now_us;
   char line[256];
   int length =
      snprintf(line, sizeof(line),
               "RRSTAT1 in_bytes=%" PRIu64 " out_bytes=%" PRIu64 " in_frames=%" PRIu64 " out_frames=%" PRIu64 " warnings=%" PRIu64 " errors=%" PRIu64 "\n",
               metrics.input_bytes, metrics.output_bytes, metrics.input_frames, metrics.output_frames, metrics.warnings, metrics.errors);

   if (length <= 0 || (size_t)length >= sizeof(line)) {
      return;
   }
   struct pollfd fd = {.fd = STDERR_FILENO, .events = POLLOUT};

   if (rr_fwdsp_poll(&fd, 1, 0) > 0 && (fd.revents & POLLOUT)) {
      /* Metrics are best-effort; one nonblocking attempt is enough. */
      const ssize_t written = write(STDERR_FILENO, line, (size_t)length);
      if (written < 0) return; /* Diagnostic output must never stop PCM. */
   }
}

time_t now = -1; // time() called once a second in main loop to
                 // update

// Use the same section callbacks as rrclient/rrserver.  The child receives
// the parent application's config file with -f, so there is one source of
// truth for [fwdsp] settings and [pipelines].
extern bool config_fwdsp_section_cb(const char *path, int line, const char *section, const char *buf);
extern bool config_pipeline_section_cb(const char *path, int line, const char *section, const char *buf);

#define FWDSP_RECORD_RING_SIZE_DEFAULT (512U * 1024U)
#define FWDSP_RECORD_RING_SIZE_MIN 4096U

struct fwdsp_recorder {
   pthread_t thread;
   pthread_mutex_t lock;
   pthread_cond_t cond;
   uint8_t *ring;
   size_t ring_size;
   size_t read_pos;
   size_t write_pos;
   size_t used;
   bool running;
   bool stopping;
   bool thread_started;
   bool overflow_logged;
   unsigned sample_rate;
   unsigned channels;
   unsigned bits_per_sample;
   char filename[PATH_MAX];
};

static struct fwdsp_recorder recorder = {0};

static bool record_requested = false;
static char record_user[FWDSP_RECORD_USER_LEN] = "unknown";
static char record_id[FWDSP_RECORD_ID_LEN];
static char record_file[FWDSP_RECORD_FILE_LEN];
static bool record_tx = false;
static bool record_file_explicit = false;
static char *recording_dir = NULL;
static char recording_codec[8] = "ogg";
static char recording_default_codec[8] = "ogg";
static bool recording_encoded = false;

static bool codec_is_modem(const char *codec) {
   if (!codec) {
      return false;
   }

   // *T IDs are synthetic test-tone codecs. Data/modem codecs use an
   // explicit .drx/.dtx marker (or the compact drx/dtx form) instead.
   return strstr(codec, ".drx") || strstr(codec, ".dtx") || strstr(codec, "drx") || strstr(codec, "dtx");
}

static bool recording_codec_valid(const char *codec) {
   return codec && (strcasecmp(codec, "flac") == 0 || strcasecmp(codec, "ogg") == 0);
}

// The server chooses the recording file at key-down from the radio mode.
// Honor its format without changing the network codec or the next recording.
static const char *recording_file_codec(const char *file) {
   const char *extension = file && *file ? strrchr(file, '.') : NULL;

   if (codec_is_modem(config_codec)) {
      return "flac";
   }

   if (extension && !strcasecmp(extension, ".flac")) {
      return "flac";
   }

   if (extension && !strcasecmp(extension, ".ogg")) {
      return "ogg";
   }

   return recording_default_codec;
}

static void recording_select_codec(const char *codec, bool stream_copy) {
   snprintf(recording_codec, sizeof(recording_codec), "%s", codec);
   recording_encoded = stream_copy && !codec_is_modem(config_codec) &&
                       ((!strcmp(codec, "ogg") && !strncmp(config_codec, "ogg", 3)) || (!strcmp(codec, "flac") && !strcasecmp(config_codec, "flac")));
}

static void recorder_reset_ring(struct fwdsp_recorder *rec) {
   rec->read_pos = 0;
   rec->write_pos = 0;
   rec->used = 0;
   rec->overflow_logged = false;
}

// Reserve the name atomically: concurrent channels and quick restarts must
// never truncate an existing recording. The suffix is only a collision ID.
static FILE *recorder_open_file(struct fwdsp_recorder *rec) {
   char base[PATH_MAX];
   snprintf(base, sizeof(base), "%s", rec->filename);

   for (unsigned suffix = 0; suffix < 1000000; suffix++) {
      const char *extension = strcmp(recording_codec, "ogg") == 0 ? "ogg" : "flac";
      int len = record_file_explicit ? (suffix ? snprintf(rec->filename, sizeof(rec->filename), "%s.%u", base, suffix)
                                               : snprintf(rec->filename, sizeof(rec->filename), "%s", base))
                                     : (suffix ? snprintf(rec->filename, sizeof(rec->filename), "%s.%u.%s", base, suffix, extension)
                                               : snprintf(rec->filename, sizeof(rec->filename), "%s.%s", base, extension));

      if (len < 0 || (size_t)len >= sizeof(rec->filename)) {
         errno = ENAMETOOLONG;

         return NULL;
      }
      int fd = open(rec->filename, O_CREAT | O_EXCL | O_RDWR, 0666);

      if (fd >= 0) {
         FILE *file = fdopen(fd, "w+b");

         if (!file) {
            int error = errno;
            close(fd);
            unlink(rec->filename);
            errno = error;
         }

         return file;
      }

      if (errno != EEXIST) {
         return NULL;
      }
   }

   errno = EEXIST;

   return NULL;
}

static void *recorder_thread_main(void *arg) {
   struct fwdsp_recorder *rec = arg;
   uint8_t chunk[8192];
   FILE *file = recorder_open_file(rec);

   if (!file) {
      Log(LOG_CRIT, "record", "Unable to create recording %s: %s", rec->filename, strerror(errno));

      return NULL;
   }
   // The file is opened above only to reserve a collision-free name. GStreamer
   // owns the actual output file and supplies either FLAC or Ogg/Vorbis.
   fclose(file);
   GError *parse_error = NULL;
   const char *encode = recording_encoded ? "identity" : (strcmp(recording_codec, "ogg") == 0 ? "audioconvert ! vorbisenc quality=0.3 ! oggmux" : "flacenc");
   char pipeline_desc[512];

   if (recording_encoded) {
      snprintf(pipeline_desc, sizeof(pipeline_desc), "appsrc name=record-src is-live=false format=bytes ! %s ! filesink name=record-file", encode);
   } else {
      snprintf(pipeline_desc, sizeof(pipeline_desc), "appsrc name=record-src is-live=false format=time ! %s ! filesink name=record-file", encode);
   }
   GstElement *record_pipeline = gst_parse_launch(pipeline_desc, &parse_error);

   if (!record_pipeline) {
      Log(LOG_CRIT, "record", "Unable to create %s recorder: %s", recording_codec, parse_error ? parse_error->message : "unknown error");

      if (parse_error) {
         g_error_free(parse_error);
      }
      unlink(rec->filename);

      return NULL;
   }
   GstElement *record_src = gst_bin_get_by_name(GST_BIN(record_pipeline), "record-src");
   GstElement *record_file = gst_bin_get_by_name(GST_BIN(record_pipeline), "record-file");
   GstCaps *record_caps = recording_encoded ? gst_caps_new_empty_simple(strcmp(recording_codec, "ogg") == 0 ? "application/ogg" : "audio/x-flac")
                                            : gst_caps_new_simple("audio/x-raw", "format", G_TYPE_STRING, "S16LE", "rate", G_TYPE_INT, (gint)rec->sample_rate,
                                                                  "channels", G_TYPE_INT, (gint)rec->channels, "layout", G_TYPE_STRING, "interleaved", NULL);
   gst_app_src_set_caps(GST_APP_SRC(record_src), record_caps);
   gst_caps_unref(record_caps);
   g_object_set(G_OBJECT(record_file), "location", rec->filename, NULL);
   gst_object_unref(record_file);

   if (gst_element_set_state(record_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
      Log(LOG_CRIT, "record", "Unable to start %s recorder %s", recording_codec, rec->filename);
      gst_object_unref(record_src);
      gst_object_unref(record_pipeline);
      unlink(rec->filename);

      return NULL;
   }

   Log(LOG_INFO, "record", "Recording to %s", rec->filename);
   uint64_t recorded_samples = 0;
   time_t recording_started = 0;

   for (;;) {
      size_t got = 0;

      pthread_mutex_lock(&rec->lock);
      while (rec->used == 0 && !rec->stopping) {
         pthread_cond_wait(&rec->cond, &rec->lock);
      }

      if (rec->used == 0 && rec->stopping) {
         pthread_mutex_unlock(&rec->lock);
         break;
      }

      size_t frame_bytes = (rec->bits_per_sample / 8U) * rec->channels;
      got = rec->used < sizeof(chunk) ? rec->used : sizeof(chunk);
      got -= got % frame_bytes;

      // If stopping with a partial sample left, discard only that impossible
      // tail rather than consuming aligned audio and losing bytes silently.
      if (got == 0) {
         if (rec->stopping) {
            rec->used = 0;
            pthread_mutex_unlock(&rec->lock);
            break;
         }
         pthread_mutex_unlock(&rec->lock);
         continue;
      }

      size_t first = rec->ring_size - rec->read_pos;

      if (first > got) {
         first = got;
      }
      memcpy(chunk, rec->ring + rec->read_pos, first);

      if (got > first) {
         memcpy(chunk + first, rec->ring, got - first);
      }
      rec->read_pos = (rec->read_pos + got) % rec->ring_size;
      rec->used -= got;
      pthread_mutex_unlock(&rec->lock);

      size_t frames = got / frame_bytes;
      GstBuffer *buffer = gst_buffer_new_allocate(NULL, got, NULL);

      if (!buffer) {
         Log(LOG_CRIT, "record", "Unable to allocate recording buffer");
         break;
      }
      gst_buffer_fill(buffer, 0, chunk, got);

      if (!recording_encoded) {
         GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(recorded_samples, GST_SECOND, rec->sample_rate);
         GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(frames, GST_SECOND, rec->sample_rate);
         recorded_samples += frames;
      }

      if (recording_started == 0) {
         recording_started = time(NULL);
      }

      if (gst_app_src_push_buffer(GST_APP_SRC(record_src), buffer) != GST_FLOW_OK) {
         Log(LOG_CRIT, "record", "%s encoder failed while writing %s", recording_codec, rec->filename);
         break;
      }
   }

   gst_app_src_end_of_stream(GST_APP_SRC(record_src));
   GstBus *record_bus = gst_element_get_bus(record_pipeline);
   GstMessage *record_done = gst_bus_timed_pop_filtered(record_bus, 5 * GST_SECOND, GST_MESSAGE_EOS | GST_MESSAGE_ERROR);

   if (record_done) {
      gst_message_unref(record_done);
   }
   gst_object_unref(record_bus);
   gst_element_set_state(record_pipeline, GST_STATE_NULL);
   gst_object_unref(record_src);
   gst_object_unref(record_pipeline);
   time_t recording_seconds = recording_started > 0 && time(NULL) >= recording_started ? time(NULL) - recording_started : 0;

   if (!recording_encoded && rec->sample_rate > 0) {
      recording_seconds = (time_t)(recorded_samples / rec->sample_rate);
   }
   Log(LOG_INFO, "record", "Closed recording %s after %ld seconds", rec->filename, (long)recording_seconds);

   return NULL;
}

static bool recorder_start(unsigned sample_rate, unsigned channels, unsigned bits_per_sample) {
   struct tm tm_now;
   char stamp[32];

   if (recorder.running) {
      return true;
   }

   if ((!recording_encoded && bits_per_sample != 16) || channels == 0 || sample_rate == 0) {
      Log(LOG_WARN, "record", "Unsupported raw recording format: %u Hz, %u ch, %u bit", sample_rate, channels, bits_per_sample);

      return false;
   }

   if (!recording_dir) {
      return false;
   }
   const char *record_dir = recording_dir;

   time_t record_now = time(NULL);
#ifdef _WIN32
   localtime_s(&tm_now, &record_now);
#else
   localtime_r(&record_now, &tm_now);
#endif
   strftime(stamp, sizeof(stamp), "%Y%m%d.%H%M%S", &tm_now);
   char safe_user[FWDSP_RECORD_USER_LEN];
   snprintf(safe_user, sizeof(safe_user), "%s", record_user);

   for (char *p = safe_user; *p; p++) {
      if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) {
         *p = '_';
      }
   }

   char safe_id[FWDSP_RECORD_ID_LEN];
   snprintf(safe_id, sizeof(safe_id), "%s", record_id);

   for (char *p = safe_id; *p; p++) {
      if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) {
         *p = '_';
      }
   }

   int name_len;

   if (record_file_explicit && record_file[0]) {
      name_len = snprintf(recorder.filename, sizeof(recorder.filename), "%s", record_file);
   } else {
      name_len = safe_id[0]
                    ? snprintf(recorder.filename, sizeof(recorder.filename), "%s/%s.%s.%s.%s", record_dir, stamp, safe_id, safe_user, record_tx ? "tx" : "rx")
                    : snprintf(recorder.filename, sizeof(recorder.filename), "%s/%s.%s.%s", record_dir, stamp, safe_user, record_tx ? "tx" : "rx");
   }

   if (name_len < 0 || (size_t)name_len >= sizeof(recorder.filename)) {
      Log(LOG_CRIT, "record", "Recording path is too long");

      return false;
   }

   size_t ring_size = (size_t)cfg_get_int("fwdsp:recording.buffer-size", FWDSP_RECORD_RING_SIZE_DEFAULT);

   if (ring_size < FWDSP_RECORD_RING_SIZE_MIN) {
      ring_size = FWDSP_RECORD_RING_SIZE_MIN;
   }

   recorder.ring = malloc(ring_size);

   if (!recorder.ring) {
      Log(LOG_CRIT, "record", "Unable to allocate recording ring buffer");

      return false;
   }

   recorder.ring_size = ring_size;
   recorder.sample_rate = sample_rate;
   recorder.channels = channels;
   recorder.bits_per_sample = bits_per_sample;
   recorder.stopping = false;
   recorder.running = true;
   recorder_reset_ring(&recorder);
   pthread_mutex_init(&recorder.lock, NULL);
   pthread_cond_init(&recorder.cond, NULL);

   int thread_rc = pthread_create(&recorder.thread, NULL, recorder_thread_main, &recorder);

   if (thread_rc != 0) {
      Log(LOG_CRIT, "record", "Unable to start recording thread: %s", strerror(thread_rc));
      pthread_cond_destroy(&recorder.cond);
      pthread_mutex_destroy(&recorder.lock);
      free(recorder.ring);
      memset(&recorder, 0, sizeof(recorder));

      return false;
   }

   recorder.thread_started = true;

   return true;
}

static void recorder_stop(void) {
   if (!recorder.running) {
      return;
   }

   pthread_mutex_lock(&recorder.lock);
   recorder.stopping = true;
   pthread_cond_signal(&recorder.cond);
   pthread_mutex_unlock(&recorder.lock);

   if (recorder.thread_started) {
      pthread_join(recorder.thread, NULL);
   }

   pthread_cond_destroy(&recorder.cond);
   pthread_mutex_destroy(&recorder.lock);
   free(recorder.ring);
   memset(&recorder, 0, sizeof(recorder));
}

static void recorder_write(const uint8_t *data, size_t len) {
   if (!recorder.running || !data || len == 0) {
      return;
   }

   pthread_mutex_lock(&recorder.lock);
   size_t free_space = recorder.ring_size - recorder.used;

   if (len > free_space) {
      if (!recorder.overflow_logged) {
         Log(LOG_WARN, "record", "Recording ring overflow; dropping audio until writer catches up");
         recorder.overflow_logged = true;
      }
      pthread_mutex_unlock(&recorder.lock);

      return;
   }

   size_t first = recorder.ring_size - recorder.write_pos;

   if (first > len) {
      first = len;
   }
   memcpy(recorder.ring + recorder.write_pos, data, first);

   if (len > first) {
      memcpy(recorder.ring, data + first, len - first);
   }
   recorder.write_pos = (recorder.write_pos + len) % recorder.ring_size;
   recorder.used += len;
   recorder.overflow_logged = false;
   pthread_cond_signal(&recorder.cond);
   pthread_mutex_unlock(&recorder.lock);
}

static void cleanup_pipeline(GstElement **pipe) {
   if (*pipe) {
      gst_element_set_state(*pipe, GST_STATE_NULL);
      gst_object_unref(*pipe);
      *pipe = NULL;
   }
}

static GstElement *build_pipeline(const char *pipeline_str) {
   /* gst_parse_launch can return a partially built pipeline AND an error. A missing plugin (e.g. oggdemux/vorbisdec) must be fatal, not leave a live child with
    * an unconsumed stdin pipe until the parent times out. */
   GError *error = NULL;
   GstElement *result = gst_parse_launch(pipeline_str, &error);

   if (error) {
      fprintf(stderr, "fwdsp: GStreamer pipeline parse error: %s\n", error->message);
      g_clear_error(&error);

      if (result) {
         gst_object_unref(result);
      }

      return NULL;
   }

   return result;
}

static bool write_all(int fd, const uint8_t *data, size_t len) {
   while (len > 0) {
      ssize_t written = write(fd, data, len);

      if (written > 0) {
         data += written;
         len -= (size_t)written;
      } else if (written < 0 && errno == EINTR) {
         continue;
      } else {
         return false;
      }
   }
   return true;
}

#define FWDSP_FRAME_HEADER_SIZE 4
#define FWDSP_MAX_FRAME_SIZE (64U * 1024U * 1024U)
#define FWDSP_READER_MAX_BUFFER (FWDSP_MAX_FRAME_SIZE + 4096U)
#define FWDSP_FRAME_STREAM_HEADER 0x80000000U
#define FWDSP_FRAME_PCM_TAP 0x40000000U
#define FWDSP_FRAME_DISCONT 0x20000000U
#define FWDSP_FRAME_LENGTH_MASK 0x1FFFFFFFU

static void frame_length_encode(uint8_t header[FWDSP_FRAME_HEADER_SIZE], uint32_t len) {
   header[0] = (uint8_t)(len >> 24);
   header[1] = (uint8_t)(len >> 16);
   header[2] = (uint8_t)(len >> 8);
   header[3] = (uint8_t)len;
}

static uint32_t frame_length_decode(const uint8_t header[FWDSP_FRAME_HEADER_SIZE]) {
   return ((uint32_t)header[0] << 24) | ((uint32_t)header[1] << 16) | ((uint32_t)header[2] << 8) | (uint32_t)header[3];
}

static bool write_frame(int fd, const uint8_t *data, size_t len, bool is_header) {
   uint8_t header[FWDSP_FRAME_HEADER_SIZE];

   if (!data || len == 0 || len > UINT32_MAX || len > FWDSP_MAX_FRAME_SIZE) {
      return false;
   }

   frame_length_encode(header, (uint32_t)len | (is_header ? FWDSP_FRAME_STREAM_HEADER : 0));

   if (!write_all(fd, header, sizeof(header))) {
      return false;
   }

   return write_all(fd, data, len);
}

static bool write_pcm_tap_frame(int fd, const uint8_t *data, size_t len) {
   uint8_t header[FWDSP_FRAME_HEADER_SIZE];

   if (!data || len == 0 || len > FWDSP_FRAME_LENGTH_MASK || len > FWDSP_MAX_FRAME_SIZE || (len & 1U) != 0) {
      return false;
   }
   frame_length_encode(header, (uint32_t)len | FWDSP_FRAME_PCM_TAP);

   return write_all(fd, header, sizeof(header)) && write_all(fd, data, len);
}

struct fwdsp_frame_reader {
   uint8_t *buf;
   size_t len;
   size_t cap;
   GstClockTime next_pts;
};

static void frame_reader_clear(struct fwdsp_frame_reader *reader) {
   if (!reader) {
      return;
   }

   free(reader->buf);
   reader->buf = NULL;
   reader->len = 0;
   reader->cap = 0;
}

static bool frame_reader_append(struct fwdsp_frame_reader *reader, const uint8_t *data, size_t len) {
   if (!reader || !data || len == 0) {
      return false;
   }

   if (len > FWDSP_READER_MAX_BUFFER || reader->len > FWDSP_READER_MAX_BUFFER - len) {
      return false;
   }

   size_t needed = reader->len + len;

   if (needed > reader->cap) {
      size_t newcap = reader->cap ? reader->cap : 4096;

      while (newcap < needed) {
         if (newcap > FWDSP_READER_MAX_BUFFER / 2) {
            newcap = FWDSP_READER_MAX_BUFFER;
            break;
         }
         newcap *= 2;
      }
      uint8_t *newbuf = realloc(reader->buf, newcap);

      if (!newbuf) {
         return false;
      }

      reader->buf = newbuf;
      reader->cap = newcap;
   }

   memcpy(reader->buf + reader->len, data, len);
   reader->len += len;

   return true;
}

static bool frame_reader_push_appsrc(struct fwdsp_frame_reader *reader, GstAppSrc *appsrc) {
   int raw_rate = 0, raw_channels = 0;
   GstCaps *input_caps = gst_app_src_get_caps(appsrc);

   if (input_caps && gst_caps_get_size(input_caps) > 0) {
      GstStructure *structure = gst_caps_get_structure(input_caps, 0);
      const char *media_type = gst_structure_get_name(structure);

      if (media_type && strcmp(media_type, "audio/x-raw") == 0) {
         gst_structure_get_int(structure, "rate", &raw_rate);
         gst_structure_get_int(structure, "channels", &raw_channels);

         if (raw_rate <= 0 || raw_channels <= 0) {
            raw_rate = 0;
            raw_channels = 0;
         }
      }
   }

   if (input_caps) {
      gst_caps_unref(input_caps);
   }

   while (reader->len >= FWDSP_FRAME_HEADER_SIZE) {
      /* The high bits carry stream/tap flags on encoded output frames.  They are metadata, not part of the payload length. */
      uint32_t frame_flags = frame_length_decode(reader->buf);
      uint32_t frame_len = frame_flags & FWDSP_FRAME_LENGTH_MASK;

      if (frame_len == 0 || frame_len > FWDSP_MAX_FRAME_SIZE || (processor_mode && (frame_len & 1U) != 0)) {
         Log(LOG_CRIT, "fwdsp", "Invalid framed input length %u", frame_len);

         return false;
      }

      if (processor_mode && raw_channels > 0 && frame_len % (2U * (unsigned)raw_channels)) {
         Log(LOG_CRIT, "fwdsp", "PCM input ends within a sample frame");

         return false;
      }
      size_t total_len = FWDSP_FRAME_HEADER_SIZE + (size_t)frame_len;

      if (reader->len < total_len) {
         return true;
      }

      GstBuffer *buffer = gst_buffer_new_allocate(NULL, frame_len, NULL);

      if (!buffer) {
         return false;
      }

      gst_buffer_fill(buffer, 0, reader->buf + FWDSP_FRAME_HEADER_SIZE, frame_len);

      if (frame_flags & FWDSP_FRAME_DISCONT) {
         GST_BUFFER_FLAG_SET(buffer, GST_BUFFER_FLAG_DISCONT);
      }

      if (raw_rate > 0 && raw_channels > 0) {
         GstClockTime frame_duration = (GST_SECOND * (guint64)frame_len) / ((guint64)raw_rate * (guint64)raw_channels * 2U);

         if (frame_duration == 0) {
            frame_duration = 1;
         }

         /* PCM has a known sample cadence even when IPC delivers a burst. Encoded chunks do not: an Ogg chunk may contain headers, part of a page, or multiple
          * packets. Leave their timing to appsrc and the parser/decoder rather than inventing a 20 ms duration. */
         if (processor_mode && processor_io_mode == PCM_PROCESSOR_MODE_PLAYBACK) {
            GstClockTime running = gst_element_get_current_running_time(GST_ELEMENT(appsrc));

            /* The speaker outlives decoders and tab/codec changes. A sample counter starting at zero falls permanently behind its hardware clock whenever input
             * pauses. Re-anchor after an underrun, while preserving sample cadence through ordinary arrival jitter. PARITY: rustyrig-www/js/webui.audio.js
             * ws_audio_rx rxLead. */
            if (GST_CLOCK_TIME_IS_VALID(running) && (!reader->next_pts || reader->next_pts < running || (frame_flags & FWDSP_FRAME_DISCONT))) {
               reader->next_pts = running + 75 * GST_MSECOND;
               GST_BUFFER_FLAG_SET(buffer, GST_BUFFER_FLAG_DISCONT);
            }
         }
         GST_BUFFER_PTS(buffer) = reader->next_pts;
         GST_BUFFER_DURATION(buffer) = frame_duration;
         reader->next_pts += frame_duration;
      }

      if (gst_app_src_push_buffer(appsrc, buffer) != GST_FLOW_OK) {
         metrics.errors++;

         return false;
      }
      metrics.input_frames++;
      metrics.input_bytes += frame_len;

      reader->len -= total_len;

      if (reader->len > 0) {
         memmove(reader->buf, reader->buf + total_len, reader->len);
      }
   }
   return true;
}

#define STDIN_FD 0
#define STDOUT_FD 1

// Keep codec pipelines tolerant of short scheduling/network hiccups without
// allowing unbounded latency. The configured queue sizes are deliberately
// overridden here so custom and built-in pipelines share the same ~100 ms cap.
static void configure_pipeline_buffers(GstElement *pipeline) {
   if (!pipeline) {
      return;
   }

   GstIterator *iterator = gst_bin_iterate_recurse(GST_BIN(pipeline));
   GValue item = G_VALUE_INIT;
   bool done = false;

   while (!done) {
      switch (gst_iterator_next(iterator, &item)) {
         case GST_ITERATOR_OK: {
            GstElement *element = g_value_get_object(&item);
            GstElementFactory *factory = element ? gst_element_get_factory(element) : NULL;
            const gchar *name = factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : NULL;

            if (name && (!strcmp(name, "queue") || !strcmp(name, "queue2"))) {
               g_object_set(G_OBJECT(element), "max-size-buffers", 8u, "max-size-time", (guint64)100000000, NULL);
            } else if (element && GST_IS_APP_SINK(element)) {
               g_object_set(G_OBJECT(element), "max-buffers", 8u, NULL);

               /* max-time was added in GStreamer 1.24. */
               if (g_object_class_find_property(G_OBJECT_GET_CLASS(element), "max-time")) {
                  g_object_set(G_OBJECT(element), "max-time", (guint64)100000000, NULL);
               }
            }
            g_value_reset(&item);
            break;
         }
         case GST_ITERATOR_RESYNC: {
            gst_iterator_resync(iterator);
            break;
         }
         default: {
            done = true;
            break;
         }
      }
   }
   g_value_unset(&item);
   gst_iterator_free(iterator);
}

static bool processor_pcm_caps_rate(GstCaps *caps, bool native_rate, bool stereo) {
   if (!caps || gst_caps_is_empty(caps) || gst_caps_get_size(caps) != 1) {
      return false;
   }
   const GstStructure *structure = gst_caps_get_structure(caps, 0);
   const char *format = gst_structure_get_string(structure, "format");
   const char *layout = gst_structure_get_string(structure, "layout");
   int rate = 0;
   int channels = 0;

   return gst_structure_has_name(structure, "audio/x-raw") && format && strcmp(format, "S16LE") == 0 && (!layout || strcmp(layout, "interleaved") == 0) &&
          gst_structure_get_int(structure, "rate", &rate) &&
          (native_rate ? rate >= 8000 && rate <= 192000 : (rate == 16000 || (stereo && (rate == 44100 || rate == 48000)))) &&
          gst_structure_get_int(structure, "channels", &channels) && (channels == 1 || (stereo && channels == 2)) &&
          /* High-quality playback is stereo only; mono codec/rig endpoints retain their original 16 kHz framing contract. */
          (native_rate || rate == 16000 || channels == 2);
}

/* A capture -R selection is the actual PCM contract of the pipe, not
 * merely a hardware hint. Reject a pipeline that delivers samples at a
 * different clock instead of silently mislabeling framed PCM. */
static bool processor_pcm_capture_rate_matches(GstCaps *caps) {
   if (processor_io_mode != PCM_PROCESSOR_MODE_CAPTURE || !processor_device_rate_hz)
      return true;
   if (!caps || gst_caps_get_size(caps) != 1) return false;
   gint actual = 0;
   return gst_structure_get_int(gst_caps_get_structure(caps, 0), "rate", &actual) &&
          actual == (gint)processor_device_rate_hz;
}

static bool processor_pcm_caps(GstCaps *caps, bool resampler_output) {
   return processor_pcm_caps_rate(caps, resampler_output, false);
}

/* Upgrade legacy client device pipelines in memory. A previously saved pipeline can predate the named device capsfilter introduced with -R. Insert one next to
 * the known PulseAudio endpoint, rather than failing all playback or editing the saved pipeline string. Arbitrary custom device graphs still need to declare
 * their own caps boundary explicitly. */
static GstElement *processor_legacy_device_filter(GstElement *pipe) {
   const bool playback = processor_io_mode == PCM_PROCESSOR_MODE_PLAYBACK;
   const char *device_name = playback ? "processor-speaker" : "processor-mic";
   GstElement *device = gst_bin_get_by_name(GST_BIN(pipe), device_name);

   if (!device) {
      return NULL;
   }
   GstElementFactory *factory = gst_element_get_factory(device);
   const char *factory_name = factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : NULL;

   if (!factory_name || strcmp(factory_name, playback ? "pulsesink" : "pulsesrc")) {
      gst_object_unref(device);

      return NULL;
   }
   GstPad *device_pad = gst_element_get_static_pad(device, playback ? "sink" : "src");
   GstPad *peer = device_pad ? gst_pad_get_peer(device_pad) : NULL;
   GstElement *filter = NULL;
   GstPad *in_pad = NULL, *out_pad = NULL;
   gboolean ok = FALSE, added = FALSE;

   if (peer) {
      filter = gst_element_factory_make("capsfilter", "processor-device-caps");

      if (filter && gst_bin_add(GST_BIN(pipe), filter)) {
         added = TRUE;
         in_pad = gst_element_get_static_pad(filter, "sink");
         out_pad = gst_element_get_static_pad(filter, "src");

         if (in_pad && out_pad) {
            GstPad *upstream = playback ? peer : device_pad;
            GstPad *downstream = playback ? device_pad : peer;

            if (gst_pad_unlink(upstream, downstream)) {
               gboolean first = gst_pad_link(upstream, in_pad) == GST_PAD_LINK_OK;
               gboolean second = first && gst_pad_link(out_pad, downstream) == GST_PAD_LINK_OK;

               if (first && second) {
                  ok = TRUE;
               } else {
                  if (first) {
                     gst_pad_unlink(upstream, in_pad);
                  }
                  gst_pad_link(upstream, downstream);
               }
            }
         }

         if (!ok) {
            gst_bin_remove(GST_BIN(pipe), filter);
         }
      }
   }

   if (in_pad) {
      gst_object_unref(in_pad);
   }

   if (out_pad) {
      gst_object_unref(out_pad);
   }

   if (peer) {
      gst_object_unref(peer);
   }

   if (device_pad) {
      gst_object_unref(device_pad);
   }
   gst_object_unref(device);

   if (!ok) {
      /* gst_bin_remove() released the bin's ownership if added. */
      if (filter && !added) {
         gst_object_unref(filter);
      }

      return NULL;
   }
   Log(LOG_INFO, "fwdsp", "Added runtime device capsfilter to legacy %s PulseAudio pipeline", playback ? "playback" : "capture");

   return gst_object_ref(filter);
}

/* Device PCM rates are arguments, not edits to the configured pipeline. The generator/editor can later emit the same named capsfilter elements. */
static bool processor_apply_device_rate(GstElement *pipe, GstElement *appsrc) {
   if (!processor_device_rate_hz) {
      return true;
   }

   if (!processor_mode || (processor_io_mode != PCM_PROCESSOR_MODE_CAPTURE && processor_io_mode != PCM_PROCESSOR_MODE_PLAYBACK)) {
      return false;
   }
   GstElement *filter = gst_bin_get_by_name(GST_BIN(pipe), "processor-device-caps");

   if (!filter) {
      filter = processor_legacy_device_filter(pipe);
   }

   if (!filter || !GST_IS_ELEMENT(filter) || !g_object_class_find_property(G_OBJECT_GET_CLASS(filter), "caps")) {
      if (filter) {
         gst_object_unref(filter);
      }
      Log(LOG_CRIT, "fwdsp", "-R requires a named processor-device-caps capsfilter or the standard named PulseAudio device");

      return false;
   }
   GstCaps *device = NULL;
   GstCaps *input = NULL;
   if (processor_io_mode == PCM_PROCESSOR_MODE_PLAYBACK) {
      if (!appsrc || !GST_IS_APP_SRC(appsrc)) {
         gst_object_unref(filter);
         return false;
      }
      /* Preserve the negotiated speaker channel positions; overwriting
       * appsrc with stereo here silently destroyed 4/6/8-channel recipes.
       * Only the clock rate is overridden by the -R device setting. */
      input = gst_app_src_get_caps(GST_APP_SRC(appsrc));
      if (!input || gst_caps_is_empty(input) || gst_caps_is_any(input) || gst_caps_get_size(input) != 1) {
         if (input) {
            gst_caps_unref(input);
         }
         input = gst_caps_new_simple("audio/x-raw", "format", G_TYPE_STRING, "S16LE", "channels", G_TYPE_INT, 2, "layout", G_TYPE_STRING, "interleaved", NULL);
      }
      input = gst_caps_make_writable(input);
      gst_structure_set(gst_caps_get_structure(input, 0), "rate", G_TYPE_INT, (gint)processor_device_rate_hz, NULL);
      device = gst_caps_copy(input);
      gst_app_src_set_caps(GST_APP_SRC(appsrc), input);
      gst_caps_unref(input);
   } else {
      device = gst_caps_new_simple("audio/x-raw", "rate", G_TYPE_INT, (gint)processor_device_rate_hz, NULL);
   }
   g_object_set(G_OBJECT(filter), "caps", device, NULL);
   gst_caps_unref(device);
   gst_object_unref(filter);

   return true;
}

/* Run exclusively on the worker's main control loop, never the audio streaming callback. Only exposed numeric/boolean properties of named elements may be
 * changed; never accept object, pointer or arbitrary string properties. */
static bool processor_set_element_parameter(GstElement *pipe, struct fwdsp_control_msg *cmd) {
   double numeric;
   memcpy(&numeric, cmd->record_file, sizeof(numeric));

   if (!pipe || !GST_IS_BIN(pipe) || !memchr(cmd->record_user, 0, sizeof(cmd->record_user)) || !memchr(cmd->record_id, 0, sizeof(cmd->record_id)) ||
       !*cmd->record_user || !*cmd->record_id || !isfinite(numeric)) {
      return false;
   }
   GstElement *element = gst_bin_get_by_name(GST_BIN(pipe), cmd->record_user);

   if (!element) {
      return false;
   }
   GParamSpec *spec = g_object_class_find_property(G_OBJECT_GET_CLASS(element), cmd->record_id);
   bool ok = false;

   if (spec && (spec->flags & G_PARAM_WRITABLE) && !(spec->flags & G_PARAM_CONSTRUCT_ONLY)) {
      double v = numeric;

      if (G_IS_PARAM_SPEC_DOUBLE(spec)) {
         GParamSpecDouble *s = G_PARAM_SPEC_DOUBLE(spec);

         if (v >= s->minimum && v <= s->maximum) {
            g_object_set(element, cmd->record_id, v, NULL);
            ok = true;
         }
      } else if (G_IS_PARAM_SPEC_FLOAT(spec)) {
         GParamSpecFloat *s = G_PARAM_SPEC_FLOAT(spec);

         if (v >= s->minimum && v <= s->maximum) {
            g_object_set(element, cmd->record_id, (float)v, NULL);
            ok = true;
         }
      } else if (G_IS_PARAM_SPEC_INT(spec)) {
         GParamSpecInt *s = G_PARAM_SPEC_INT(spec);

         if (v >= s->minimum && v <= s->maximum && v == (double)(int)v) {
            g_object_set(element, cmd->record_id, (int)v, NULL);
            ok = true;
         }
      } else if (G_IS_PARAM_SPEC_UINT(spec)) {
         GParamSpecUInt *s = G_PARAM_SPEC_UINT(spec);

         if (v >= s->minimum && v <= s->maximum && v == (double)(unsigned)v) {
            g_object_set(element, cmd->record_id, (unsigned)v, NULL);
            ok = true;
         }
      } else if (G_IS_PARAM_SPEC_BOOLEAN(spec) && (v == 0. || v == 1.)) {
         g_object_set(element, cmd->record_id, v != 0., NULL);
         ok = true;
      }
   }
   gst_object_unref(element);

   return ok;
}

/* String controls are independent of numeric controls. Limit targets to
 * writable GObject string properties of named pipeline elements. */
static bool processor_set_element_string(GstElement *pipe, struct fwdsp_control_msg *cmd) {
   if (!pipe || !GST_IS_BIN(pipe) || !memchr(cmd->record_user, 0, sizeof(cmd->record_user)) || !memchr(cmd->record_id, 0, sizeof(cmd->record_id)) ||
       !memchr(cmd->record_file, 0, sizeof(cmd->record_file)) || !*cmd->record_user || !*cmd->record_id) {
      return false;
   }
   GstElement *element = gst_bin_get_by_name(GST_BIN(pipe), cmd->record_user);
   if (!element) {
      return false;
   }
   GParamSpec *spec = g_object_class_find_property(G_OBJECT_GET_CLASS(element), cmd->record_id);
   bool ok = spec && G_IS_PARAM_SPEC_STRING(spec) && (spec->flags & G_PARAM_WRITABLE) && !(spec->flags & G_PARAM_CONSTRUCT_ONLY);
   if (ok) {
      g_object_set(G_OBJECT(element), cmd->record_id, cmd->record_file, NULL);
   }
   gst_object_unref(element);
   return ok;
}

static void run_loop(struct audio_config *cfg) {
   while (1) {
      dying = false;

      if (processor_mode) {
         Log(LOG_DEBUG, "fwdsp", "Starting audio processor %s pipeline", processor_name);
      } else {
         Log(LOG_DEBUG, "fwdsp", "Starting %s.%s pipeline", config_codec, cfg->tx_mode ? "tx" : "rx");
      }

      pipeline = build_pipeline(cfg->pipeline);

      if (!pipeline) {
         /* Invalid pipelines cannot recover by spinning in this child. Let the supervisor's per-pipeline rate limiter handle restarts. */
         fprintf(stderr, "fwdsp: Failed to build pipeline; terminating invalid worker\n");
         exit(EXIT_FAILURE);
      }

      if (!config_video) {
         configure_pipeline_buffers(pipeline);
      }
      fwdsp_quality_t quality;
      fwdsp_quality_init(pipeline, &quality);

      GstElement *appsrc = gst_bin_get_by_name(GST_BIN(pipeline), processor_mode ? "processor-src" : "rx-src");

      if (!appsrc && !processor_mode) {
         appsrc = gst_bin_get_by_name(GST_BIN(pipeline), "tx-src");
      }

      if (appsrc && !GST_IS_APP_SRC(appsrc)) {
         gst_object_unref(appsrc);
         appsrc = NULL;
      }

      GstElement *appsink = gst_bin_get_by_name(GST_BIN(pipeline), processor_mode ? "processor-sink" : "rx-sink");

      if (!appsink && !processor_mode) {
         appsink = gst_bin_get_by_name(GST_BIN(pipeline), "tx-sink");
      }

      if (appsink && !GST_IS_APP_SINK(appsink)) {
         gst_object_unref(appsink);
         appsink = NULL;
      }

      GstElement *record_sink = gst_bin_get_by_name(GST_BIN(pipeline), "record-sink");

      if (record_sink && !GST_IS_APP_SINK(record_sink)) {
         gst_object_unref(record_sink);
         record_sink = NULL;
      }
      GstElement *record_encoded_sink = gst_bin_get_by_name(GST_BIN(pipeline), "record-encoded-sink");

      if (record_encoded_sink && !GST_IS_APP_SINK(record_encoded_sink)) {
         gst_object_unref(record_encoded_sink);
         record_encoded_sink = NULL;
      }
      // Optional decoded-PCM tap used by rrserver to route a remote talker
      // into the rig TX sink, and by rrclient to play RX audio through its
      // persistent local speaker endpoint.
      GstElement *hub_sink = gst_bin_get_by_name(GST_BIN(pipeline), "hub-sink");

      if (hub_sink && !GST_IS_APP_SINK(hub_sink)) {
         gst_object_unref(hub_sink);
         hub_sink = NULL;
      }

      GstElement *volume = gst_bin_get_by_name(GST_BIN(pipeline), processor_mode ? "processor-vol" : (cfg->tx_mode ? "tx-vol" : "rx-vol"));

      // Preserve compatibility with older custom TX pipelines that only
      // exposed rx-vol.
      if (!volume && cfg->tx_mode) {
         volume = gst_bin_get_by_name(GST_BIN(pipeline), "rx-vol");
      }

      if (!processor_apply_device_rate(pipeline, appsrc)) {
         if (appsrc) {
            gst_object_unref(appsrc);
         }

         if (appsink) {
            gst_object_unref(appsink);
         }

         if (volume) {
            gst_object_unref(volume);
         }

         if (record_sink) {
            gst_object_unref(record_sink);
         }

         if (record_encoded_sink) {
            gst_object_unref(record_encoded_sink);
         }

         if (hub_sink) {
            gst_object_unref(hub_sink);
         }
         cleanup_pipeline(&pipeline);
         /* A malformed explicit PCM contract is a configuration error, not a successful shutdown or a recoverable device underrun. */
         exit(EXIT_FAILURE);
      }
      GstCaps *processor_input_caps = processor_mode && appsrc ? gst_app_src_get_caps(GST_APP_SRC(appsrc)) : NULL;
      bool processor_input_ok =
         !appsrc || processor_pcm_caps_rate(processor_input_caps, processor_io_mode == PCM_PROCESSOR_MODE_RESAMPLE || processor_io_mode == PCM_PROCESSOR_MODE_NATIVE,
                                            processor_io_mode == PCM_PROCESSOR_MODE_PLAYBACK || processor_io_mode == PCM_PROCESSOR_MODE_BIDIRECTIONAL || processor_io_mode == PCM_PROCESSOR_MODE_NATIVE);

      if (processor_input_caps) {
         gst_caps_unref(processor_input_caps);
      }
      bool processor_endpoints_ok = appsrc || appsink;

      if (processor_io_mode == PCM_PROCESSOR_MODE_BIDIRECTIONAL || processor_io_mode == PCM_PROCESSOR_MODE_RESAMPLE ||
          processor_io_mode == PCM_PROCESSOR_MODE_NATIVE) {
         processor_endpoints_ok = appsrc && appsink;
      } else if (processor_io_mode == PCM_PROCESSOR_MODE_CAPTURE) {
         processor_endpoints_ok = !appsrc && appsink;
      } else if (processor_io_mode == PCM_PROCESSOR_MODE_PLAYBACK) {
         processor_endpoints_ok = appsrc && !appsink;
      }

      if (processor_mode && (!processor_endpoints_ok || !processor_input_ok)) {
         Log(LOG_CRIT, "fwdsp", "Audio pipeline %s has invalid endpoints or unsupported S16LE appsrc caps", processor_name);

         if (appsrc) {
            gst_object_unref(appsrc);
         }

         if (appsink) {
            gst_object_unref(appsink);
         }

         if (volume) {
            gst_object_unref(volume);
         }

         if (record_sink) {
            gst_object_unref(record_sink);
         }

         if (record_encoded_sink) {
            gst_object_unref(record_encoded_sink);
         }

         if (hub_sink) {
            gst_object_unref(hub_sink);
         }
         cleanup_pipeline(&pipeline);
         /* This is a malformed processor contract, not a clean EOS.
          * Do not report success to callers waiting for a READY ack. */
         exit(EXIT_FAILURE);
      }

      GstStateChangeReturn ret = gst_element_set_state(pipeline, GST_STATE_PLAYING);

      if (ret == GST_STATE_CHANGE_FAILURE) {
         GstBus *state_bus = gst_element_get_bus(pipeline);
         GstMessage *state_msg = gst_bus_timed_pop_filtered(state_bus, 250 * GST_MSECOND, GST_MESSAGE_ERROR);

         if (state_msg) {
            GError *state_err = NULL;
            gchar *state_dbg = NULL;
            gst_message_parse_error(state_msg, &state_err, &state_dbg);
            g_printerr("Failed to set pipeline to PLAYING state: %s\n", state_err ? state_err->message : "unknown GStreamer error");

            if (state_dbg) {
               g_printerr("GStreamer details: %s\n", state_dbg);
            }

            if (state_err) {
               g_error_free(state_err);
            }
            g_free(state_dbg);
            gst_message_unref(state_msg);
         } else {
            g_printerr("Failed to set pipeline to PLAYING state (no GStreamer error message).\n");
         }
         gst_object_unref(state_bus);
         cleanup_pipeline(&pipeline);

         if (appsrc) {
            gst_object_unref(appsrc);
         }

         if (appsink) {
            gst_object_unref(appsink);
         }

         if (volume) {
            gst_object_unref(volume);
         }

         if (record_sink) {
            gst_object_unref(record_sink);
         }

         if (record_encoded_sink) {
            gst_object_unref(record_encoded_sink);
         }

         if (hub_sink) {
            gst_object_unref(hub_sink);
         }
         if (processor_mode) {
            if (processor_io_mode == PCM_PROCESSOR_MODE_NATIVE) {
               fprintf(stderr, "RRFAIL1 PLAYING\n");
               fflush(stderr);
            }
            exit(EXIT_FAILURE);
         }
         return;
      }

      GstBus *bus = gst_element_get_bus(pipeline);
      struct fwdsp_frame_reader input_reader = {0};
      memset(&metrics, 0, sizeof(metrics));
      metrics_reported_us = 0;
      struct fwdsp_control_msg control;
      size_t control_used = 0;
      record_tx = cfg->tx_mode;
      record_requested = false; // application supplies recording policy and identity
      bool pipeline_paused = false;
      bool input_eos = false;
      const char *exit_reason = "unspecified shutdown";
      /* Native effect workers must explicitly acknowledge a completed
       * GStreamer PLAYING transition before a shadow may become live.
       * The manager consumes this protocol line from stderr only; framed
       * PCM stdout is never used for control/status. The client can feed
       * silent warm-up frames to resolve appsrc's asynchronous preroll. */
      bool native_ready_reported = false;

      while (!dying) {
         if (processor_mode && processor_io_mode == PCM_PROCESSOR_MODE_NATIVE &&
             !native_ready_reported) {
            GstState current = GST_STATE_NULL, pending = GST_STATE_VOID_PENDING;
            GstStateChangeReturn transition =
               gst_element_get_state(pipeline, &current, &pending, 0);
            if (transition == GST_STATE_CHANGE_FAILURE) {
               fprintf(stderr, "RRFAIL1 PLAYING\n");
               fflush(stderr);
               dying = true;
            } else if (current == GST_STATE_PLAYING &&
                       (transition == GST_STATE_CHANGE_SUCCESS ||
                        transition == GST_STATE_CHANGE_NO_PREROLL)) {
               fprintf(stderr, "RRREADY1 PLAYING\n");
               fflush(stderr);
               native_ready_reported = true;
            }
         }
         if (dying) break;

         if (appsink) {
            GstSample *sample;
            while ((sample = gst_app_sink_try_pull_sample(GST_APP_SINK(appsink), 0))) {
               GstBuffer *buffer = gst_sample_get_buffer(sample);
               GstMapInfo map;

               if (buffer && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
                  bool output_ok = true;

                  if (processor_mode && (!processor_pcm_caps_rate(gst_sample_get_caps(sample),
                                            processor_io_mode == PCM_PROCESSOR_MODE_RESAMPLE ||
                                            processor_io_mode == PCM_PROCESSOR_MODE_NATIVE ||
                                            (processor_io_mode == PCM_PROCESSOR_MODE_CAPTURE && processor_device_rate_hz),
                                            processor_io_mode == PCM_PROCESSOR_MODE_BIDIRECTIONAL ||
                                            processor_io_mode == PCM_PROCESSOR_MODE_NATIVE) ||
                                         !processor_pcm_capture_rate_matches(gst_sample_get_caps(sample)) ||
                                         (map.size & 1U) != 0)) {
                     Log(LOG_CRIT, "fwdsp", "Audio pipeline %s produced unsupported S16LE output", processor_name);
                     output_ok = false;
                     dying = true;
                  }
                  bool is_header = !processor_mode && GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_HEADER);

                  if (output_ok) {
                     if (!write_frame(STDOUT_FD, map.data, map.size, is_header)) {
                        metrics.errors++;
                        dying = true;
                     } else {
                        metrics.output_bytes += map.size;
                        metrics.output_frames++;
                     }
                  }
                  gst_buffer_unmap(buffer, &map);
               }
               gst_sample_unref(sample);
            }
         }

         if (hub_sink) {
            struct fwdsp_pcm_backlog pcm = {0};
            GstSample *hub_sample;
            while ((hub_sample = gst_app_sink_try_pull_sample(GST_APP_SINK(hub_sink), 0))) {
               GstBuffer *hub_buffer = gst_sample_get_buffer(hub_sample);
               GstMapInfo hub_map;

               if (hub_buffer && gst_buffer_map(hub_buffer, &hub_map, GST_MAP_READ)) {
                  if (pcm_hub_mode && !cfg->tx_mode && !processor_mode) {
                     const GstCaps *caps = gst_sample_get_caps(hub_sample);
                     const GstStructure *format = caps && !gst_caps_is_empty(caps)
                        ? gst_caps_get_structure(caps, 0) : NULL;
                     gint rate = 0, channels = 0;
                     if (format && gst_structure_get_int(format, "rate", &rate) &&
                         gst_structure_get_int(format, "channels", &channels)) {
                        /* Preserve exactly 100ms of decoded PCM at the
                         * actual negotiated codec clock and channel count. */
                        fwdsp_pcm_backlog_append_format(&pcm, hub_map.data,
                           hub_map.size, (unsigned)rate, (unsigned)channels);
                     }
                  }
                  gst_buffer_unmap(hub_buffer, &hub_map);
               }
               gst_sample_unref(hub_sample);
            }

            if (pcm.len) {
               if (!write_pcm_tap_frame(STDOUT_FD, pcm.data, pcm.len)) {
                  metrics.errors++;
                  dying = true;
               } else {
                  metrics.output_bytes += pcm.len;
                  metrics.output_frames++;
               }
            }
         }
         // Record either the encoded Ogg stream or the PCM recording branch.
         GstElement *active_record_sink = recording_encoded ? record_encoded_sink : record_sink;
         // Both branches are present in the Ogg pipelines so the recording
         // format can be selected at startup. Drain the inactive appsink as
         // well; otherwise it can apply backpressure and prevent EOS.
         GstElement *inactive_record_sink = recording_encoded ? record_sink : record_encoded_sink;

         if (inactive_record_sink) {
            GstSample *discard_sample;
            while ((discard_sample = gst_app_sink_try_pull_sample(GST_APP_SINK(inactive_record_sink), 0))) {
               gst_sample_unref(discard_sample);
            }
         }

         if (active_record_sink) {
            GstSample *record_sample;
            while ((record_sample = gst_app_sink_try_pull_sample(GST_APP_SINK(active_record_sink), 0))) {
               GstBuffer *record_buffer = gst_sample_get_buffer(record_sample);
               GstCaps *caps = gst_sample_get_caps(record_sample);
               GstMapInfo record_map;
               unsigned rate = 16000;
               unsigned channels = 1;
               bool format_ok = false;

               if (recording_encoded) {
                  format_ok = true;
               } else if (caps) {
                  GstStructure *st = gst_caps_get_structure(caps, 0);
                  int tmp = 0;
                  const char *format = gst_structure_get_string(st, "format");
                  format_ok = format && strcmp(format, "S16LE") == 0;

                  if (gst_structure_get_int(st, "rate", &tmp) && tmp > 0) {
                     rate = (unsigned)tmp;
                  }

                  if (gst_structure_get_int(st, "channels", &tmp) && tmp > 0) {
                     channels = (unsigned)tmp;
                  }
               }

               if (record_requested && !format_ok) {
                  Log(LOG_WARN, "record", "record-sink must provide audio/x-raw,format=S16LE");
                  record_requested = false;
               }

               if (record_requested && !recorder.running) {
                  recorder_start(rate, channels, recording_encoded ? 8 : 16);
               }

               if (record_requested && recorder.running && record_buffer && gst_buffer_map(record_buffer, &record_map, GST_MAP_READ)) {
                  recorder_write(record_map.data, record_map.size);
                  gst_buffer_unmap(record_buffer, &record_map);
               }
               gst_sample_unref(record_sample);
            }
         }

         GstMessage *msg = gst_bus_timed_pop_filtered(bus, 0, GST_MESSAGE_ERROR | GST_MESSAGE_EOS | GST_MESSAGE_WARNING);

         if (msg) {
            if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_WARNING) {
               metrics.warnings++;
               GError *warning = NULL;
               gchar *details = NULL;
               gst_message_parse_warning(msg, &warning, &details);
               Log(LOG_WARN, "audio.gstreamer", "%s: %s", GST_OBJECT_NAME(GST_MESSAGE_SRC(msg)), warning ? warning->message : "Unknown warning");

               if (details) {
                  Log(LOG_DEBUG, "audio.gstreamer", "%s", details);
               }
               g_clear_error(&warning);
               g_free(details);
            } else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
               metrics.errors++;
               GError *err;
               gchar *dbg;
               gst_message_parse_error(msg, &err, &dbg);
               fprintf(stderr, "fwdsp: GStreamer error: %s\n", err->message);
               exit_reason = "GStreamer error";

               if (dbg) {
                  fprintf(stderr, "fwdsp: GStreamer details: %s\n", dbg);
               }
               g_error_free(err);
               g_free(dbg);
               dying = true;
            } else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS) {
               fprintf(stderr, "fwdsp: GStreamer EOS received\n");
               exit_reason = "GStreamer EOS";
               dying = true;
            }
            gst_message_unref(msg);

            if (dying) {
               break;
            }
         }

         if (appsrc && !input_eos) {
            struct pollfd input_poll = {.fd = STDIN_FD, .events = POLLIN};

            if (rr_fwdsp_poll(&input_poll, 1, 0) > 0 && (input_poll.revents & (POLLIN | POLLHUP))) {
               uint8_t input[4096];
               ssize_t bytes = read(STDIN_FD, input, sizeof(input));

               if (bytes > 0) {
                  if (!frame_reader_append(&input_reader, input, (size_t)bytes) || !frame_reader_push_appsrc(&input_reader, GST_APP_SRC(appsrc))) {
                     dying = true;
                  }
               } else if (bytes == 0) {
                  exit_reason = "PCM stdin EOF";
                  fprintf(stderr, "fwdsp: PCM stdin EOF; draining pipeline\n");
                  gst_app_src_end_of_stream(GST_APP_SRC(appsrc));
                  // Let decoders drain their final access unit before the
                  // loop exits. This matters for codecs such as AAC whose
                  // decoder output is queued behind the input buffer.
                  input_eos = true;
               } else if (errno != EINTR && errno != EAGAIN) {
                  dying = true;
               }
            }
         }

         if (control_fd >= 0) {
            struct pollfd control_poll = {.fd = control_fd, .events = POLLIN};

            if (rr_fwdsp_poll(&control_poll, 1, 0) > 0) {
               ssize_t got = read(control_fd, (uint8_t *)&control + control_used, sizeof(control) - control_used);

               if (got > 0) {
                  control_used += (size_t)got;
               }
            }

            if (control_used == sizeof(control)) {
               control_used = 0;

               if (control.magic != FWDSP_CTRL_MAGIC) {
                  Log(LOG_WARN, "fwdsp", "Invalid control message magic");
                  exit_reason = "invalid control message";
                  dying = true;
                  continue;
               }

               switch (control.type) {
                  case FWDSP_CTRL_SET_QUALITY: {
                     if (fwdsp_quality_apply(pipeline, &quality, control.value)) {
                        Log(LOG_INFO, "fwdsp", "Encoder quality hint: %u%%", control.value);
                     }
                     break;
                  }
                  case FWDSP_CTRL_SET_VOLUME: {
                     if (volume) {
                        g_object_set(G_OBJECT(volume), "volume", control.value / 100.0, NULL);
                     }
                     break;
                  }

                  case FWDSP_CTRL_SET_PROPERTY: {
                     if (!processor_set_element_parameter(pipeline, &control)) {
                        Log(LOG_WARN, "fwdsp.control", "Rejected parameter update (invalid element/property/value)");
                     }
                     break;
                  }
                  case FWDSP_CTRL_SET_PROPERTY_STRING: {
                     if (!processor_set_element_string(pipeline, &control)) {
                        Log(LOG_WARN, "fwdsp.control", "Rejected string parameter update (invalid element/property/value)");
                     }
                     break;
                  }

                  case FWDSP_CTRL_START_RECORD: {
                     if (!record_sink && !record_encoded_sink) {
                        Log(LOG_WARN, "record", "Recording requested but pipeline %s.%s has no recording appsink", config_codec, codec_tx_mode ? "tx" : "rx");
                     } else {
                        control.record_user[sizeof(control.record_user) - 1] = '\0';
                        control.record_id[sizeof(control.record_id) - 1] = '\0';
                        control.record_file[sizeof(control.record_file) - 1] = '\0';
                        const char *who = control.record_user[0] ? control.record_user : "unknown";
                        const char *id = control.record_id;
                        const char *file = control.record_file;
                        bool tx = control.record_direction ? control.record_direction == 2 : cfg->tx_mode;

                        const char *format = recording_file_codec(file);

                        if (recorder.running && (strcmp(recording_codec, format) || strcmp(record_user, who) != 0 || strcmp(record_id, id) != 0 ||
                                                 strcmp(record_file, file) != 0 || record_tx != tx)) {
                           recorder_stop();
                        }
                        // Each per-transmission file needs fresh container headers.
                        // The PCM recorder produces those even if the network stream
                        // is an Ogg stream already in progress.
                        recording_select_codec(format, !file[0]);
                        snprintf(record_user, sizeof(record_user), "%s", who);
                        snprintf(record_id, sizeof(record_id), "%s", id);
                        snprintf(record_file, sizeof(record_file), "%s", control.record_file);
                        record_file_explicit = record_file[0] != '\0';
                        record_tx = tx;
                        record_requested = true;
                     }
                     break;
                  }

                  case FWDSP_CTRL_STOP_RECORD: {
                     record_requested = false;
                     recorder_stop();
                     break;
                  }

                  case FWDSP_CTRL_PAUSE: {
                     if (gst_element_set_state(pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE) {
                        pipeline_paused = true;
                     }
                     break;
                  }

                  case FWDSP_CTRL_RESUME: {
                     if (gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE) {
                        pipeline_paused = false;
                     }
                     break;
                  }

                  case FWDSP_CTRL_FLUSH: {
                     gst_element_send_event(pipeline, gst_event_new_flush_start());
                     gst_element_send_event(pipeline, gst_event_new_flush_stop(TRUE));
                     break;
                  }

                  case FWDSP_CTRL_SHUTDOWN: {
                     exit_reason = "explicit SHUTDOWN control";
                     dying = true;
                     break;
                  }

                  default: {
                     Log(LOG_WARN, "fwdsp", "Unknown control message type %u", control.type);
                     break;
                  }
               }
            }
         }
         metrics_publish();
         // Service input/control promptly without sleeping once per audio packet.
         // Encoders may produce several packets from one capture buffer.
         struct pollfd pending[2] = {{.fd = appsrc ? STDIN_FD : -1, .events = POLLIN}, {.fd = control_fd, .events = POLLIN}};
         int wait_ms = pipeline_paused ? 100 : 2;
         int poll_rc = rr_fwdsp_poll(pending, 2, wait_ms);

         if (poll_rc > 0 && pending[1].revents & (POLLHUP | POLLERR | POLLNVAL)) {
            exit_reason = "control IPC closed or errored";
            dying = true;
         }
      }
      fprintf(stderr, "fwdsp: %s.%s worker ending: %s (input-eos=%s)\n",
              processor_mode ? processor_name : config_codec,
              cfg->tx_mode ? "tx" : "rx", exit_reason,
              input_eos ? "yes" : "no");
      gst_object_unref(bus);

      if (appsrc) {
         gst_object_unref(appsrc);
      }

      if (appsink) {
         gst_object_unref(appsink);
      }

      if (volume) {
         gst_object_unref(volume);
      }

      if (record_sink) {
         gst_object_unref(record_sink);
      }

      if (record_encoded_sink) {
         gst_object_unref(record_encoded_sink);
      }

      if (hub_sink) {
         gst_object_unref(hub_sink);
      }

      recorder_stop();
      frame_reader_clear(&input_reader);
      cleanup_pipeline(&pipeline);

      if (!cfg->persistent) {
         return;
      }
   }
}

static void gst_log_handler(GstDebugCategory *category, GstDebugLevel level, const gchar *file, const gchar *function, gint line, GObject *object,
                            GstDebugMessage *message, gpointer user_data) {
   g_printerr("GST %s: %s\n", gst_debug_level_get_name(level), gst_debug_message_get(message));
}

/* One-shot metadata IPC. Only fwdsp loads the registry. No elements are
 * instantiated, no audio devices opened, and stdout is exclusively JSON. */
static void catalog_string(GString *out, const char *value) {
   gchar *valid = g_utf8_make_valid(value ? value : "", -1);
   char *quoted = json_escape(valid);
   g_string_append(out, quoted ? quoted : "\"\"");
   free(quoted);
   g_free(valid);
}

static int fwdsp_catalog(FILE *output) {
   GError *error = NULL;
   if (!gst_init_check(NULL, NULL, &error)) {
      fprintf(stderr, "fwdsp catalog: %s\n", error ? error->message : "GStreamer initialization failed");
      g_clear_error(&error);
      return EXIT_FAILURE;
   }
   GString *out = g_string_new("{\"schema\":1,\"factories\":[");
   GList *features = gst_registry_get_feature_list(gst_registry_get(), GST_TYPE_ELEMENT_FACTORY);
   unsigned count = 0;
   GstCaps *mono = gst_caps_from_string("audio/x-raw,channels=(int)1");
   GstCaps *stereo = gst_caps_from_string("audio/x-raw,channels=(int)2");
   for (GList *it = features; it && count < 4096; it = it->next) {
      GstElementFactory *factory = GST_ELEMENT_FACTORY(it->data);
      const char *name = gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory));
      if (!name || !*name || strlen(name) > 160) {
         continue;
      }
      if (count++) {
         g_string_append_c(out, ',');
      }
      g_string_append_c(out, '{');
      const char *provider = gst_plugin_feature_get_plugin_name(GST_PLUGIN_FEATURE(factory));
      GstPlugin *plugin = provider ? gst_registry_find_plugin(gst_registry_get(), provider) : NULL;
      const char *keys[] = {"name", "plugin", "klass", "description", "longname", "author",
                           "documentation", "version", "license", "package", "origin"};
      const char *values[] = {name, provider, gst_element_factory_get_klass(factory),
         gst_element_factory_get_description(factory), gst_element_factory_get_longname(factory),
         gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_AUTHOR),
         gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_DOC_URI),
         plugin ? gst_plugin_get_version(plugin) : NULL,
         plugin ? gst_plugin_get_license(plugin) : NULL,
         plugin ? gst_plugin_get_package(plugin) : NULL,
         plugin ? gst_plugin_get_origin(plugin) : NULL};
      for (unsigned i = 0; i < G_N_ELEMENTS(keys); i++) {
         if (i) {
            g_string_append_c(out, ',');
         }
         g_string_append_printf(out, "\"%s\":", keys[i]);
         catalog_string(out, values[i]);
      }
      g_string_append(out, ",\"pads\":[");
      gboolean in_mono = FALSE, out_mono = FALSE, in_stereo = FALSE, out_stereo = FALSE;
      unsigned pads = 0;
      for (const GList *p = gst_element_factory_get_static_pad_templates(factory); p && pads < 64; p = p->next) {
         GstStaticPadTemplate *pad = p->data;
         if (!pad || !pad->name_template) {
            continue;
         }
         if (pads++) {
            g_string_append_c(out, ',');
         }
         GstCaps *caps = gst_static_pad_template_get_caps(pad);
         char *caps_text = caps ? gst_caps_to_string(caps) : NULL;
         if (caps && pad->direction == GST_PAD_SINK) {
            in_mono |= gst_caps_can_intersect(caps, mono);
            in_stereo |= gst_caps_can_intersect(caps, stereo);
         } else if (caps && pad->direction == GST_PAD_SRC) {
            out_mono |= gst_caps_can_intersect(caps, mono);
            out_stereo |= gst_caps_can_intersect(caps, stereo);
         }
         gboolean pcm = caps && gst_caps_is_any(caps);
         for (guint i = 0; caps && !pcm && i < gst_caps_get_size(caps); i++) {
            pcm = !strcmp(gst_structure_get_name(gst_caps_get_structure(caps, i)), "audio/x-raw");
         }
         g_string_append(out, "{\"name\":");
         catalog_string(out, pad->name_template);
         g_string_append(out, ",\"direction\":");
         catalog_string(out, pad->direction == GST_PAD_SRC ? "out" : "in");
         g_string_append(out, ",\"presence\":");
         catalog_string(out, pad->presence == GST_PAD_ALWAYS ? "always" : pad->presence == GST_PAD_REQUEST ? "request" : "sometimes");
         g_string_append(out, ",\"caps\":");
         catalog_string(out, caps_text);
         g_string_append_printf(out, ",\"pcm\":%s}", pcm ? "true" : "false");
         g_free(caps_text);
         if (caps) {
            gst_caps_unref(caps);
         }
      }
      g_string_append_printf(out, "],\"mono_io\":%s,\"stereo_io\":%s}",
         in_mono && out_mono ? "true" : "false",
         in_stereo && out_stereo ? "true" : "false");
      if (plugin) {
         gst_object_unref(plugin);
      }
   }
   gst_caps_unref(mono);
   gst_caps_unref(stereo);
   gst_plugin_feature_list_free(features);
   g_string_append_printf(out, "],\"factory_count\":%u,\"plugins\":[", count);
   GList *plugins = gst_registry_get_plugin_list(gst_registry_get());
   unsigned plugin_count = 0;
   for (GList *it = plugins; it && plugin_count < 4096; it = it->next) {
      GstPlugin *plugin = GST_PLUGIN(it->data);
      if (plugin_count++) {
         g_string_append_c(out, ',');
      }
      g_string_append_c(out, '{');
      const char *keys[] = {"name", "description", "version", "license", "package", "origin"};
      const char *values[] = {gst_plugin_get_name(plugin), gst_plugin_get_description(plugin),
         gst_plugin_get_version(plugin), gst_plugin_get_license(plugin),
         gst_plugin_get_package(plugin), gst_plugin_get_origin(plugin)};
      for (unsigned i = 0; i < G_N_ELEMENTS(keys); i++) {
         if (i) {
            g_string_append_c(out, ',');
         }
         g_string_append_printf(out, "\"%s\":", keys[i]);
         catalog_string(out, values[i]);
      }
      g_string_append_c(out, '}');
   }
   gst_plugin_list_free(plugins);
   g_string_append_printf(out, "],\"plugin_count\":%u}\n", plugin_count);
   int result = fwrite(out->str, 1, out->len, output) == out->len && fflush(output) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
   g_string_free(out, TRUE);
   return result;
}

/* Metadata-only pipeline parse. Never change element state: parsing is
 * performed by an expendable fwdsp process, not an audio worker or host. */
static gboolean catalog_collect_nodes(GstElement *element, GPtrArray *nodes,
                                     gboolean root) {
   GstElementFactory *factory = gst_element_get_factory(element);
   if (GST_IS_BIN(element) && (!factory || (root && GST_IS_PIPELINE(element)))) {
      GstIterator *it = gst_bin_iterate_elements(GST_BIN(element));
      GValue value = G_VALUE_INIT;
      GstIteratorResult status;
      gboolean ok = TRUE;
      while ((status = gst_iterator_next(it, &value)) == GST_ITERATOR_OK) {
         ok = catalog_collect_nodes(g_value_get_object(&value), nodes, FALSE);
         g_value_reset(&value);
         if (!ok) {
            break;
         }
      }
      if (G_VALUE_TYPE(&value)) {
         g_value_unset(&value);
      }
      gst_iterator_free(it);
      return ok && status == GST_ITERATOR_DONE;
   }
   if (!factory || nodes->len >= 128) {
      return FALSE;
   }
   g_ptr_array_add(nodes, gst_object_ref(element));
   return TRUE;
}

static GstPad *catalog_resolve_pad(GstPad *pad) {
   GstPad *resolved = gst_object_ref(pad);
   for (unsigned depth = 0; resolved && GST_IS_GHOST_PAD(resolved) && depth < 32; depth++) {
      GstPad *target = gst_ghost_pad_get_target(GST_GHOST_PAD(resolved));
      gst_object_unref(resolved);
      resolved = target;
   }
   return resolved;
}

static void catalog_double(GString *out, double value) {
   char buf[G_ASCII_DTOSTR_BUF_SIZE];
   g_string_append(out, g_ascii_dtostr(buf, sizeof(buf), value));
}

/* Expose actual configured values of writable, readable LV2 controls.
 * Unsupported types are not guessed or exposed as fake numeric pins. */
static void catalog_properties(GString *out, GstElement *element) {
   guint count = 0, emitted = 0;
   GParamSpec **specs = g_object_class_list_properties(G_OBJECT_GET_CLASS(element), &count);
   g_string_append(out, ",\"properties\":[");
   for (guint i = 0; i < count && emitted < 256; i++) {
      GParamSpec *spec = specs[i];
      if (!(spec->flags & G_PARAM_READABLE) || !(spec->flags & G_PARAM_WRITABLE) ||
          (spec->flags & G_PARAM_CONSTRUCT_ONLY) || !strcmp(spec->name, "name") ||
          !strcmp(spec->name, "parent")) {
         continue;
      }
      double low = 0., high = 0., step = .01, actual = 0.;
      const char *type = "number";
      GValue value = G_VALUE_INIT;
      g_value_init(&value, G_PARAM_SPEC_VALUE_TYPE(spec));
      g_object_get_property(G_OBJECT(element), spec->name, &value);
      gboolean valid = TRUE;
      if (G_IS_PARAM_SPEC_DOUBLE(spec)) {
         low = G_PARAM_SPEC_DOUBLE(spec)->minimum;
         high = G_PARAM_SPEC_DOUBLE(spec)->maximum;
         actual = g_value_get_double(&value);
      } else if (G_IS_PARAM_SPEC_FLOAT(spec)) {
         low = G_PARAM_SPEC_FLOAT(spec)->minimum;
         high = G_PARAM_SPEC_FLOAT(spec)->maximum;
         actual = g_value_get_float(&value);
      } else if (G_IS_PARAM_SPEC_INT(spec)) {
         low = G_PARAM_SPEC_INT(spec)->minimum;
         high = G_PARAM_SPEC_INT(spec)->maximum;
         actual = g_value_get_int(&value);
         step = 1.;
      } else if (G_IS_PARAM_SPEC_UINT(spec)) {
         low = G_PARAM_SPEC_UINT(spec)->minimum;
         high = G_PARAM_SPEC_UINT(spec)->maximum;
         actual = g_value_get_uint(&value);
         step = 1.;
      } else if (G_IS_PARAM_SPEC_BOOLEAN(spec)) {
         high = 1.;
         actual = g_value_get_boolean(&value) ? 1. : 0.;
         step = 1.;
         type = "boolean";
      } else if (G_IS_PARAM_SPEC_STRING(spec)) {
         high = 1.;
         step = 1.;
         type = "string";
      } else {
         valid = FALSE;
      }
      if (valid && isfinite(low) && isfinite(high) && isfinite(actual) && high > low) {
         if (emitted++) {
            g_string_append_c(out, ',');
         }
         g_string_append(out, "{\"name\":");
         catalog_string(out, spec->name);
         g_string_append(out, ",\"label\":");
         catalog_string(out, g_param_spec_get_nick(spec));
         g_string_append(out, ",\"type\":");
         catalog_string(out, type);
         g_string_append(out, ",\"min\":");
         catalog_double(out, low);
         g_string_append(out, ",\"max\":");
         catalog_double(out, high);
         g_string_append(out, ",\"step\":");
         catalog_double(out, step);
         g_string_append(out, ",\"value\":");
         if (!strcmp(type, "string")) {
            catalog_string(out, g_value_get_string(&value));
         } else {
            catalog_double(out, actual);
         }
         g_string_append_c(out, '}');
      }
      g_value_unset(&value);
   }
   g_free(specs);
   g_string_append_printf(out, "],\"property_count\":%u", emitted);
}

static int fwdsp_parse_pipeline(FILE *output) {
   char launch[8193];
   size_t length = fread(launch, 1, sizeof(launch), stdin);
   if (ferror(stdin) || !length || length >= sizeof(launch) ||
       memchr(launch, 0, length)) {
      fprintf(stderr, "fwdsp pipeline: expected 1-8192 bytes of launch text on stdin\n");
      return EXIT_FAILURE;
   }
   launch[length] = 0;
   GError *error = NULL;
   if (!gst_init_check(NULL, NULL, &error)) {
      fprintf(stderr, "fwdsp pipeline: %s\n", error ? error->message : "GStreamer initialization failed");
      g_clear_error(&error);
      return EXIT_FAILURE;
   }
   GstElement *root = gst_parse_launch_full(launch, NULL, GST_PARSE_FLAG_FATAL_ERRORS, &error);
   if (!root || error) {
      fprintf(stderr, "fwdsp pipeline: %s\n", error ? error->message : "No pipeline created");
      g_clear_error(&error);
      gst_clear_object(&root);
      return EXIT_FAILURE;
   }
   GPtrArray *nodes = g_ptr_array_new_with_free_func((GDestroyNotify)gst_object_unref);
   gboolean ok = catalog_collect_nodes(root, nodes, TRUE) && nodes->len > 0;
   GHashTable *indices = g_hash_table_new(g_direct_hash, g_direct_equal);
   GHashTable *names = g_hash_table_new(g_str_hash, g_str_equal);
   GString *out = g_string_new("{\"schema\":1,\"nodes\":[");
   for (guint i = 0; ok && i < nodes->len; i++) {
      GstElement *element = g_ptr_array_index(nodes, i);
      GstElementFactory *factory = gst_element_get_factory(element);
      const char *name = GST_ELEMENT_NAME(element);
      const char *provider = gst_plugin_feature_get_plugin_name(GST_PLUGIN_FEATURE(factory));
      if (!name || !*name || g_hash_table_contains(names, name)) {
         ok = FALSE;
         break;
      }
      g_hash_table_add(names, (gpointer)name);
      g_hash_table_insert(indices, element, GUINT_TO_POINTER(i + 1));
      if (i) {
         g_string_append_c(out, ',');
      }
      g_string_append(out, "{\"name\":");
      catalog_string(out, name);
      g_string_append(out, ",\"factory\":");
      catalog_string(out, gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)));
      g_string_append(out, ",\"plugin\":");
      catalog_string(out, provider);
      if (!g_strcmp0(provider, "lv2")) {
         catalog_properties(out, element);
      }
      g_string_append_c(out, '}');
   }
   g_string_append_printf(out, "],\"node_count\":%u,\"links\":[", nodes->len);
   guint links = 0;
   for (guint i = 0; ok && i < nodes->len; i++) {
      GstElement *element = g_ptr_array_index(nodes, i);
      GstIterator *it = gst_element_iterate_src_pads(element);
      GValue value = G_VALUE_INIT;
      GstIteratorResult status;
      while ((status = gst_iterator_next(it, &value)) == GST_ITERATOR_OK) {
         GstPad *src = catalog_resolve_pad(g_value_get_object(&value));
         GstPad *peer = gst_pad_get_peer(g_value_get_object(&value));
         /* A ghosted child pad may be linked through a parent bin. The
          * old importer could only resolve actual peer pads; do not invent
          * delayed/dynamic links not present in the parsed graph. */
         GstPad *dst = peer ? catalog_resolve_pad(peer) : NULL;
         GstElement *a = src ? gst_pad_get_parent_element(src) : NULL;
         GstElement *b = dst ? gst_pad_get_parent_element(dst) : NULL;
         guint ai = GPOINTER_TO_UINT(g_hash_table_lookup(indices, a));
         guint bi = GPOINTER_TO_UINT(g_hash_table_lookup(indices, b));
         if (ai && bi) {
            if (links >= 512) {
               ok = FALSE;
            } else {
               if (links++) {
                  g_string_append_c(out, ',');
               }
               g_string_append_printf(out, "{\"src\":%u,\"dst\":%u,\"src_pad\":", ai - 1, bi - 1);
               catalog_string(out, GST_PAD_NAME(src));
               g_string_append(out, ",\"dst_pad\":");
               catalog_string(out, GST_PAD_NAME(dst));
               g_string_append_c(out, '}');
            }
         }
         gst_clear_object(&a);
         gst_clear_object(&b);
         gst_clear_object(&src);
         gst_clear_object(&dst);
         gst_clear_object(&peer);
         g_value_reset(&value);
         if (!ok) {
            break;
         }
      }
      if (G_VALUE_TYPE(&value)) {
         g_value_unset(&value);
      }
      gst_iterator_free(it);
      ok = ok && status == GST_ITERATOR_DONE;
   }
   g_string_append_printf(out, "],\"link_count\":%u}\n", links);
   if (!ok) {
      fprintf(stderr, "fwdsp pipeline: graph exceeds metadata limits or contains unsupported/duplicate nodes\n");
   } else {
      ok = fwrite(out->str, 1, out->len, output) == out->len && fflush(output) == 0;
   }
   g_string_free(out, TRUE);
   g_hash_table_unref(names);
   g_hash_table_unref(indices);
   g_ptr_array_unref(nodes);
   gst_object_unref(root);
   return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

int main(int argc, char *argv[]) {
#ifdef _WIN32
   /* UCRT child descriptors inherited through lpReserved2 default to text
    * translation unless the worker selects binary mode itself. Audio PCM,
    * compressed packets and the FD3 control structure must be byte-exact. */
   for (int fd = 0; fd <= 3; fd++) {
      if (_get_osfhandle(fd) != -1 && _setmode(fd, _O_BINARY) < 0) {
         fprintf(stderr, "fwdsp: unable to select binary IPC on fd %d\n", fd);
         return EXIT_FAILURE;
      }
   }
#endif
   if (argc == 2 && (!strcmp(argv[1], "--catalog-json") || !strcmp(argv[1], "--parse-pipeline-json"))) {
      /* Protect the JSON stream even if a third-party plugin writes to
       * stdout during registry discovery. The duplicate is the RPC pipe. */
      int fd = dup(STDOUT_FD);
      int quiet = open(
#ifdef _WIN32
         "NUL",
#else
         "/dev/null",
#endif
         O_WRONLY);
      if (fd < 0 || quiet < 0 || dup2(quiet, STDOUT_FD) < 0) {
         if (fd >= 0) {
            close(fd);
         }
         if (quiet >= 0) {
            close(quiet);
         }
         fprintf(stderr, "fwdsp catalog: cannot isolate JSON stdout\n");
         return EXIT_FAILURE;
      }
      close(quiet);
      FILE *output = fdopen(fd, "wb");
      if (!output) {
         close(fd);
         return EXIT_FAILURE;
      }
      int result = !strcmp(argv[1], "--catalog-json") ? fwdsp_catalog(output) : fwdsp_parse_pipeline(output);
      if (fclose(output) != 0) {
         result = EXIT_FAILURE;
      }
      return result;
   }
   int saved_stdout = dup(STDOUT_FD);
   int null_stdout = open(
#ifdef _WIN32
      "NUL",
#else
      "/dev/null",
#endif
      O_WRONLY);

   if (saved_stdout >= 0 && null_stdout >= 0) {
      dup2(null_stdout, STDOUT_FD);
   }

   if (null_stdout >= 0) {
      close(null_stdout);
   }

   host_init();
   log_stdout = false;

#ifndef _WIN32
#ifdef USE_COREDUMPS_FWDSP
   struct rlimit rl = {.rlim_cur = RLIM_INFINITY, .rlim_max = RLIM_INFINITY};
   setrlimit(RLIMIT_CORE, &rl);
#else
   struct rlimit rl = {0, 0};
   setrlimit(RLIMIT_CORE, &rl);
#endif // USE_COREDUMPS_FWDSP
#endif // !_WIN32

   // Logging MUST go to stderr!
   logfp = stderr;
   now = time(NULL);

   const char *parent_pipeline = NULL;
   bool codec_arg_set = false;
   int opt;
   while ((opt = getopt(argc, argv, "C:c:f:HM:p:P:R:Thtv")) != -1) {
      switch (opt) {
         case 'C': {
            control_fd = atoi(optarg);
            break;
         }
         case 'c': {
            size_t clen = strlen(optarg);

            if (clen != 4) {
               fprintf(stderr, "Codec magic (-c) '%s' *must* be exactly 4 characters\n", optarg);
               exit(1);
            } else {
               fprintf(stderr, "Setting codec magic to %s\n", optarg);
               config_codec = strdup(optarg);
               codec_arg_set = true;
            }
            break;
         }
         case 'f': {
            config_file = strdup(optarg);
            break;
         }
         case 't': {
            codec_tx_mode = true;
            break;
         }
         case 'H': {
            pcm_hub_mode = true;
            break;
         }
         case 'M': {
            if (strcmp(optarg, "auto") == 0) {
               processor_io_mode = PCM_PROCESSOR_MODE_AUTO;
            } else if (strcmp(optarg, "process") == 0 || strcmp(optarg, "bidirectional") == 0) {
               processor_io_mode = PCM_PROCESSOR_MODE_BIDIRECTIONAL;
            } else if (strcmp(optarg, "resample") == 0) {
               processor_io_mode = PCM_PROCESSOR_MODE_RESAMPLE;
            } else if (strcmp(optarg, "native") == 0) {
               processor_io_mode = PCM_PROCESSOR_MODE_NATIVE;
            } else if (strcmp(optarg, "capture") == 0) {
               processor_io_mode = PCM_PROCESSOR_MODE_CAPTURE;
            } else if (strcmp(optarg, "playback") == 0) {
               processor_io_mode = PCM_PROCESSOR_MODE_PLAYBACK;
            } else {
               fprintf(stderr, "Unknown -T endpoint mode '%s'\n", optarg);

               return 2;
            }
            processor_mode = true;
            break;
         }
         case 'p': {
            parent_pipeline = *optarg ? optarg : NULL;
            break;
         }
         case 'R': {
            char *end = NULL;
            unsigned long rate = strtoul(optarg, &end, 10);

            if (!*optarg || !end || *end || (rate != 44100 && rate != 48000)) {
               fprintf(stderr, "Invalid device PCM rate '%s' (-R accepts 44100 or 48000)\n", optarg);

               return 2;
            }
            processor_device_rate_hz = (unsigned)rate;
            break;
         }
         case 'P': {
            const char *dot = strchr(optarg, '.');

            if (!dot || dot == optarg || !dot[1] || strlen(optarg) >= sizeof(processor_name)) {
               fprintf(stderr, "Pipeline name must be namespace.name (proc, src, sink, or recode)\n");

               return 2;
            }
            size_t namespace_len = (size_t)(dot - optarg);
            bool known_namespace = (namespace_len == 4 && memcmp(optarg, "proc", 4) == 0) || (namespace_len == 3 && memcmp(optarg, "src", 3) == 0) ||
                                   (namespace_len == 4 && memcmp(optarg, "sink", 4) == 0) || (namespace_len == 6 && memcmp(optarg, "recode", 6) == 0);

            if (!known_namespace) {
               fprintf(stderr, "Unknown pipeline namespace in '%s'\n", optarg);

               return 2;
            }
            snprintf(processor_name, sizeof(processor_name), "%s", optarg);
            break;
         }
         case 'T': {
            processor_mode = true;
            break;
         }
         case 'v': {
            config_video = true;
            break;
         }
         case 'h':
         default: {
            fprintf(stderr,
                    "Usage: %s [-f config file] [-c codec-string] [-T [-M auto|process|native|resample|capture|playback] [-P namespace.name] [-R 44100|48000]] [-H] [-t]\n",
                    argv[0]);
            fprintf(stderr, "  -c\t\t\tIs the codec id such as PCM16 or MU44\n");
            fprintf(stderr, "  -f\t\t\tFile name of config\n");
            fprintf(stderr, "  -p\t\t\tPipeline selected by the parent (overrides config/defaults)\n");
            fprintf(stderr, "  -T\t\t\tRun a framed PCM processor or audio endpoint\n");
            fprintf(stderr, "  -H\t\t\tEmit decoded PCM tap frames for the server hub\n");
            fprintf(stderr, "  -M\t\t\tEndpoint shape: auto, process, native, resample, capture or playback\n");
            fprintf(stderr, "  -P\t\t\tSelect namespace.name from config (proc, src, sink, recode)\n");
            fprintf(stderr, "  -R\t\t\tCapture/playback device PCM rate (44100 or 48000)\n");
            fprintf(stderr, "  -t\t\t\tTransmit mode\n");
            fprintf(stderr, "  -v\t\t\tVideo mode\n");
            fprintf(stderr, "  --catalog-json\tDump versioned plugin and pad metadata as JSON to stdout; exit\n");
            fprintf(stderr, "  --parse-pipeline-json\tRead launch text from stdin, emit stopped graph metadata as JSON; exit\n");
            exit(1);
         }
      }
   }

   if (processor_name[0] && !processor_mode) {
      // Retain the original -P behavior for scripts created before -T was
      // added; new callers should select transform mode explicitly.
      processor_mode = true;
   }

   if (processor_device_rate_hz && (!processor_mode || (processor_io_mode != PCM_PROCESSOR_MODE_CAPTURE && processor_io_mode != PCM_PROCESSOR_MODE_PLAYBACK))) {
      fprintf(stderr, "fwdsp: -R is only valid with -T -M capture/playback\n");

      return 2;
   }

   if (processor_mode && codec_arg_set) {
      fprintf(stderr, "fwdsp: -T transform mode cannot be combined with -c codec mode\n");

      return 2;
   }

   Log(LOG_INFO, "fwdsp", "Starting fwdsp v.%s", VERSION);
   // Find and load the configuration file
   int cfg_entries = num_configs;
   default_cfg = dict_new();
   cfg_set_defaults(default_cfg, defcfg);
   cfg_add_callback(NULL, "fwdsp", config_fwdsp_section_cb);
   cfg_add_callback(NULL, "pipelines", config_pipeline_section_cb);

   // If the user specified a config, apply it, else try to find one in a sane
   // place
   if (config_file) {
      if (!(cfg = cfg_load(config_file))) {
         Log(LOG_CRIT, "core", "Couldn't load config \"%s\", using defaults instead", config_file);
      } else {
         Log(LOG_DEBUG, "config", "Loaded config from '%s'", config_file);
      }
   } else {
      Log(LOG_CRIT, "core", "fwdsp requires -f with the parent application's config file");
      exit(1);
   }

   recording_dir = cfg_get_path("fwdsp:recording.path");

   if (!recording_dir || !*recording_dir) {
      free(recording_dir);
      recording_dir = expand_path("$HOME/recordings");
   }

   if (!recording_dir) {
      Log(LOG_CRIT, "record", "Unable to resolve recording directory");
      free(recording_dir);
      recording_dir = NULL;

      return 1;
   }
   const bool modem_codec = codec_is_modem(config_codec);
   const char *cfg_recording_codec_exp = cfg_get_exp(modem_codec ? "fwdsp:recording.codec.modem" : "fwdsp:recording.codec");
   const char *cfg_recording_codec = cfg_recording_codec_exp;

   if (!cfg_recording_codec) {
      cfg_recording_codec = cfg_get(modem_codec ? "recording.codec.modem" : "recording.codec");
   }

   if (recording_codec_valid(cfg_recording_codec)) {
      snprintf(recording_codec, sizeof(recording_codec), "%s", cfg_recording_codec);

      for (char *p = recording_codec; *p; p++) {
         if (*p >= 'A' && *p <= 'Z') {
            *p = (char)(*p - 'A' + 'a');
         }
      }
   } else if (cfg_recording_codec && *cfg_recording_codec) {
      strcpy(recording_codec, "flac");
      Log(LOG_WARN, "record", "Unsupported recording.codec=%s; using flac", cfg_recording_codec);
   }
   // Ogg/Vorbis can be copied directly into an Ogg recording. Other codec /
   // recording combinations continue through the PCM recording branch.
   snprintf(recording_default_codec, sizeof(recording_default_codec), "%s", recording_codec);
   recording_select_codec(recording_default_codec, true);
   Log(LOG_INFO, "record", "Recording format selected: %s%s", recording_codec, recording_encoded ? " (encoded stream copy)" : " (PCM encoder)");
   free((char *)cfg_recording_codec_exp);
   char *logfile = cfg_get_path("fwdsp:log.file");
   logger_init((logfile ? logfile : "-"), false);
   // The parent prefixes captured child output with its own timestamp.  Do
   // not nest another timestamp inside the fwdsp line.
   logger_set_show_timestamp(false);
   log_stdout = false;

   if (logfp == stdout) {
      // stdout is framed media, even when logging is configured as "-".
      logfp = stderr;
   }

   if (saved_stdout >= 0) {
      // Startup diagnostics were redirected to /dev/null, but printf may
      // still have them buffered. Drain them before restoring the binary
      // media descriptor, including when a later startup error calls exit().
      fflush(stdout);
      dup2(saved_stdout, STDOUT_FD);
      close(saved_stdout);
   }

   if (logfile) {
      free(logfile);
      logfile = NULL;
   }

   /* Respect an explicitly configured GStreamer dump directory instead of enabling DOT file output in every fwdsp subprocess by default. */
   const char *cfg_log_audio = cfg_get("fwdsp:log.audio");

   if (cfg_log_audio && !g_getenv("GST_DEBUG")) {
      g_setenv("GST_DEBUG", cfg_log_audio, FALSE);
   }
   // codec_mapping_t *au_codec_find_by_magic(magic);

   struct audio_config au_cfg = {.pipeline = NULL, .sample_rate = 16000, .format = 0, .tx_mode = codec_tx_mode, .channel_id = -1};

   // Default audio sockets live under the account's home directory.
   // Native Windows applications launched from Explorer do not necessarily
   // have HOME set; GLib resolves the Windows user profile safely.
#ifdef _WIN32
   const char *home = g_get_home_dir();
#else
   const char *home = getenv("HOME");
#endif

   if (!home || !*home) {
      fprintf(stderr, "fwdsp: HOME is unset; cannot determine audio socket directory\n");

      return EXIT_FAILURE;
   }
   char *socket_dir = g_strdup_printf("%s/dev", home);

   if (g_mkdir_with_parents(socket_dir, 0755)) {
      fprintf(stderr, "fwdsp: cannot create audio socket directory %s: %s\n", socket_dir, strerror(errno));
      g_free(socket_dir);

      return EXIT_FAILURE;
   }
   char *default_socket = g_build_filename(socket_dir, au_cfg.tx_mode ? "fwdsp.tx.sock" : "fwdsp.rx.sock", NULL);
   g_free(socket_dir);
   au_cfg.sock_path = default_socket;
   au_cfg.media_direction = au_cfg.tx_mode ? FW_DIR_TX : FW_DIR_RX;

   if (au_cfg.channel_id < 0) {
      au_cfg.channel_id = 0;
   }

   char keybuf[256];
   memset(keybuf, 0, sizeof(keybuf));

   if (processor_mode) {
      snprintf(keybuf, sizeof(keybuf), "pipeline:%s", processor_name);
   } else {
      snprintf(keybuf, sizeof(keybuf), "pipeline:%s.%s", config_codec, codec_tx_mode ? "tx" : "rx");
   }
   Log(LOG_DEBUG, "codec", "Selecting pipeline '%s' from config --", keybuf);

   const char *cfg_pipeline = parent_pipeline ? parent_pipeline : cfg_get(keybuf);

   if (cfg_pipeline) {
      Log(LOG_DEBUG, "codec", "-> full pipeline:\t%s", cfg_pipeline);
      au_cfg.pipeline = cfg_pipeline;
   } else {
      Log(LOG_CRIT, "fwdsp", processor_mode ? "No pipeline configured for processor %s" : "No pipeline configured for codec id %s",
          processor_mode ? processor_name : config_codec);
      exit(1);
   }

   // unless set to video, treat it as audio frames
   if (config_video) {
      au_cfg.media_type = FW_MEDIA_VIDEO;
   } else {
      au_cfg.media_type = FW_MEDIA_AUDIO;
   }
   // set up gstreamer
   gst_init(&argc, &argv);
   /* GStreamer wraps this API in a pedantic-incompatible function-pointer comparison. Call the underlying function directly; our handler is never
    * gst_debug_log_default, so the wrapper's special case is unnecessary. */
#ifdef gst_debug_add_log_function
#undef gst_debug_add_log_function
#endif
   gst_debug_add_log_function(gst_log_handler, NULL, NULL);

   time_t last_run = time(NULL);
   do {
      now = time(NULL);
      run_loop(&au_cfg);
      fprintf(stderr, "Run took %li sec\n", (now - last_run));
      last_run = now;
   } while (au_cfg.persistent);
   null_stdout = open(
#ifdef _WIN32
      "NUL",
#else
      "/dev/null",
#endif
      O_WRONLY);

   if (null_stdout >= 0) {
      dup2(null_stdout, STDOUT_FD);
      close(null_stdout);
   }
   /* Release the extra debug callback and GStreamer-wide allocations on
    * normal one-shot subprocess exit. LSan must remain enabled in tests. */
   /* Like the add wrapper, this GStreamer macro compares function pointers
    * through void*, which triggers -Wpedantic with valid C callbacks. */
#ifdef gst_debug_remove_log_function
#undef gst_debug_remove_log_function
#endif
   gst_debug_remove_log_function(gst_log_handler);
   gst_deinit();
   g_free(default_socket);
   host_cleanup();

   free(recording_dir);

   return 0;
}

void shutdown_app(int signum) {
   (void)signum;
   dying = true;
}
