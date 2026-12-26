/* Private names for the P10 candidate's copy of sdm.c (p10_sdm_private.c),
 * used by its copy of pcmdsd.c (p10_pcmdsd_production.c). Every external
 * symbol of sdm.c is renamed, so that sox_ng.c, dither.c and the sdm effect
 * keep using libsox's own sdm.c, with its one guard policy, in every build
 * (a shared libsox does not export sdm_*, which the pcmdsd copy needs). */
#define lsx_sdm_effect_filter_name p10_lsx_sdm_effect_filter_name
#define lsx_sdm_effect_fn p10_lsx_sdm_effect_fn
#define lsx_sdm_filter_selected_name p10_lsx_sdm_filter_selected_name
#define lsx_sdm_filter_valid_for_rate p10_lsx_sdm_filter_valid_for_rate
#define lsx_sdm_set_guard_policy p10_lsx_sdm_set_guard_policy
#define sdm_close p10_sdm_close
#define sdm_drain p10_sdm_drain
#define sdm_init p10_sdm_init
#define sdm_legacy_allocation_bytes p10_sdm_legacy_allocation_bytes
#define sdm_normal_attach_monitor p10_sdm_normal_attach_monitor
#define sdm_normal_decision p10_sdm_normal_decision
#define sdm_normal_init p10_sdm_normal_init
#define sdm_normal_monitor_init p10_sdm_normal_monitor_init
#define sdm_normal_step p10_sdm_normal_step
#define sdm_normal_step_guarded p10_sdm_normal_step_guarded
#define sdm_process p10_sdm_process
#define sdm_profile_coefficients p10_sdm_profile_coefficients
#define sdm_profile_filter_name p10_sdm_profile_filter_name
#define sdm_profile_find p10_sdm_profile_find
#define sdm_profile_id p10_sdm_profile_id
#define sdm_profile_rate p10_sdm_profile_rate
#define sdm_profile_working_rate p10_sdm_profile_working_rate
