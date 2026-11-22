// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2018, Pal Zoltan Illes (tbalden) - kcal rgb.
 */

#include <linux/bitops.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_uapi.h>
#include <drm/drm_modeset_lock.h>
#include <drm/msm_drm_pp.h>

#include "sde_crtc.h"
#include "sde_connector.h"
#include "sde_kcal.h"

static DEFINE_MUTEX(kcal_lock);
static struct sde_kcal kcal_settings = SDE_KCAL_DEFAULTS;
static struct drm_device *kcal_dev;

static void sde_kcal_refresh(struct work_struct *work);
static DECLARE_WORK(kcal_work, sde_kcal_refresh);

struct kcal_parameter {
	u16 *value;
	u16 min;
	u16 max;
};

static int kcal_set(const char *val, const struct kernel_param *kp)
{
	const struct kcal_parameter *param = kp->arg;
	u16 value;
	int ret;

	ret = kstrtou16(val, 0, &value);
	if (ret)
		return ret;
	if (value < param->min || value > param->max)
		return -ERANGE;

	mutex_lock(&kcal_lock);
	if (*param->value != value) {
		*param->value = value;
		kcal_settings.generation++;
		if (kcal_dev)
			schedule_work(&kcal_work);
	}
	mutex_unlock(&kcal_lock);

	return 0;
}

static int kcal_get(char *buffer, const struct kernel_param *kp)
{
	const struct kcal_parameter *param = kp->arg;
	int ret;

	mutex_lock(&kcal_lock);
	ret = scnprintf(buffer, PAGE_SIZE, "%u", *param->value);
	mutex_unlock(&kcal_lock);

	return ret;
}

static const struct kernel_param_ops kcal_param_ops = {
	.set = kcal_set,
	.get = kcal_get,
};

