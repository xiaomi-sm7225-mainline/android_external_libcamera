/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Copyright (C) 2021, Google Inc.
 *
 * Post Processor using libyuv
 */

#include "post_processor_yuv.h"

#include <libyuv/convert_from_argb.h>
#include <libyuv/scale.h>
#include <libyuv/scale_argb.h>

#include <hardware/gralloc.h>
#include <ui/GraphicBufferMapper.h>
#include <ui/Rect.h>

#include <libcamera/base/log.h>

#include <libcamera/formats.h>
#include <libcamera/geometry.h>
#include <libcamera/pixel_format.h>

#include "libcamera/internal/formats.h"
#include "libcamera/internal/mapped_framebuffer.h"

using namespace libcamera;

LOG_DEFINE_CATEGORY(YUV)

int PostProcessorYuv::configure(const StreamConfiguration &inCfg,
				const StreamConfiguration &outCfg)
{
	rgbSource_ = inCfg.pixelFormat == formats::XBGR8888 &&
		     outCfg.pixelFormat == formats::NV12;
	if (rgbSource_) {
		if (inCfg.size < outCfg.size) {
			LOG(YUV, Error) << "Up-scaling is not supported";
			return -EINVAL;
		}

		/* Keep the field of view of the output with a centred crop. */
		sourceSize_ = inCfg.size.boundedToAspectRatio(outCfg.size)
					.alignedDownTo(2, 2);
		sourceOffset_ = ((inCfg.size.height - sourceSize_.height) / 2 & ~1u) * inCfg.stride +
				((inCfg.size.width - sourceSize_.width) / 2 & ~1u) * 4;
		sourceStride_[0] = inCfg.stride;
		destinationSize_ = outCfg.size;
		if (sourceSize_ != destinationSize_)
			scaled_.resize(destinationSize_.width * destinationSize_.height * 4);
		return 0;
	}

	if (inCfg.pixelFormat != outCfg.pixelFormat) {
		LOG(YUV, Error) << "Pixel format conversion is not supported"
				<< " (from " << inCfg.pixelFormat
				<< " to " << outCfg.pixelFormat << ")";
		return -EINVAL;
	}

	if (inCfg.size < outCfg.size) {
		LOG(YUV, Error) << "Up-scaling is not supported"
				<< " (from " << inCfg.size
				<< " to " << outCfg.size << ")";
		return -EINVAL;
	}

	if (inCfg.pixelFormat != formats::NV12) {
		LOG(YUV, Error) << "Unsupported format " << inCfg.pixelFormat
				<< " (only NV12 is supported)";
		return -EINVAL;
	}

	calculateLengths(inCfg, outCfg);
	return 0;
}

void PostProcessorYuv::process(Camera3RequestDescriptor::StreamBuffer *streamBuffer)
{
	if (rgbSource_) {
		processRgb(streamBuffer);
		return;
	}

	const FrameBuffer &source = *streamBuffer->srcBuffer;
	CameraBuffer *destination = streamBuffer->dstBuffer.get();

	if (!isValidBuffers(source, *destination)) {
		processComplete.emit(streamBuffer, PostProcessor::Status::Error);
		return;
	}

	const MappedFrameBuffer sourceMapped(&source, MappedFrameBuffer::MapFlag::Read);
	if (!sourceMapped.isValid()) {
		LOG(YUV, Error) << "Failed to mmap camera frame buffer";
		processComplete.emit(streamBuffer, PostProcessor::Status::Error);
		return;
	}

	int ret = libyuv::NV12Scale(sourceMapped.planes()[0].data(),
				    sourceStride_[0],
				    sourceMapped.planes()[1].data(),
				    sourceStride_[1],
				    sourceSize_.width, sourceSize_.height,
				    destination->plane(0).data(),
				    destinationStride_[0],
				    destination->plane(1).data(),
				    destinationStride_[1],
				    destinationSize_.width,
				    destinationSize_.height,
				    libyuv::FilterMode::kFilterBilinear);
	if (ret) {
		LOG(YUV, Error) << "Failed NV12 scaling: " << ret;
		processComplete.emit(streamBuffer, PostProcessor::Status::Error);
		return;
	}

	processComplete.emit(streamBuffer, PostProcessor::Status::Success);
}

/*
 * Convert (and downscale) the RGB source into the destination gralloc buffer,
 * whose plane layout is only known to the mapper.
 */
