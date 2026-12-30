// SPDX-License-Identifier: GPL-2.0-only
/* Shared RustyRig block descriptor vocabulary.
 * Plugin IDs identify implementations; instance IDs identify graph nodes.
 * Labels are presentation only and MUST NOT be persisted as graph IDs.
 * Registry data is intentionally GTK- and runtime-independent. */
#ifndef LIBRUSTYRIG_BLOCK_REGISTRY_H
#define LIBRUSTYRIG_BLOCK_REGISTRY_H
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <time.h>
#include <librustyaxe/dict.h>
#include <librustyscript/signal.gate.h>

typedef enum {
   RR_BLOCK_AUDIO_DEVICE,
   RR_BLOCK_MIXER,
   RR_BLOCK_RESAMPLER,
   RR_BLOCK_SIGNAL_GENERATOR,
   RR_BLOCK_AUDIO_EFFECT,
   RR_BLOCK_DSP,
   RR_BLOCK_RADIO,
   RR_BLOCK_MODEM,
   RR_BLOCK_CONTROL,
   RR_BLOCK_LOGIC,
   RR_BLOCK_MATH,
   RR_BLOCK_DATA,
   RR_BLOCK_NETWORK,
   RR_BLOCK_INSTRUMENT,
   RR_BLOCK_MIDI_SYNTH,
   RR_BLOCK_STORAGE,
   RR_BLOCK_ROUTING,
   RR_BLOCK_UTILITY,
   RR_BLOCK_CATEGORY_COUNT
} rr_block_category_t;
typedef struct {
   const char *id;       /* stable category token, independent of UI language */
   const char *label;    /* default display label */
} rr_block_category_info_t;
static const rr_block_category_info_t rr_block_categories[] = {
   {"audio.device", "Audio Devices"}, {"audio.mixer", "Mixers"},
   {"audio.resampler", "Resamplers"}, {"generator", "Signal Generators"},
   {"audio.effect", "Audio Effects"}, {"dsp", "DSP"},
   {"radio", "Radio"}, {"modem", "Modems"},
   {"control", "Controls"}, {"logic", "Logic"},
   {"math", "Math"}, {"data", "Data & Streams"},
   {"network", "Network & Transport"}, {"instrument", "Instruments"},
   {"midi", "MIDI & Synth"}, {"storage", "Storage"},
   {"routing", "Routing"}, {"utility", "Utilities"}
};
typedef struct {
   const char *plugin_id;  /* rr-core:*, rr-modems:*, LV2 URI, gr:* */
   const char *label;
   rr_block_category_t category;
   const char *description;
} rr_block_descriptor_t;

/* Headless module socket inventory, analogous to the property provider.
 * The authoritative module owns its accepted signal set, semantic role,
 * direction and stable ID. Host adapters may register the returned contract
 * with rr_audio_graph_port_register_contract; GTK and TUI only inspect it.
 * Contracts and IDs are borrowed for the duration of each callback. */
typedef struct rr_block_pin_descriptor {
   uint32_t socket_id; /* Stable within one module instance. */
   rr_signal_port_contract_t contract;
   const char *label;  /* Presentation only; not a routing key. */
   uint32_t rate_hz;   /* Nonzero only for a single PCM contract. */
   bool allow_mix;
} rr_block_pin_descriptor_t;
typedef bool (*rr_block_pin_visit_fn)(const rr_block_pin_descriptor_t *, void *);
typedef struct {
   bool (*foreach)(void *owner, const char *instance,
                   rr_block_pin_visit_fn visit, void *user);
   bool (*describe)(void *owner, const char *instance,
                    uint32_t socket_id, rr_block_pin_descriptor_t *out);
} rr_block_pin_provider_t;
static inline bool rr_block_pin_descriptor_valid(const rr_block_pin_descriptor_t *pin) {
   if (!pin || !pin->socket_id || !pin->contract.port.id ||
       !*pin->contract.port.id ||
       !rr_signal_contract_types(&pin->contract) ||
       (pin->rate_hz && (pin->rate_hz < 8000 || pin->rate_hz > 192000 ||
         rr_signal_contract_types(&pin->contract) !=
            RR_SIGNAL_TYPE_BIT(RR_SIGNAL_PCM))))
      return false;
   return true;
}

