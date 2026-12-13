#pragma once
/* What the Matter endpoints 6 to 12 of the Auto curve profiles show and change
 * (docs/AUTO_CURVE.md, "Matter endpoints"): the selectors (Mode Select) and the Away and Night
 * switches (On/Off Plug-in Unit), with their tags and mode labels. Pure: the caller commits the
 * changed state and publishes it. */
#include "autocurve_state.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUTOCURVE_EP_FIRST 6u
#define AUTOCURVE_EP_LAST 12u
/* The Common Number namespace of the semantic tags. */
#define AUTOCURVE_TAG_NAMESPACE 0x07u

typedef enum {
  AUTOCURVE_SEL_HOME,   /* EP6, the day profile at home */
  AUTOCURVE_SEL_NIGHT,  /* EP7, the night profile */
  AUTOCURVE_SEL_AWAY,   /* EP10, the day profile while away */
  AUTOCURVE_SEL_GAMMA,  /* EP11, the Custom gamma index */
  AUTOCURVE_SEL_OFFSET, /* EP12, the Custom offset index */
  AUTOCURVE_SEL_NONE,
} autocurve_selector_t;

/* The selector on an endpoint, or AUTOCURVE_SEL_NONE. */
autocurve_selector_t autocurve_selector_at(uint16_t ep);
/* The switch on an endpoint (EP8 Away, EP9 Night); false for any other endpoint. */
bool autocurve_switch_at(uint16_t ep, autocurve_context_t *which);
/* The name of an endpoint (Mode Select's Description; the switches have none) and its tag. */
const char *autocurve_endpoint_name(uint16_t ep);
uint8_t autocurve_tag_number(uint16_t ep);
const char *autocurve_tag_label(uint16_t ep);

uint8_t autocurve_selector_count(autocurve_selector_t sel);
/* The label of a mode, or NULL outside the selector's table. */
const char *autocurve_mode_label(autocurve_selector_t sel, uint8_t mode);
uint8_t autocurve_selector_value(const autocurve_state_t *state, autocurve_selector_t sel);
/* Sets the selector and gives each set whose snapshot changed a new revision. False outside the
 * table, with the state unchanged. `*changed`: whether the value differs from the one before. */
bool autocurve_selector_apply(autocurve_state_t *state, autocurve_selector_t sel, uint8_t mode,
                              bool *changed);

bool autocurve_switch_value(const autocurve_state_t *state, autocurve_context_t which);
/* Sets a switch with its time mark and revises the sets. Returns whether the value changed;
 * nothing happens when it did not. */
bool autocurve_switch_apply(autocurve_state_t *state, autocurve_context_t which, bool on,
                            uint64_t mark);
/* StartUpOnOff: AUTOCURVE_POLICY_NULL, 0 off, 1 on, 2 toggle. */
uint8_t autocurve_policy_value(const autocurve_state_t *state, autocurve_context_t which);
/* False for any other value, with the state unchanged. */
bool autocurve_policy_apply(autocurve_state_t *state, autocurve_context_t which, uint8_t policy);

/* The policies at boot (autocurve_startup) and the revision they need, unless the boot follows
 * the OTA whose target the one-time key names (`skip_key`, empty or NULL when absent) and that
 * is the image running (`running`). Returns a mask of the switches changed. */
unsigned autocurve_boot_policies(autocurve_state_t *state, const char *skip_key,
                                 const char *running);

#ifdef __cplusplus
}
#endif
