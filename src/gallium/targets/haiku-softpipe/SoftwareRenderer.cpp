/*
 * Copyright 2006-2012, Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Jérôme Duval, korli@users.berlios.de
 *		Philippe Houdoin, philippe.houdoin@free.fr
 *		Artur Wyszynski, harakash@gmail.com
 *		Alexander von Gluck IV, kallisti5@unixzen.com
 */


#include "SoftwareRenderer.h"

#include <Autolock.h>
#include <interface/DirectWindowPrivate.h>
#include <interface/ColorConversion.h>
#include <GraphicsDefs.h>
#include <Screen.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <new>

#ifdef CROCUS_HAIKU
#include <common/intel_valleyview/RenderProtocol.h>
#include <sys/ioctl.h>
#endif

#ifdef DEBUG
#	define TRACE(x...) printf("SoftwareRenderer: " x)
#	define CALLED() TRACE("CALLED: %s\n", __PRETTY_FUNCTION__)
#else
#	define TRACE(x...)
#	define CALLED()
#endif
#define ERROR(x...)	printf("SoftwareRenderer: " x)


extern const char* color_space_name(color_space space);

static uint64 sNextPresentStreamId;


extern "C" _EXPORT BGLRenderer*
instantiate_gl_renderer(BGLView *view, ulong opts)
{
	SoftwareRenderer* renderer = new(std::nothrow) SoftwareRenderer(view, opts);
#ifdef CROCUS_HAIKU
	if (renderer != NULL && renderer->IsValid())
		return renderer;
	delete renderer;

	typedef BGLRenderer* (*InstantiateRenderer)(BGLView*, ulong);
	static image_id image = -1;
	static InstantiateRenderer instantiate = NULL;
	if (instantiate == NULL) {
		image = load_add_on("/boot/system/add-ons/opengl/Software Pipe");
		if (image >= B_OK) {
			if (get_image_symbol(image, "instantiate_gl_renderer",
					B_SYMBOL_TYPE_TEXT,
					reinterpret_cast<void**>(&instantiate)) != B_OK) {
				instantiate = NULL;
			}
		}
	}
	return instantiate != NULL ? instantiate(view, opts) : NULL;
#else
	return renderer;
#endif
}

struct RasBuffer
{
	int32 width, height, stride;
	int32 orgX, orgY;
	void *colors;
	color_space pixel_format;
	int32 pixel_size;	

	RasBuffer(int32 width, int32 height, int32 stride, int32 orgX, int32 orgY, void *colors):
		width(width), height(height), stride(stride), orgX(orgX), orgY(orgY), colors(colors)
	{}

	RasBuffer(BBitmap *bmp)
	{
		width  = bmp->Bounds().IntegerWidth()  + 1;
		height = bmp->Bounds().IntegerHeight() + 1;
		stride = bmp->BytesPerRow();
		orgX   = 0;
		orgY   = 0;
		pixel_format = bmp->ColorSpace();
		pixel_size = stride / width;
		colors = bmp->Bits();
	}

	RasBuffer(direct_buffer_info *info)
	{
		width  = 0x7fffffff;
		height = 0x7fffffff;
		stride = info->bytes_per_row;
		orgX   = 0;
		orgY   = 0;
		pixel_format = info->pixel_format;
		pixel_size = info->bits_per_pixel / 8;
		colors = info->bits;
	}

	void ClipSize(int32 x, int32 y, int32 w, int32 h)
	{
		if (x < 0) {w += x; x = 0;}
		if (y < 0) {h += y; y = 0;}
		if (x + w > width) {w = width  - x;}
		if (y + h > height) {h = height - y;}
		if ((w > 0) && (h > 0)) {
			colors += (y * stride) + (x * pixel_size);
			width  = w;
			height = h;
		} else {
			width = 0; height = 0; colors = NULL;
		}
		if (x + orgX > 0) {orgX += x;} else {orgX = 0;}
		if (y + orgY > 0) {orgY += y;} else {orgY = 0;}
	}

	void ClipRect(int32 l, int32 t, int32 r, int32 b)
	{
		ClipSize(l, t, r - l, b - t);
	}

	void Shift(int32 dx, int32 dy)
	{
		orgX += dx;
		orgY += dy;
	}

	void Blit(RasBuffer src)
	{
		RasBuffer dst = *this;
		int32 x, y;
		x = src.orgX - orgX;
		y = src.orgY - orgY;
		dst.ClipSize(x, y, src.width, src.height);
		src.ClipSize(-x, -y, width, height);
		for (; dst.height > 0; dst.height--) {
			if (src.pixel_format == dst.pixel_format) {
				memcpy(dst.colors, src.colors, src.width * src.pixel_size);
			} else {
				BPrivate::ConvertBits(src.colors, dst.colors, src.stride, dst.stride,
					src.stride, dst.stride, src.pixel_format, dst.pixel_format, src.width, 1);
			}
			dst.colors += dst.stride;
			src.colors += src.stride;
		}
	}
};

