/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SDE_KCAL_H_
#define _SDE_KCAL_H_

#include <linux/types.h>

struct drm_device;
struct drm_msm_pcc;
struct drm_msm_pa_hsic;

struct sde_kcal {
	u16 red;
	u16 green;
	u16 blue;
	u16 hue;
	u16 sat;
	u16 val;
	u16 cont;
	u64 generation;
};

#define SDE_KCAL_DEFAULTS { \
	.red = 256, .green = 256, .blue = 256, \
	.hue = 0, .sat = 255, .val = 255, .cont = 255, \
}

static inline bool sde_kcal_rgb_enabled(const struct sde_kcal *kcal)
{
	return kcal->red != 256 || kcal->green != 256 || kcal->blue != 256;
}

static inline bool sde_kcal_hsic_enabled(const struct sde_kcal *kcal)
{
	return kcal->hue || kcal->sat != 255 || kcal->val != 255 ||
		kcal->cont != 255;
}

static inline bool sde_kcal_equal(const struct sde_kcal *a,
		const struct sde_kcal *b)
{
	return a->red == b->red && a->green == b->green && a->blue == b->blue &&
		a->hue == b->hue && a->sat == b->sat && a->val == b->val &&
		a->cont == b->cont && a->generation == b->generation;
}

void sde_kcal_init(struct drm_device *dev);
void sde_kcal_destroy(struct drm_device *dev);
void sde_kcal_get(struct sde_kcal *kcal);
bool sde_kcal_apply_pcc(const struct sde_kcal *kcal,
		const struct drm_msm_pcc *input, struct drm_msm_pcc *output);
bool sde_kcal_apply_hsic(const struct sde_kcal *kcal,
		const struct drm_msm_pa_hsic *input,
		struct drm_msm_pa_hsic *output);

#endif /* _SDE_KCAL_H_ */
