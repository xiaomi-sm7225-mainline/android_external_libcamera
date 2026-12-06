/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Copyright (C) 2021, Google Inc.
 *
 * Frame buffer memory mapping support
 */

#pragma once

#include <list>
#include <memory>
#include <span>
#include <stdint.h>
#include <sys/types.h>
#include <vector>

#include <libcamera/base/class.h>
#include <libcamera/base/flags.h>

#include <libcamera/framebuffer.h>

namespace libcamera {

class MappedBuffer
{
public:
	using Plane = std::span<uint8_t>;

	~MappedBuffer();

	MappedBuffer(MappedBuffer &&other);
	MappedBuffer &operator=(MappedBuffer &&other);

	bool isValid() const { return error_ == 0; }
	int error() const { return error_; }
	const std::vector<Plane> &planes() const { return planes_; }

protected:
	MappedBuffer();

	int error_;
	std::vector<Plane> planes_;
	std::vector<Plane> maps_;

private:
	LIBCAMERA_DISABLE_COPY(MappedBuffer)
};

class MappedFrameBuffer : public MappedBuffer
{
public:
	enum class MapFlag {
		Read = 1 << 0,
		Write = 1 << 1,
		ReadWrite = Read | Write,
	};

	using MapFlags = Flags<MapFlag>;

	MappedFrameBuffer(const FrameBuffer *buffer, MapFlags flags);
};

LIBCAMERA_FLAGS_ENABLE_OPERATORS(MappedFrameBuffer::MapFlag)

class MappedFrameBufferCache
{
public:
	MappedFrameBufferCache(MappedFrameBuffer::MapFlags flags,
			       unsigned int maxEntries);

	const MappedFrameBuffer *map(const FrameBuffer *buffer);
	void clear();

private:
	LIBCAMERA_DISABLE_COPY(MappedFrameBufferCache)

	struct PlaneKey {
		dev_t dev;
		ino_t ino;
		unsigned int offset;
		unsigned int length;

		bool operator==(const PlaneKey &other) const = default;
	};

	struct Entry {
		std::vector<PlaneKey> key;
		std::unique_ptr<MappedFrameBuffer> mapped;
	};

	MappedFrameBuffer::MapFlags flags_;
	unsigned int maxEntries_;
	/* Most recently used first */
	std::list<Entry> entries_;
};

} /* namespace libcamera */