/* Shared typed property contract, extracted from rrserver's existing rig
 * property API. A provider owns its instance state, permissions, persistence
 * and execution thread. The catalog never stores a second copy of values.
 * Enumerate with a visitor: no maximum descriptor count. All strings and
 * snapshots are borrowed for the duration of the provider call/visitor.
 * VAL_PTR and precision pseudo-types must never cross the property API. */
typedef struct rr_property_descriptor {
   const char *name;
   val_type_t type;
   bool readable, writable;
   const char *unit;
   bool has_min, has_max, has_step;
   dict_value_t minimum, maximum, step;
   const char *enum_values; /* space-separated stable string tokens */
   const char *label, *description, *group, *editor;
   bool has_default;
   dict_value_t default_value;
} rr_property_descriptor_t;
typedef bool (*rr_property_iter_fn)(const rr_property_descriptor_t *, void *);
typedef struct rr_property_snapshot {
   val_type_t value_type;
   dict_value_t value;
   bool observed, known, available;
   uint64_t version;
   time_t changed_at;
} rr_property_snapshot_t;
typedef enum rr_control_result {
   RR_CONTROL_OK = 0,
   RR_CONTROL_INVALID,
   RR_CONTROL_NOT_FOUND,
   RR_CONTROL_READ_ONLY,
   RR_CONTROL_TYPE_MISMATCH,
   RR_CONTROL_UNSUPPORTED,
   RR_CONTROL_BACKEND_FAILED,
   RR_CONTROL_PENDING,
} rr_control_result_t;
/* A provider is scoped to one owner (local runtime or authenticated server
 * session). Instance IDs are relative to that owner. A remote provider must
 * enforce the same permissions as its existing native control handler.
 * Pending means submitted, not applied; completion is called at most once
 * by a provider returning PENDING. Input strings must be copied if queued. */
typedef void (*rr_block_property_complete_fn)(rr_control_result_t, void *);
typedef struct {
   bool (*foreach)(void *owner, const char *instance, rr_property_iter_fn visit, void *user);
   bool (*describe)(void *owner, const char *instance, const char *name, rr_property_descriptor_t *out);
   bool (*read)(void *owner, const char *instance, const char *name, rr_property_snapshot_t *out);
   rr_control_result_t (*write)(void *owner, const char *instance, const char *name,
      val_type_t type, const dict_value_t *value, rr_block_property_complete_fn complete, void *user);
   /* Optional atomic multi-property transaction. Provider validates cross-field
    * constraints and authorization before committing; must clone if queued. */
   rr_control_result_t (*configure)(void *owner, const char *instance, const dict *changes,
      rr_block_property_complete_fn complete, void *user);
} rr_block_property_provider_t;

/* Caller owns returned dictionary. Unavailable readable values are omitted;
 * failure to enumerate or copy returns NULL. No lossy type conversions. */
dict *rr_block_properties_get(const rr_block_property_provider_t *provider, void *owner, const char *instance);
rr_control_result_t rr_block_property_validate(const rr_property_descriptor_t *descriptor,
   val_type_t type, const dict_value_t *value);
rr_control_result_t rr_block_property_set(const rr_block_property_provider_t *provider, void *owner,
   const char *instance, const char *name, val_type_t type, const dict_value_t *value,
   rr_block_property_complete_fn complete, void *user);
/* All fields are validated before dispatch. Multi-field changes require
 * configure support; never silently fall back to partial sequential writes. */
rr_control_result_t rr_block_properties_configure(const rr_block_property_provider_t *provider, void *owner,
   const char *instance, const dict *changes, rr_block_property_complete_fn complete, void *user);

