// SPDX-License-Identifier: GPL-2.0-only
#ifndef LIBRUSTYRIG_IONOSONDE_H
#define LIBRUSTYRIG_IONOSONDE_H
/* Shared by rrserver and rrclient. No GTK, HTTP or graph dependency.
 * Source: https://prop.kc2g.com/api/stations.json (GIRO/INGV observations).
 * Store observed_at separately from HTTP fetch time; no fabricated values. */
#include <glib.h>
typedef enum {
   RR_IONO_MUF3000, RR_IONO_FOF2, RR_IONO_FOE,
   RR_IONO_HMF2, RR_IONO_TEC, RR_IONO_COUNT
} rr_iono_metric;
typedef struct {
   char name[128];
   double latitude, longitude;
   gint64 observed_at; /* UTC Unix seconds; 0 is unknown */
   double value[RR_IONO_COUNT]; /* NAN means not reported */
   double confidence; /* 0..100, or NAN when absent */
} rr_iono_station;
typedef struct {
   GArray *stations; /* rr_iono_station; immutable after parse */
} rr_iono_snapshot;
/* Reject malformed or unrecognized JSON and overlarge payloads. A caller
 * retains the last good snapshot if this fails. 0-station feeds are invalid. */
rr_iono_snapshot *rr_iono_parse_kc2g(const char *json, gsize len);
void rr_iono_snapshot_free(rr_iono_snapshot *snapshot);
typedef struct {
   double value;
   double confidence; /* 0..1, relative interpolation confidence */
   unsigned contributors;
   double nearest_km;
} rr_iono_estimate;
/* Inverse-distance-squared, great-circle sampling; no extrapolation beyond
 * radius_km, no future observations and no readings older than max_age_s.
 * Returns false for insufficient support; never presents an estimate as a
 * measured station value. Caller controls display opacity using confidence. */
gboolean rr_iono_interpolate(const rr_iono_snapshot *snapshot,
   rr_iono_metric metric, double lat, double lon, gint64 now,
   unsigned max_age_s, double radius_km, unsigned min_stations,
   rr_iono_estimate *estimate);
#endif
