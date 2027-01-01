// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/ionosonde.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
int main(void) {
   /* KC2G station record schema: nested station, ISO time, some numeric
    * location fields represented as strings. */
   const char *json="[" 
      "{\"station\":{\"name\":\"TEST-A\",\"latitude\":\"40.0\","
      "\"longitude\":\"280.0\"},\"time\":\"2027-01-01T12:00:00Z\","
      "\"mufd\":20.0,\"fof2\":7.0,\"hmf2\":300.0,\"cs\":90},"
      "{\"station\":{\"name\":\"TEST-B\",\"latitude\":40.5,"
      "\"longitude\":-79.5},\"time\":\"2027-01-01T12:00:00Z\","
      "\"mufd\":22.0,\"fof2\":7.5,\"cs\":80}]";
   rr_iono_snapshot *s=rr_iono_parse_kc2g(json,strlen(json));
   assert(s && s->stations->len==2);
   const rr_iono_station *a=&g_array_index(s->stations,rr_iono_station,0);
   assert(fabs(a->longitude+80.)<1e-6);
   assert(isnan(a->value[RR_IONO_FOE]));
   rr_iono_estimate e;
   assert(rr_iono_interpolate(s,RR_IONO_MUF3000,40.,-80.,
          a->observed_at+60,3600,1000.,2,&e));
   assert(e.value>=20. && e.value<=22. && e.contributors==2);
   assert(!rr_iono_interpolate(s,RR_IONO_MUF3000,-30.,-80.,
          a->observed_at+60,3600,1000.,1,&e));
   assert(!rr_iono_interpolate(s,RR_IONO_MUF3000,40.,-80.,
          a->observed_at+7200,3600,1000.,1,&e));
   rr_iono_snapshot_free(s);
   assert(!rr_iono_parse_kc2g("<html/>",7));
   assert(!rr_iono_parse_kc2g("[]",2));
   puts("ionosonde parser and interpolation: PASS");
   return 0;
}