/* Dynamic instance property resolver registry. Providers register once per
 * component, not once per block or property. Resolver callbacks decide which
 * live instances they own and supply current owner pointers. Registration
 * tokens must be revoked before unloading a component. A binding is borrowed
 * and must not outlive its provider/owner.
 *
 * This avoids a second values catalog and makes scripts/UI agnostic to
 * block families. Returning false means "not one of my instances".
 */
typedef struct rr_block_property_registration rr_block_property_registration_t;
typedef struct {
   const rr_block_property_provider_t *provider;
   void *owner;
   bool (*can_write)(const char *instance, void *userdata);
   void (*changed)(const char *instance, void *userdata);
   void *userdata;
} rr_block_property_binding_t;
typedef bool (*rr_block_property_resolver_fn)(
   const char *instance, void *userdata, rr_block_property_binding_t *out);
rr_block_property_registration_t *rr_block_property_register(
   rr_block_property_resolver_fn resolver, void *userdata);
void rr_block_property_unregister(rr_block_property_registration_t *registration);
bool rr_block_property_resolve(const char *instance, rr_block_property_binding_t *out);
/* For dispatch, begin keeps registration callbacks alive until end. Each
 * successful begin MUST be balanced with end, including error paths. Other
 * threads unregistering providers block until the access lease is released. */
bool rr_block_property_access_begin(const char *instance, rr_block_property_binding_t *out);
void rr_block_property_access_end(void);

/* Owner is rr_audio_route_document_t*. Changes stage in that document;
 * callers must submit the complete snapshot via the versioned admin path. */
extern const rr_block_property_provider_t rr_audio_route_document_property_provider;

/* Builtin descriptors. The registry describes plugin *types*, never specific
 * instances; missing optional providers can register descriptors later. */
