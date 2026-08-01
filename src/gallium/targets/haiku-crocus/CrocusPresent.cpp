/*
 * Copyright 2026 The Jidō Renga Authors
 * SPDX-License-Identifier: MIT
 */

#include "sw/hgl/hgl_sw_winsys.h"
#include "crocus/crocus_haiku_winsys.h"

#include <Bitmap.h>

#include <stdio.h>
#include <string.h>

extern "C" bool
crocus_haiku_present_bo(void* contextPrivate, int fd, uint32 handle,
	uint32 offset, uint32 width, uint32 height, uint32 stride, uint64* fence)
{
	if (contextPrivate == NULL)
		return false;
	HGLWinsysContext* context = static_cast<HGLWinsysContext*>(contextPrivate);
	const bool presented = context->DisplayRenderBuffer(fd, handle, offset,
		width, height, stride, fence);
	if (crocus_haiku_debug_enabled()) {
		printf("crocus_direct_present handle=%" B_PRIu32
			" size=%" B_PRIu32 "x%" B_PRIu32 " stride=%" B_PRIu32
			" fence=%" B_PRIu64 " status=%s\n", handle, width, height,
			stride, fence != NULL ? *fence : 0,
			presented ? "queued" : "fallback");
	}
	return presented;
}


extern "C" bool
crocus_haiku_present(void* contextPrivate, const void* data, uint32 width,
	uint32 height, uint32 stride)
{
	if (contextPrivate == NULL || data == NULL || width == 0 || height == 0
		|| stride < width * sizeof(uint32)) {
		return false;
	}

	HGLWinsysContext* context = static_cast<HGLWinsysContext*>(contextPrivate);
	BBitmap bitmap(BRect(0, 0, width - 1, height - 1), B_RGB32);
	if (bitmap.InitCheck() != B_OK)
		return false;
	const uint8* source = static_cast<const uint8*>(data);
	uint8* destination = static_cast<uint8*>(bitmap.Bits());
	for (uint32 row = 0; row < height; row++) {
		memcpy(destination + row * bitmap.BytesPerRow(),
			source + row * stride, width * sizeof(uint32));
	}
	if (crocus_haiku_debug_enabled()) {
		uint64 checksum = 1469598103934665603ull;
		for (uint32 row = 0; row < height; row++) {
			const uint32* pixels
				= reinterpret_cast<const uint32*>(source + row * stride);
			for (uint32 column = 0; column < width; column++) {
				checksum ^= pixels[column];
				checksum *= 1099511628211ull;
			}
		}
		const uint32* first = reinterpret_cast<const uint32*>(source);
		const uint32* middle = reinterpret_cast<const uint32*>(
			source + (height / 2) * stride);
		const uint32* last = reinterpret_cast<const uint32*>(
			source + (height - 1) * stride);
		printf("crocus_present size=%" B_PRIu32 "x%" B_PRIu32
			" stride=%" B_PRIu32 "/%" B_PRId32 " samples=%#08" B_PRIx32
			"/%#08" B_PRIx32 "/%#08" B_PRIx32
			" checksum=%#016" B_PRIx64 "\n",
			width, height, stride, bitmap.BytesPerRow(), first[width / 2],
			middle[width / 2], last[width / 2], checksum);
	}
	context->Display(&bitmap, NULL);
	return true;
}
