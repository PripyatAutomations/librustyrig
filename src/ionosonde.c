// SPDX-License-Identifier: GPL-2.0-only
#include <librustyrig/ionosonde.h>
#include <librustyaxe/json.h>
#include <math.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>

#define RR_IONO_MAX_BODY (2u*1024u*1024u)
#define RR_IONO_MAX_STATIONS 1024u
#define RR_IONO_PI 3.14159265358979323846

static gboolean numeric(dict *d, const char *key, double lo, double hi, double *out) {
   val_type_t t = dict_get_type(d,key);
   double v = NAN;
   if (t == VAL_DOUBLE || t == VAL_FLOAT || t == VAL_INT || t == VAL_UINT ||
       t == VAL_LONG || t == VAL_ULONG || t == VAL_LLONG || t == VAL_ULLONG)
      v = dict_get_double(d,key,NAN);
   else if (t == VAL_STRING) {
      const char *raw=dict_get(d,key,NULL);
      if (!raw || !*raw || strlen(raw)>48) return FALSE;
      char *end=NULL;
      errno=0;
      v=g_ascii_strtod(raw,&end);
      if (errno || !end || end==raw || *end) return FALSE;
   } else return FALSE;
   if (!isfinite(v) || v<lo || v>hi) return FALSE;
   *out=v;
   return TRUE;
}
static gboolean metric_value(dict *d,const char *prefix,const char *name,
                              double lo,double hi,double *out) {
   char key[128];
   g_snprintf(key,sizeof(key),"%s.%s",prefix,name);
   return numeric(d,key,lo,hi,out);
}
rr_iono_snapshot *rr_iono_parse_kc2g(const char *json,gsize len) {
   if (!json || !len || len>RR_IONO_MAX_BODY || memchr(json,0,len))return NULL;
   const char *p=json;
   while (p<json+len && g_ascii_isspace(*p)) p++;
   if (p==json+len || *p!='[')return NULL;
   /* json2dict expects a terminated string; input must be a complete buffer. */
   char *copy=g_strndup(json,len);
   dict *d=json2dict(copy);
   g_free(copy);
   if (!d)return NULL;
   rr_iono_snapshot *s=g_new0(rr_iono_snapshot,1);
   s->stations=g_array_new(FALSE,FALSE,sizeof(rr_iono_station));
   for (unsigned i=0;i<RR_IONO_MAX_STATIONS;i++) {
      char prefix[32],key[128];
      g_snprintf(prefix,sizeof(prefix),"[%u]",i);
      g_snprintf(key,sizeof(key),"%s.station.name",prefix);
      if (dict_get_type(d,key)==VAL_END) {
         if (!i) goto fail;
         break;
      }
      const char *name=dict_get(d,key,NULL);
      if (!name || !*name || strlen(name)>=sizeof(((rr_iono_station *)0)->name))
         goto fail;
      rr_iono_station st={0};
      g_strlcpy(st.name,name,sizeof(st.name));
      for (unsigned j=0;j<RR_IONO_COUNT;j++)st.value[j]=NAN;
      st.confidence=NAN;
      if (!metric_value(d,prefix,"station.latitude",-90,90,&st.latitude) ||
          !metric_value(d,prefix,"station.longitude",-360,360,&st.longitude))
         goto fail;
      if (st.longitude>=180)st.longitude-=360;
      if (st.longitude < -180 || st.longitude >=180)goto fail;
      g_snprintf(key,sizeof(key),"%s.time",prefix);
      const char *stamp=dict_get(d,key,NULL);
      if (stamp && *stamp) {
         if (strlen(stamp)>64)goto fail;
         GDateTime *time=g_date_time_new_from_iso8601(stamp,NULL);
         if (!time)goto fail;
         st.observed_at=g_date_time_to_unix(time);
         g_date_time_unref(time);
         if (st.observed_at<=0)goto fail;
      }
      metric_value(d,prefix,"mufd",0.1,100,&st.value[RR_IONO_MUF3000]);
      metric_value(d,prefix,"fof2",0.1,50,&st.value[RR_IONO_FOF2]);
      metric_value(d,prefix,"foe",0.1,30,&st.value[RR_IONO_FOE]);
      metric_value(d,prefix,"hmf2",50,1000,&st.value[RR_IONO_HMF2]);
      metric_value(d,prefix,"tec",0,500,&st.value[RR_IONO_TEC]);
      metric_value(d,prefix,"cs",0,100,&st.confidence);
      g_array_append_val(s->stations,st);
   }
   dict_free(d);
   if (!s->stations->len) {rr_iono_snapshot_free(s);return NULL;}
   return s;
fail:
   dict_free(d);
   rr_iono_snapshot_free(s);
   return NULL;
}
void rr_iono_snapshot_free(rr_iono_snapshot *s) {
   if (!s)return;
   if (s->stations)g_array_unref(s->stations);
   g_free(s);
}
static double distance_km(double a,double b,double c,double d) {
   const double to_rad=RR_IONO_PI/180.;
   double p1=a*to_rad,p2=c*to_rad;
   double dp=(c-a)*to_rad,dl=(d-b)*to_rad;
   double h=pow(sin(dp/2),2)+cos(p1)*cos(p2)*pow(sin(dl/2),2);
   return 12742.*asin(sqrt(fmin(1.,fmax(0.,h))));
}
gboolean rr_iono_interpolate(const rr_iono_snapshot *s,
   rr_iono_metric metric,double lat,double lon,gint64 now,
   unsigned max_age_s,double radius_km,unsigned min_stations,
   rr_iono_estimate *est) {
   if (est)memset(est,0,sizeof(*est));
   if (!s || !s->stations || !est || metric<0 || metric>=RR_IONO_COUNT ||
       !isfinite(lat) || lat< -90 || lat>90 || !isfinite(lon) ||
       lon< -180 || lon>180 || now<=0 || !max_age_s ||
       !isfinite(radius_km) || radius_km<1 || radius_km>20000 ||
       min_stations<1 || min_stations>32)return FALSE;
   double sum=0,weights=0,quality=0,nearest=INFINITY;
   unsigned count=0;
   for (guint i=0;i<s->stations->len;i++) {
      const rr_iono_station *st=&g_array_index(s->stations,rr_iono_station,i);
      double v=st->value[metric];
      if (!isfinite(v) || !st->observed_at || st->observed_at>now ||
          now-st->observed_at>(gint64)max_age_s)continue;
      double distance=distance_km(lat,lon,st->latitude,st->longitude);
      if (distance>radius_km)continue;
      double age_factor=1.-(double)(now-st->observed_at)/(double)max_age_s;
      double conf=isfinite(st->confidence)?st->confidence/100.:0.5;
      if (conf<=0)continue;
      /* Cap near-zero distance and prevent stale observations dominating. */
      double weight=(0.1+0.9*age_factor)*conf /
                    pow(fmax(distance,50.),2);
      weights+=weight;
      sum+=v*weight;
      quality+=conf*weight;
      nearest=fmin(nearest,distance);
      count++;
   }
   if (count<min_stations || weights<=0)return FALSE;
   est->value=sum/weights;
   est->contributors=count;
   est->nearest_km=nearest;
   est->confidence=fmin(1.,quality/weights)*
                   fmax(0.,1.-nearest/radius_km)*
                   (count>=3?1.:0.65);
   return TRUE;
}