static const rr_block_descriptor_t rr_core_blocks[] = {
   {"rr-core:audio/device.capture", "Audio Capture", RR_BLOCK_AUDIO_DEVICE, "Physical or virtual audio input"},
   {"rr-core:audio/device.playback", "Audio Playback", RR_BLOCK_AUDIO_DEVICE, "Physical or virtual audio output"},
   {"rr-core:audio/mixer.mono", "Mono Mixer", RR_BLOCK_MIXER, "Summing mixer"},
   {"rr-core:audio/mixer.stereo", "Stereo Mixer", RR_BLOCK_MIXER, "Stereo summing mixer"},
   {"rr-core:audio/resampler", "Resampler", RR_BLOCK_RESAMPLER, "Explicit rate conversion"},
   {"rr-core:generator/oscillator", "Oscillator", RR_BLOCK_SIGNAL_GENERATOR, "Audio and I/Q waveforms"},
   {"rr-core:generator/noise", "Noise Generator", RR_BLOCK_SIGNAL_GENERATOR, "Comfort noise and noise sources"},
   {"rr-core:audio/gate", "Noise Gate", RR_BLOCK_AUDIO_EFFECT, "Threshold gate"},
   {"rr-core:audio/squelch", "Squelch", RR_BLOCK_AUDIO_EFFECT, "Audio squelch"},
   {"rr-core:audio/cng", "Comfort Noise Generator", RR_BLOCK_AUDIO_EFFECT, "Squelch-driven comfort noise"},
   {"rr-core:dsp/beep-buster", "Beep Buster", RR_BLOCK_DSP, "Automatic narrowband beep and carrier suppression"},
   {"rr-core:dsp/speech-detector", "Speech Detector", RR_BLOCK_DSP, "Voice activity score and COS decision"},
   {"rr-core:audio/limiter", "Limiter", RR_BLOCK_AUDIO_EFFECT, "Limiter and clipper"},
   {"rr-core:dsp/filter", "Filter", RR_BLOCK_DSP, "Signal filtering"},
   {"rr-core:dsp/iq-splitter", "I/Q Splitter", RR_BLOCK_DSP, "Split complex I/Q into synchronized native-rate I and Q streams"},
   {"rr-core:dsp/iq-combiner", "I/Q Combiner", RR_BLOCK_DSP, "Combine synchronized native-rate I and Q streams into complex I/Q"},
   {"rr-core:dsp/tone-detector", "Tone Detector", RR_BLOCK_DSP, "Detect audio tone"},
   {"rr-core:radio/rig", "Rig", RR_BLOCK_RADIO, "Radio control backend"},
   {"rr-core:radio/sdr", "SDR", RR_BLOCK_RADIO, "Radio receiver"},
   {"rr-core:control/ptt", "PTT", RR_BLOCK_CONTROL, "Push to talk signal"},
   {"rr-core:control/boolean-switch", "Boolean Switch", RR_BLOCK_CONTROL, "Latching or momentary Boolean source"},
   {"rr-core:control/value", "Numeric Value", RR_BLOCK_CONTROL, "Numeric control source"},
   {"rr-core:logic/gate", "Logic Gate", RR_BLOCK_LOGIC, "Boolean combinator"},
   {"rr-core:logic/timer", "Timer", RR_BLOCK_LOGIC, "Timed control event"},
   {"rr-core:routing/trunk", "Trunk Pair", RR_BLOCK_ROUTING, "Cross-page connector"},
   {"rr-core:routing/selector", "Selector", RR_BLOCK_ROUTING, "Multi-input selector"},
   {"rr-core:routing/switch", "Switch", RR_BLOCK_ROUTING, "Input or output switching"},
   {"rr-core:instrument/waterfall", "Waterfall", RR_BLOCK_INSTRUMENT, "Audio or RF waterfall"},
   {"rr-core:instrument/vfo", "VFO", RR_BLOCK_INSTRUMENT, "Frequency control"},
   {"rr-core:instrument/meter", "Meter", RR_BLOCK_INSTRUMENT, "Signal level or value display"},
   {"rr-core:storage/recorder", "Recorder", RR_BLOCK_STORAGE, "PCM recording"},
   {"rr-core:storage/soundboard", "Soundboard", RR_BLOCK_STORAGE, "Audio sample playback"},
   {"rr-core:utility/note", "Note", RR_BLOCK_UTILITY, "Canvas annotation"}
};
static inline const rr_block_category_info_t *rr_block_category_get(rr_block_category_t category) {
   return (unsigned)category < RR_BLOCK_CATEGORY_COUNT ? &rr_block_categories[category] : NULL;
}
static inline size_t rr_block_builtin_count(void) {
   return sizeof(rr_core_blocks) / sizeof(rr_core_blocks[0]);
}
static inline const rr_block_descriptor_t *rr_block_builtin_at(size_t index) {
   return index < rr_block_builtin_count() ? &rr_core_blocks[index] : NULL;
}
static inline const rr_block_descriptor_t *rr_block_builtin_find(const char *plugin_id) {
   if (!plugin_id) return NULL;
   for (size_t i=0; i<rr_block_builtin_count(); ++i)
      if (!strcmp(plugin_id, rr_core_blocks[i].plugin_id)) return &rr_core_blocks[i];
   return NULL;
}
/* Validates stable script/graph instance paths, not external LV2 URIs.
 * Dot-delimited segments are nonempty and contain lowercase ASCII, digits,
 * hyphens or underscores. Deliberately rejects spaces and translated labels. */
static inline bool rr_block_instance_id_valid(const char *id) {
   if (!id || !*id) return false;
   bool segment_start = true;
   for (const unsigned char *p=(const unsigned char *)id; *p; ++p) {
      if (*p == '.') {
         if (segment_start) return false;
         segment_start=true;
         continue;
      }
      if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
            (*p == '_' && !segment_start) || (*p == '-' && !segment_start))) return false;
      segment_start=false;
   }
   return !segment_start;
}
/* Canonical connector segments: input.left, output.right, control.ptt, etc.
 * A port symbol belongs to the block descriptor, never to its display label. */
static inline bool rr_block_port_id_valid(const char *id) {
   return rr_block_instance_id_valid(id);
}
#endif