#define KCAL_PARAM(name, minimum, maximum, description) \
	static struct kcal_parameter kcal_##name##_param = { \
		.value = &kcal_settings.name, \
		.min = minimum, .max = maximum, \
	}; \
	module_param_cb(kcal_##name, &kcal_param_ops, \
		&kcal_##name##_param, 0644); \
	__MODULE_PARM_TYPE(kcal_##name, "ushort"); \
	MODULE_PARM_DESC(kcal_##name, description)

KCAL_PARAM(red, 20, 256, "Red gain (20-256, default 256)");
KCAL_PARAM(green, 20, 256, "Green gain (20-256, default 256)");
KCAL_PARAM(blue, 20, 256, "Blue gain (20-256, default 256)");
KCAL_PARAM(hue, 0, 4095, "HSIC hue (0-4095, 0 preserves Android)");
KCAL_PARAM(sat, 0, 65535, "HSIC saturation (0-65535, 255 preserves Android)");
KCAL_PARAM(val, 0, 255, "HSIC value (0-255, 255 preserves Android)");
KCAL_PARAM(cont, 0, 255, "HSIC contrast (0-255, 255 preserves Android)");

void sde_kcal_get(struct sde_kcal *kcal)
{
	mutex_lock(&kcal_lock);
	*kcal = kcal_settings;
	mutex_unlock(&kcal_lock);
}

/* PCC coefficients are signed: 16 bits for constants, 18 for other terms. */
static u32 kcal_scale(u32 value, u16 gain, unsigned int sign_bit)
{
	s64 scaled;

	if (gain == 256)
		return value;

	scaled = (s64)sign_extend32(value, sign_bit) * gain / 256;
	return (u32)scaled & (BIT(sign_bit + 1) - 1);
}

static void kcal_scale_plane(struct drm_msm_pcc_coeff *coeffs,
		u32 *rr, u32 *gg, u32 *bb, u16 gain)
{
	coeffs->c = kcal_scale(coeffs->c, gain, 15);
	coeffs->r = kcal_scale(coeffs->r, gain, 17);
	coeffs->g = kcal_scale(coeffs->g, gain, 17);
	coeffs->b = kcal_scale(coeffs->b, gain, 17);
	coeffs->rg = kcal_scale(coeffs->rg, gain, 17);
	coeffs->rb = kcal_scale(coeffs->rb, gain, 17);
	coeffs->gb = kcal_scale(coeffs->gb, gain, 17);
	coeffs->rgb = kcal_scale(coeffs->rgb, gain, 17);
	*rr = kcal_scale(*rr, gain, 17);
	*gg = kcal_scale(*gg, gain, 17);
	*bb = kcal_scale(*bb, gain, 17);
}

bool sde_kcal_apply_pcc(const struct sde_kcal *kcal,
		const struct drm_msm_pcc *input, struct drm_msm_pcc *output)
{
	if (!sde_kcal_rgb_enabled(kcal))
		return false;

	if (input) {
		*output = *input;
	} else {
		memset(output, 0, sizeof(*output));
		output->r.r = BIT(15);
		output->g.g = BIT(15);
		output->b.b = BIT(15);
	}

	kcal_scale_plane(&output->r, &output->r_rr, &output->r_gg,
		&output->r_bb, kcal->red);
	kcal_scale_plane(&output->g, &output->g_rr, &output->g_gg,
		&output->g_bb, kcal->green);
	kcal_scale_plane(&output->b, &output->b_rr, &output->b_gg,
		&output->b_bb, kcal->blue);

	return true;
}

bool sde_kcal_apply_hsic(const struct sde_kcal *kcal,
		const struct drm_msm_pa_hsic *input,
		struct drm_msm_pa_hsic *output)
{
	if (!sde_kcal_hsic_enabled(kcal))
		return false;

	if (input)
		*output = *input;
	else
		memset(output, 0, sizeof(*output));

	if (kcal->hue) {
		output->hue = kcal->hue;
		output->flags |= PA_HSIC_HUE_ENABLE;
	}
	if (kcal->sat != 255) {
		output->saturation = kcal->sat;
		output->flags |= PA_HSIC_SAT_ENABLE;
	}
	if (kcal->val != 255) {
		output->value = kcal->val;
		output->flags |= PA_HSIC_VAL_ENABLE;
	}
	if (kcal->cont != 255) {
		output->contrast = kcal->cont;
		output->flags |= PA_HSIC_CONT_ENABLE;
	}

	return true;
}

/* Use the normal commit path so clocks, locking and DSPP flushes are handled. */
static void sde_kcal_refresh(struct work_struct *work)
{
	struct drm_modeset_acquire_ctx ctx;
	struct drm_atomic_state *state;
	struct drm_crtc_state *crtc_state;
	struct drm_connector_state *conn_state;
	struct drm_connector *conn;
	struct sde_crtc *sde_crtc;
	struct sde_crtc_state *cstate;
	struct sde_connector_state *conn_cstate;
	struct drm_crtc *crtc;
	struct drm_device *dev;
	bool active;
	int ret = 0, i;

	mutex_lock(&kcal_lock);
	dev = kcal_dev;
	mutex_unlock(&kcal_lock);
	if (!dev)
		return;

	drm_modeset_acquire_init(&ctx, 0);
	state = drm_atomic_state_alloc(dev);
	if (!state) {
		ret = -ENOMEM;
		goto out_ctx;
	}
	state->acquire_ctx = &ctx;
	state->allow_modeset = false;

retry:
	active = false;
	ret = drm_modeset_lock_all_ctx(dev, &ctx);
	if (ret)
		goto out_state;

	drm_for_each_crtc(crtc, dev) {
		if (!crtc->state || !crtc->state->active ||
				to_sde_crtc_state(crtc->state)->cont_splash_populated)
			continue;
		crtc_state = drm_atomic_get_crtc_state(state, crtc);
		if (IS_ERR(crtc_state)) {
			ret = PTR_ERR(crtc_state);
			goto out_state;
		}
		crtc_state->color_mgmt_changed = true;
		/* A color change affects the whole panel, including on PU frames. */
		sde_crtc = to_sde_crtc(crtc);
		cstate = to_sde_crtc_state(crtc_state);
		memset(&cstate->user_roi_list, 0, sizeof(cstate->user_roi_list));
		ret = msm_property_set_dirty(&sde_crtc->property_info,
			&cstate->property_state, CRTC_PROP_ROI_V1);
		if (ret)
			goto out_state;
		ret = drm_atomic_add_affected_planes(state, crtc);
		if (ret)
			goto out_state;
		ret = drm_atomic_add_affected_connectors(state, crtc);
		if (ret)
			goto out_state;
		active = true;
	}
	for_each_new_connector_in_state(state, conn, conn_state, i) {
		conn_cstate = to_sde_connector_state(conn_state);
		memset(&conn_cstate->rois, 0, sizeof(conn_cstate->rois));
		ret = msm_property_set_dirty(&to_sde_connector(conn)->property_info,
			&conn_cstate->property_state, CONNECTOR_PROP_ROI_V1);
		if (ret)
			goto out_state;
	}
	if (active)
		ret = drm_atomic_commit(state);

out_state:
	if (ret == -EDEADLK) {
		drm_atomic_state_clear(state);
		drm_modeset_backoff(&ctx);
		goto retry;
	}
	drm_atomic_state_put(state);
out_ctx:
	drm_modeset_drop_locks(&ctx);
	drm_modeset_acquire_fini(&ctx);
	if (ret && ret != -EBUSY)
		DRM_ERROR("KCAL refresh failed: %d\n", ret);
}

void sde_kcal_init(struct drm_device *dev)
{
	mutex_lock(&kcal_lock);
	kcal_dev = dev;
	mutex_unlock(&kcal_lock);
}

void sde_kcal_destroy(struct drm_device *dev)
{
	mutex_lock(&kcal_lock);
	if (kcal_dev == dev)
		kcal_dev = NULL;
	mutex_unlock(&kcal_lock);
	cancel_work_sync(&kcal_work);
}