void PostProcessorYuv::processRgb(Camera3RequestDescriptor::StreamBuffer *streamBuffer)
{
	const MappedFrameBuffer source(streamBuffer->srcBuffer,
				       MappedFrameBuffer::MapFlag::Read);
	if (!source.isValid()) {
		LOG(YUV, Error) << "Failed to mmap camera frame buffer";
		processComplete.emit(streamBuffer, PostProcessor::Status::Error);
		return;
	}

	const uint8_t *rgb = source.planes()[0].data() + sourceOffset_;
	int rgbStride = sourceStride_[0];
	const int width = destinationSize_.width;
	const int height = destinationSize_.height;

	if (sourceSize_ != destinationSize_) {
		libyuv::ARGBScale(rgb, rgbStride,
				  sourceSize_.width, sourceSize_.height,
				  scaled_.data(), width * 4, width, height,
				  libyuv::FilterMode::kFilterBilinear);
		rgb = scaled_.data();
		rgbStride = width * 4;
	}

	android::GraphicBufferMapper &mapper = android::GraphicBufferMapper::get();
	android_ycbcr ycbcr = {};
	android::status_t status =
		mapper.lockYCbCr(*streamBuffer->camera3Buffer,
				 GRALLOC_USAGE_SW_WRITE_OFTEN,
				 android::Rect(width, height), &ycbcr);
	if (status != android::OK || ycbcr.chroma_step != 2) {
		LOG(YUV, Error) << "Failed to lock the destination buffer: "
				<< status << ", chroma step " << ycbcr.chroma_step;
		if (status == android::OK)
			mapper.unlock(*streamBuffer->camera3Buffer);
		processComplete.emit(streamBuffer, PostProcessor::Status::Error);
		return;
	}

	uint8_t *y = static_cast<uint8_t *>(ycbcr.y);
	uint8_t *cb = static_cast<uint8_t *>(ycbcr.cb);
	uint8_t *cr = static_cast<uint8_t *>(ycbcr.cr);
	int ret;
	if (cb < cr)
		ret = libyuv::ABGRToNV12(rgb, rgbStride, y, ycbcr.ystride,
					 cb, ycbcr.cstride, width, height);
	else
		ret = libyuv::ABGRToNV21(rgb, rgbStride, y, ycbcr.ystride,
					 cr, ycbcr.cstride, width, height);

	mapper.unlock(*streamBuffer->camera3Buffer);

	processComplete.emit(streamBuffer, ret ? PostProcessor::Status::Error
					       : PostProcessor::Status::Success);
}

bool PostProcessorYuv::isValidBuffers(const FrameBuffer &source,
				      const CameraBuffer &destination) const
{
	if (source.planes().size() != 2) {
		LOG(YUV, Error) << "Invalid number of source planes: "
				<< source.planes().size();
		return false;
	}
	if (destination.numPlanes() != 2) {
		LOG(YUV, Error) << "Invalid number of destination planes: "
				<< destination.numPlanes();
		return false;
	}

	if (source.planes()[0].length < sourceLength_[0] ||
	    source.planes()[1].length < sourceLength_[1]) {
		LOG(YUV, Error)
			<< "The source planes lengths are too small, actual size: {"
			<< source.planes()[0].length << ", "
			<< source.planes()[1].length
			<< "}, expected size: {"
			<< sourceLength_[0] << ", "
			<< sourceLength_[1] << "}";
		return false;
	}
	if (destination.plane(0).size() < destinationLength_[0] ||
	    destination.plane(1).size() < destinationLength_[1]) {
		LOG(YUV, Error)
			<< "The destination planes lengths are too small, actual size: {"
			<< destination.plane(0).size() << ", "
			<< destination.plane(1).size()
			<< "}, expected size: {"
			<< sourceLength_[0] << ", "
			<< sourceLength_[1] << "}";
		return false;
	}

	return true;
}

void PostProcessorYuv::calculateLengths(const StreamConfiguration &inCfg,
					const StreamConfiguration &outCfg)
{
	sourceSize_ = inCfg.size;
	destinationSize_ = outCfg.size;

	const PixelFormatInfo &nv12Info = PixelFormatInfo::info(formats::NV12);
	for (unsigned int i = 0; i < 2; i++) {
		sourceStride_[i] = inCfg.stride;
		destinationStride_[i] = nv12Info.stride(destinationSize_.width, i, 1);

		sourceLength_[i] = nv12Info.planeSize(sourceSize_.height, i,
						      sourceStride_[i]);
		destinationLength_[i] = nv12Info.planeSize(destinationSize_.height, i,
							   destinationStride_[i]);
	}
}
