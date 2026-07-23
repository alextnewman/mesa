/*
 * Copyright 2026 The Jidō Renga Authors
 * SPDX-License-Identifier: MIT
 */

#include "sw/hgl/hgl_sw_winsys.h"

#include <Bitmap.h>

#include <string.h>

extern "C" bool
crocus_haiku_present(void* contextPrivate, const void* data, uint32 width,
	uint32 height, uint32 stride)
{
	if (contextPrivate == NULL || data == NULL || width == 0 || height == 0
		|| stride < width * sizeof(uint32)) {
		return false;
	}

	HGLWinsysContext* context = static_cast<HGLWinsysContext*>(contextPrivate);
	BBitmap bitmap(BRect(0, 0, width - 1, height - 1), B_RGBA32);
	if (bitmap.InitCheck() != B_OK)
		return false;
	const uint8* source = static_cast<const uint8*>(data);
	uint8* destination = static_cast<uint8*>(bitmap.Bits());
	for (uint32 row = 0; row < height; row++) {
		memcpy(destination + row * bitmap.BytesPerRow(),
			source + row * stride, width * sizeof(uint32));
	}
	context->Display(&bitmap, NULL);
	return true;
}