SoftwareRenderer::SoftwareRenderer(BGLView *view, ulong options)
	:
	BGLRenderer(view, options),
	fContextObj(NULL),
	fContextID(-1),
	fDirectModeEnabled(false),
	fPresentStreamId(__sync_add_and_fetch(&sNextPresentStreamId, 1)),
	fInfo(NULL),
	fInfoLocker("info locker"),
	fOptions(options),
	fColorSpace(B_NO_COLOR_SPACE)
{
	CALLED();

	// Initialize the "Haiku Software GL Pipe"
	time_t beg;
	time_t end;
	beg = time(NULL);
	fContextObj = new GalliumContext(options);
	end = time(NULL);
	TRACE("Haiku Software GL Pipe initialization time: %f.\n",
		difftime(end, beg));
	if (fContextObj == NULL || !fContextObj->IsValid())
		return;

	BRect b = view->Bounds();
	fColorSpace = BScreen(view->Window()).ColorSpace();
	TRACE("%s: Colorspace:\t%s\n", __func__, color_space_name(fColorSpace));

	fWidth = (GLint)b.IntegerWidth();
	fHeight = (GLint)b.IntegerHeight();

	// Initialize the first "Haiku Software GL Pipe" context
	beg = time(NULL);
	fContextID = fContextObj->CreateContext(this);
	end = time(NULL);

	if (fContextID < 0)
		ERROR("%s: There was an error creating the context!\n", __func__);
	else {
		TRACE("%s: Haiku Software GL Pipe context creation time: %f.\n",
			__func__, difftime(end, beg));
	}

	if (!fContextObj->GetCurrentContext())
		LockGL();
}


bool
SoftwareRenderer::IsValid() const
{
	return fContextObj != NULL && fContextObj->IsValid() && fContextID >= 0;
}


SoftwareRenderer::~SoftwareRenderer()
{
	CALLED();

	if (fContextObj)
		delete fContextObj;
}


void
SoftwareRenderer::LockGL()
{
//	CALLED();
	BGLRenderer::LockGL();

	color_space cs = BScreen(GLView()->Window()).ColorSpace();

	{
		BAutolock lock(fInfoLocker);
		if (fDirectModeEnabled && fInfo != NULL) {
			fWidth = fInfo->window_bounds.right - fInfo->window_bounds.left;
			fHeight = fInfo->window_bounds.bottom - fInfo->window_bounds.top;
		}

		fContextObj->Validate(fWidth, fHeight);
		fColorSpace = cs;
	}

	// do not hold fInfoLocker here to avoid deadlock
	fContextObj->SetCurrentContext(true, fContextID);
}


void
SoftwareRenderer::UnlockGL()
{
//	CALLED();
	if ((fOptions & BGL_DOUBLE) == 0) {
		SwapBuffers();
	}
	fContextObj->SetCurrentContext(false, fContextID);
	BGLRenderer::UnlockGL();
}


void
SoftwareRenderer::Display(BBitmap *bitmap, BRect *updateRect)
{
//	CALLED();

	if (!fDirectModeEnabled) {
		// TODO: avoid timeout
		if (GLView()->LockLooperWithTimeout(1000) == B_OK) {
			GLView()->DrawBitmap(bitmap, B_ORIGIN);
#ifdef CROCUS_HAIKU
			GLView()->Sync();
#endif
			GLView()->UnlockLooper();
		}
	} else {
		BAutolock lock(fInfoLocker);
		if (fInfo != NULL) {
			RasBuffer srcBuf(bitmap);
			RasBuffer dstBuf(fInfo);
			for (uint32 i = 0; i < fInfo->clip_list_count; i++) {
				clipping_rect *clip = &fInfo->clip_list[i];
				RasBuffer dstClip = dstBuf;
				dstClip.ClipRect(clip->left, clip->top, clip->right + 1, clip->bottom + 1);
				dstClip.Shift(-fInfo->window_bounds.left, -fInfo->window_bounds.top);
				dstClip.Blit(srcBuf);
			}
		}
	}
}


