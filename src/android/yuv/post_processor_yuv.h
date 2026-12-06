/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Copyright (C) 2021, Google Inc.
 *
 * Post Processor using libyuv
 */

#pragma once

#include "../post_processor.h"

#include <vector>

#include <libcamera/geometry.h>

#include "libcamera/internal/mapped_framebuffer.h"

class PostProcessorYuv : public PostProcessor
{
public:
	PostProcessorYuv() = default;

	int configure(const libcamera::StreamConfiguration &incfg,
		      const libcamera::StreamConfiguration &outcfg) override;
	void process(Camera3RequestDescriptor::StreamBuffer *streamBuffer) override;

private:
	void processRgb(Camera3RequestDescriptor::StreamBuffer *streamBuffer);
	bool isValidBuffers(const libcamera::FrameBuffer &source,
			    const CameraBuffer &destination) const;
	void calculateLengths(const libcamera::StreamConfiguration &inCfg,
			      const libcamera::StreamConfiguration &outCfg);

	libcamera::Size sourceSize_;
	libcamera::Size destinationSize_;
	unsigned int sourceLength_[2] = {};
	unsigned int destinationLength_[2] = {};
	unsigned int sourceStride_[2] = {};
	unsigned int destinationStride_[2] = {};

	bool rgbSource_ = false;
	unsigned int sourceOffset_ = 0;
	std::vector<uint8_t> scaled_;
	libcamera::MappedFrameBufferCache sourceMaps_{
		libcamera::MappedFrameBuffer::MapFlag::Read, 16
	};
};
