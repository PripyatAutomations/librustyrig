// SPDX-License-Identifier: GPL-2.0-only
/* One native SpyServer metadata normalizer shared by client and server.
 * Never probes stations, connects to them, or grants API permission. */
#include <librustyrig/directory.normalize.h>
#include <librustyrig/directory.schema.h>
#include <librustyaxe/json.h>
#include <librustyaxe/core.h>
#include <glib.h>
#include <string.h>
#include <stdlib.h>

/* Airspy's status.json publishes public SpyServer endpoints. Listing one
 * permits a normal receive connection attempt, not unrestricted hardware
 * control. Never probe stations during import; the upstream server still
 * enforces client limits and retuning permissions. */
/* json_escape() returns a quoted JSON literal; these builders already
 * include quotes in their format strings, so retain only its escaped data. */
static char *directory_json_fragment(const char *value) {
   char *quoted = json_escape(value);
   if (!quoted) return NULL;
   size_t len = strlen(quoted);
   if (len < 2 || quoted[0] != '"' || quoted[len - 1] != '"') {
      free(quoted);
      return NULL;
   }
   memmove(quoted, quoted + 1, len - 2);
   quoted[len - 2] = '\0';
   return quoted;
}

char *rr_directory_spyserver_normalize(const char *data) {
   if (!data || strlen(data) > RR_DIRECTORY_MAX_BODY) {
      Log(LOG_WARN, "receiver.spyserver", "SpyServer normalization failed: absent or oversized payload");
      return NULL;
   }
   dict *src = json2dict(data);
   if (!src) {
      Log(LOG_WARN, "receiver.spyserver", "SpyServer normalization failed: invalid JSON");
      return NULL;
   }
   if (!strstr(data, "\"servers\"") || dict_get_type(src, "servers[0].streamingHost") == VAL_END) {
      Log(LOG_WARN, "receiver.spyserver", "SpyServer normalization failed: missing servers[0].streamingHost (empty feed or changed schema)");
      dict_free(src);
      return NULL;
   }
   GString *out = g_string_new("{\"schema\":1,\"provider\":\"spyserver\",\"receivers\":[");
   unsigned count = 0;
   for (unsigned i = 0; i < 10000; i++) {
      char prefix[64], key[128];
      g_snprintf(prefix, sizeof(prefix), "servers[%u]", i);
      g_snprintf(key, sizeof(key), "%s.streamingHost", prefix);
      if (dict_get_type(src, key) == VAL_END) {
         break;
      }
      const char *host = dict_get(src, key, "");
      g_snprintf(key, sizeof(key), "%s.streamingPort", prefix);
      long long port = dict_get_llong(src, key, 0);
      if (!*host || strlen(host) > 253 || port < 1 || port > 65535 ||
          strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != strlen(host)) {
         continue;
      }
      g_snprintf(key, sizeof(key), "%s.generalDescription", prefix);
      const char *name = dict_get(src, key, host);
      g_snprintf(key, sizeof(key), "%s.deviceType", prefix);
      const char *hw = dict_get(src, key, "");
      g_snprintf(key, sizeof(key), "%s.antennaType", prefix);
      const char *antenna = dict_get(src, key, "");
      if (strlen(name) > 512 || strlen(hw) > 512 || strlen(antenna) > 512) {
         continue;
      }
      char *n = directory_json_fragment(name), *h = directory_json_fragment(hw), *a = directory_json_fragment(antenna);
      g_snprintf(key, sizeof(key), "%s.currentClientCount", prefix);
      long long clients = CLAMP(dict_get_llong(src, key, 0), 0, 2147483647);
      g_snprintf(key, sizeof(key), "%s.maxClients", prefix);
      long long maximum = CLAMP(dict_get_llong(src, key, 0), 0, 2147483647);
      g_snprintf(key, sizeof(key), "%s.minimumFrequency", prefix);
      long long low = dict_get_llong(src, key, 0);
      g_snprintf(key, sizeof(key), "%s.maximumFrequency", prefix);
      long long high = dict_get_llong(src, key, 0);
      g_snprintf(key, sizeof(key), "%s.antennaLocation.lat", prefix);
      bool have_lat = dict_get_type(src, key) != VAL_END;
      double lat = dict_get_double(src, key, 0);
      g_snprintf(key, sizeof(key), "%s.antennaLocation.long", prefix);
      bool have_lon = dict_get_type(src, key) != VAL_END;
      double lon = dict_get_double(src, key, 0);
      char lat_text[G_ASCII_DTOSTR_BUF_SIZE], lon_text[G_ASCII_DTOSTR_BUF_SIZE];
      bool coords = have_lat && have_lon && lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180;
      if (coords) {
         g_ascii_dtostr(lat_text, sizeof(lat_text), lat);
         g_ascii_dtostr(lon_text, sizeof(lon_text), lon);
      }
      g_snprintf(key, sizeof(key), "%s.online", prefix);
      bool online = dict_get_type(src, key) == VAL_BOOL && dict_get_bool(src, key, false);
      g_snprintf(key, sizeof(key), "%s.fullControlAllowed", prefix);
      bool control = dict_get_type(src, key) == VAL_BOOL && dict_get_bool(src, key, false);
      if (n && h && a) {
         g_string_append_printf(out,
                                "%s{\"url\":\"spyserver://%s:%lld\",\"driver\":\"spyserver\","
                                "\"name\":\"%s\",\"sdr_hw\":\"%s\",\"antenna\":\"%s\","
                                "\"users\":%lld,\"users_max\":%lld,\"offline\":%s,"
                                "\"ext_api\":1,\"full_control_allowed\":%s",
                                count ? "," : "", host, port, n, h, a, clients, maximum, online ? "false" : "true", control ? "true" : "false");
         if (coords) {
            g_string_append_printf(out, ",\"loc\":\"%s, %s\",\"latitude\":%s,\"longitude\":%s", lat_text, lon_text, lat_text, lon_text);
         }
         if (low >= 0 && high > low && high <= 1000000000000LL) {
            g_string_append_printf(out, ",\"bands\":[%lld,%lld]", low, high);
         }
         g_string_append_c(out, '}');
         count++;
      }
      free(n);
      free(h);
      free(a);
      if (out->len > RR_DIRECTORY_MAX_BODY) {
         break;
      }
   }
   dict_free(src);
   g_string_append(out, "]}");
   if (!count || out->len > RR_DIRECTORY_MAX_BODY) {
      Log(LOG_WARN, "receiver.spyserver", "SpyServer normalization failed: accepted=%u bytes=%zu (check streamingHost and streamingPort) ", count, out->len);
      g_string_free(out, TRUE);
      return NULL;
   }
   return g_string_free(out, FALSE);
}