bool
SoftwareRenderer::DisplayRenderBuffer(int fd, uint32 handle, uint32 offset,
	uint32 width, uint32 height, uint32 stride, uint64* fence)
{
#ifdef CROCUS_HAIKU
	if (fence == NULL)
		return false;
	*fence = valleyview::kInvalidRenderFence;
	if (!fDirectModeEnabled || handle == 0 || width == 0 || height == 0)
		return false;
	BAutolock lock(fInfoLocker);
	if (fInfo == NULL || fInfo->pixel_format != B_RGB32
		|| fInfo->bits_per_pixel != 32
		|| fInfo->clip_list_count == 0
		|| fInfo->clip_list_count > valleyview::kRenderMaxPresentRects) {
		return false;
	}

	valleyview::RenderDirectPresent request = {};
	request.header = valleyview::MakeRenderAbiHeader(sizeof(request));
	request.flags = valleyview::kRenderDirectPresentAsynchronous;
	request.sourceHandle = handle;
	request.sourceOffset = offset;
	request.sourceStride = stride;
	request.sourceWidth = width;
	request.sourceHeight = height;
	request.streamId = fPresentStreamId;
	for (uint32 index = 0; index < fInfo->clip_list_count; index++) {
		const clipping_rect& clip = fInfo->clip_list[index];
		const int32 sourceLeft = clip.left - fInfo->window_bounds.left;
		const int32 sourceTop = clip.top - fInfo->window_bounds.top;
		if (sourceLeft < 0 || sourceTop < 0 || clip.left < 0 || clip.top < 0)
			continue;
		const uint32 clipWidth = clip.right - clip.left + 1;
		const uint32 clipHeight = clip.bottom - clip.top + 1;
		if (clipWidth == 0 || clipHeight == 0
			|| static_cast<uint32>(sourceLeft) + clipWidth > width
			|| static_cast<uint32>(sourceTop) + clipHeight > height)
			continue;
		valleyview::RenderPresentRect& rect
			= request.rects[request.rectCount++];
		rect.sourceLeft = sourceLeft;
		rect.sourceTop = sourceTop;
		rect.destinationLeft = clip.left;
		rect.destinationTop = clip.top;
		rect.width = clipWidth - 1;
		rect.height = clipHeight - 1;
	}
	if (request.rectCount == 0)
		return false;
	uint32 burstCount = 1;
	const char* burst = getenv("VALLEYVIEW_GPU_PRESENT_BURST");
	if (burst != NULL) {
		char* end;
		const unsigned long parsed = strtoul(burst, &end, 10);
		if (*end == '\0' && parsed >= 1 && parsed <= 16)
			burstCount = static_cast<uint32>(parsed);
	}
	status_t ioctlStatuses[16] = {};
	int32 requestStatuses[16] = {};
	uint64 fences[16] = {};
	uint64 enqueueTimes[16] = {};
	bool success = true;
	for (uint32 index = 0; index < burstCount; index++) {
		ioctlStatuses[index] = ioctl(fd,
			valleyview::kRenderDirectPresent, &request, sizeof(request));
		requestStatuses[index] = request.status;
		fences[index] = request.fence;
		enqueueTimes[index] = request.elapsedUs;
		if (ioctlStatuses[index] != B_OK || request.status != B_OK
			|| request.fence == valleyview::kInvalidRenderFence) {
			success = false;
			burstCount = index + 1;
			break;
		}
	}
	if (getenv("VALLEYVIEW_GPU_DEBUG") != NULL) {
		for (uint32 index = 0; index < burstCount; index++) {
			fprintf(stderr, "crocus_direct_ioctl burst=%" B_PRIu32
				"/%" B_PRIu32 " rects=%" B_PRIu32
				" ioctl=%" B_PRId32 " status=%" B_PRId32
				" fence=%" B_PRIu64 " enqueue_us=%" B_PRIu64 "\n",
				index + 1, burstCount, request.rectCount,
				ioctlStatuses[index], requestStatuses[index], fences[index],
				enqueueTimes[index]);
		}
	}
	if (!success)
		return false;
	*fence = fences[burstCount - 1];
	return true;
#else
	(void)fd;
	(void)handle;
	(void)offset;
	(void)width;
	(void)height;
	(void)stride;
	(void)fence;
	return false;
#endif
}


void
SoftwareRenderer::SwapBuffers(bool vsync)
{
	BScreen screen(GLView()->Window());
	fContextObj->SwapBuffers(fContextID);
	fContextObj->Validate(fWidth, fHeight);
	if (vsync)
		screen.WaitForRetrace();
}

void
SoftwareRenderer::Draw(BRect updateRect)
{
//	CALLED();
	fContextObj->Draw(fContextID, updateRect);
}


status_t
SoftwareRenderer::CopyPixelsOut(BPoint location, BBitmap *bitmap)
{
	CALLED();

	// TODO: implement
	return B_ERROR;
}


status_t
SoftwareRenderer::CopyPixelsIn(BBitmap *bitmap, BPoint location)
{
	CALLED();

	// TODO: implement
	return B_ERROR;
}


void
SoftwareRenderer::EnableDirectMode(bool enabled)
{
	fDirectModeEnabled = enabled;
}


void
SoftwareRenderer::DirectConnected(direct_buffer_info *info)
{
//	CALLED();
	BAutolock lock(fInfoLocker);
	if (info) {
		if (!fInfo) {
			fInfo = (direct_buffer_info *)calloc(1,
				DIRECT_BUFFER_INFO_AREA_SIZE);
		}
		memcpy(fInfo, info, DIRECT_BUFFER_INFO_AREA_SIZE);
	} else if (fInfo) {
		free(fInfo);
		fInfo = NULL;
	}
}


void
SoftwareRenderer::FrameResized(float width, float height)
{
	TRACE("%s: %f x %f\n", __func__, width, height);

	BAutolock lock(fInfoLocker);
	fWidth = (GLuint)width;
	fHeight = (GLuint)height;
}
