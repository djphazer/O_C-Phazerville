#ifndef TEENSY_RESAMPLING_INDEXABLE_FILE_H
#define TEENSY_RESAMPLING_INDEXABLE_FILE_H

#include <Arduino.h>
#include <SD.h>
#include <cstdint>
#include <array>
#include "PlaybackMemory.h"
#include "PlaybackLoadError.h"
#include <algorithm> // to get std::reverse
#include <new>
#include <type_traits>
#include "loop_type.h"


namespace newdigate {


class indexedbuffer 
{
public:
  bool allocate(size_t samples, bool usePSRAM) {
    const size_t bytes = samples * sizeof *buffer;

    if (!usePSRAM && playbackRAM2Available(bytes))
      buffer = static_cast<int16_t*>(malloc(bytes));

    if (!buffer && external_psram_size) {
      buffer = static_cast<int16_t*>(extmem_malloc(bytes));
      bufInPSRAM = buffer != nullptr;
    }

    if (!buffer && usePSRAM && playbackRAM2Available(bytes))
      buffer = static_cast<int16_t*>(malloc(bytes));

    return buffer != nullptr;
  }

  void release() {
    if (buffer) {
      if (bufInPSRAM) extmem_free(buffer);
      else free(buffer);
    }
    buffer = nullptr;
    buffer_size = 0;
    bufInPSRAM = false;
    status = '.';
  }

  ~indexedbuffer() { release(); }

  uint32_t index = 0;
  int16_t buffer_size = 0;
  char status = '.';
  bool bufInPSRAM = false; // true if buffer points to memory allocated in PSRAM
  int16_t* buffer = nullptr;
};


constexpr bool isPowerOf2(size_t value){
    return !(value == 0) && !(value & (value - 1));
}


template<size_t BUFFER_SIZE, size_t MAX_NUM_BUFFERS, class TFile> // BUFFER_SIZE needs to be a power of two
class IndexableFile
{
	enum bufferAction_e {nopBuffer, moveBuffer, reverseBuffer};
public:
	enum {constructed = '.', loaded = 'l', unused = 'u', read = 'r'};
    static_assert(isPowerOf2(BUFFER_SIZE), "BUFFER_SIZE must be a power of 2");
    
    virtual TFile open(const char *filename) = 0;

    static constexpr size_t element_size = sizeof(int16_t);
    size_t buffer_to_index_shift;
	size_t buffer_mask;
	int fails;
	float prevPlaybackRate; // record of playback rate in force on previous reload
	
    IndexableFile(const char*) :
        buffer_to_index_shift(log2(BUFFER_SIZE)),
        buffer_mask(~(BUFFER_SIZE - 1)),
        fails(0),
        prevPlaybackRate(0.0f) {}
  
  
    virtual ~IndexableFile() {
        close();
    }

	
	size_t getBufferSize(void) {return (size_t) fails;}//BUFFER_SIZE; }
	
	size_t getBufferCount(void) {return MAX_NUM_BUFFERS; }
	
	
	/**
	 * Function to reload unused buffer.
	 *
	 * This is executed via EventResponder code from yield(), so
	 * not from interrupt and effectively within the context of the
	 * user sketch.
	 *
	 * The playback rate parameter is used to determine whether
	 * to reload the buffer with data from after the maximum
	 * available (forward playback), or before the minimum
	 * (reverse playback).
	 */
    void triggerReload(float playbackRate, uint32_t position)
    {
        if (_loop_type == looptype_none) {
            if (playbackRate != 0.0f)
                prevPlaybackRate = playbackRate;
            fillWindow(position, prevPlaybackRate >= 0.0f, false, false);
        } else {
            triggerReload(playbackRate);
        }
    }

	void triggerReload(float playbackRate) //!< direction and speed of playback
	{
		float pbr = playbackRate;
		
		// check if pingpong has changed direction since last reload
		if (loop_type::looptype_pingpong == _loop_type
		 && ((playbackRate >= 0.0f && prevPlaybackRate <  0.0f)
		  || (playbackRate <  0.0f && prevPlaybackRate >= 0.0f)))
		{
			// correct timing of buffer reverse vs.
			// next index depends on check using
			// the old direction:
			playbackRate = prevPlaybackRate; // say playback is in old direction
		}
		
		while (_buffer_count != 0 && unused == _buffers[0]->status)
		{
			uint32_t nextIdx = 0;
			bool doLoad = true;
			bufferAction_e bufferAction = moveBuffer;
			
			//getStatus(buf1);
			
			// We expect to use buffers starting at front of vector
			indexedbuffer* reload = _buffers[0]; // point to buffer to re-use

			if (playbackRate >= 0.0f)
			{
				nextIdx = findMaxBuffer()->index + 1; // could wrap, but unlikely...
				switch (_loop_type)
				{
					case loop_type::looptype_none:
						break;
						
					case loop_type::looptype_repeat:
						if (nextIdx > _loop_finish_blocks) 	// trying to go too far...
						{
							/*
							indexedbuffer* nl = _buffers.back();
							int nextLast = nl->index; // get index of previous reload
							*/
							uint32_t nextLast = _buffers[_buffer_count - 1]->index;
							if (nextLast + 1 == nextIdx) 	// haven't looped back already...
								nextIdx = _loop_start_blocks;	// ...go back to start
							else
								nextIdx = nextLast + 1; // ...preload next block
						}
						break;
						
					case loop_type::looptype_pingpong: // forwards, we're pinging
						if (nextIdx > _loop_finish_blocks) 	// trying to go too far...
						{
							bufferAction = nopBuffer;
							if (read == _buffers[_buffer_count - 1]->status)  // last update used last buffer, so...
							{
								bufferAction = reverseBuffer;					// ...reverse the order, start ponging
							}
							doLoad = false;					// ...no load needed
						}
						break;
						
				}
			}
			else
			{
				nextIdx = findMinBuffer()->index;	// might well be 0
				switch (_loop_type)
				{
					case loop_type::looptype_none:
                        if (nextIdx == 0)
                            doLoad = false;
                        else
                            --nextIdx;
                        break;
						
					case loop_type::looptype_repeat:
						if (nextIdx <= _loop_start_blocks) 	// trying to go too far...
						{
							uint32_t nextLast = _buffers[_buffer_count - 1]->index;
							if (nextLast == nextIdx) 	// haven't looped back already...
								nextIdx = _loop_finish_blocks;	// ...go back to loop start (end of file)
							else
								nextIdx = nextLast - 1; // ...preload next block
						}
						break;
						
					case loop_type::looptype_pingpong: // reverse, we're ponging
						if (nextIdx <= _loop_start_blocks) 	// trying to go too far...
						{
							bufferAction = nopBuffer;
							if (read == _buffers[_buffer_count - 1]->status)  // last update used last buffer, so...
							{
								bufferAction = reverseBuffer;					// ...reverse the order, start pinging
							}
							doLoad = false;					// ...no load needed
						}
						break;
						
                }
			}
			nextIdx <<= buffer_to_index_shift;
			
			if (doLoad) {
                // An exact EOF boundary is not a failed SD read.
                if (uint64_t(nextIdx) * element_size >= _file.size())
                    break;
                // Keep the old index and queue position on failure so the
                // next reload can retry the same block.
                if (!loadBuffer(reload, nextIdx))
                    break;
            }

//			if (nopBuffer != bufferAction) // do stuff to buffer ordering
			{
				// Mustn't be interrupted by audio update.
				// A quick vector shuffle won't leave updates
				// disabled for too long, so this is OK.
				bool intEnabled = NVIC_IS_ENABLED(IRQ_SOFTWARE) != 0; 
				AudioNoInterrupts(); // ===============================================
				switch (bufferAction)
				{
					case reverseBuffer: // reverse the order
						std::reverse(_buffers.begin(), _buffers.begin() + _buffer_count);
						prevPlaybackRate = -prevPlaybackRate; // record new playback direction
						break;
						
					case moveBuffer: // move front element to back
						std::rotate(_buffers.begin(), _buffers.begin() + 1, _buffers.begin() + _buffer_count);
						break;
						
					default:
						break;
				}
								
				if (intEnabled)
					AudioInterrupts(); // ===============================================
			}
//			else
	
			if (nopBuffer == bufferAction) // do stuff to buffer ordering
				break; // didn't move buffers so first one will remain in "unused" state
			
			//Serial.printf("Loaded from index %d: %s -> %s\n",nextIdx,buf1,buf2);
		}
		resetStatus(); // reset ready for next update to mark blocks read
		if (0.0f == prevPlaybackRate)
			prevPlaybackRate = pbr;
	}
	
	void resetStatus(void) 
	{
		bool intEnabled = NVIC_IS_ENABLED(IRQ_SOFTWARE) != 0; 
		AudioNoInterrupts(); // ===============================================
		for (size_t n = 0; n < _buffer_count; ++n)
			_buffers[n]->status = _buffers[n]->buffer_size > 0 ? loaded : unused;
		if (intEnabled)
			AudioInterrupts(); // ===============================================
	}
	
	void getStatus(char* buf)
	{
		for (size_t n = 0; n < _buffer_count; ++n)
			*buf++ = _buffers[n]->status;
		*buf=0;
	}

	/**
	 * Find the buffer with the maximum index value.
	 *
	 * If we're playing forwards, this buffer will be the last
	 * to be played, and if we want to do a speculative pre-load
	 * we should probably load (at least) the next block.
	 *
	 * Normally, if we're keeping the loop ends buffered, we
	 * must disregard these as they'll give an unhelpful
	 * return value...
	 *
	 * \return pointer to buffer
	 */
	indexedbuffer* findMaxBuffer(bool includeLoopEnds = false)
	{
		indexedbuffer* rv = _buffers.at(0);
		size_t max = rv->index;
		
		if (includeLoopEnds)
		{
			for (auto* x : _buffers)
			{
				if (!x) break;
				if (x->index > max)
				{
					max = x->index;
					rv = x;
				}
			}
		}
		else
		{
			for (auto* x : _buffers)
			{
				if (!x) break;
				if (x->index > max)
				{
					max = x->index;
					rv = x;
				}
			}
		}	
		
		return rv;
	}

	/**
	 * Find buffer with minimum index value
	 */
	indexedbuffer* findMinBuffer(bool includeLoopEnds = false)
	{
		indexedbuffer* rv = _buffers.at(0);
		size_t min = rv->index;
		
		if (includeLoopEnds)
		{
			for (auto* x : _buffers)
			{
				if (!x) break;
				if (x->index < min)
				{
					min = x->index;
					rv = x;
				}
			}
		}
		else
		{
			for (auto* x : _buffers)
			{
				if (!x) break;
				if (x->index < min)
				{
					min = x->index;
					rv = x;
				}
			}
		}	
		
		return rv;
	}


	indexedbuffer* bufs;
	/**
	 * Load provided buffer with sample data.
	 */
	size_t loadBuffer(indexedbuffer* buf,	//!< buffer to load
					  uint32_t i)				//!< index of first sample
	{		
        // Invalidate the slot before SD I/O.
        bool intEnabled = NVIC_IS_ENABLED(IRQ_SOFTWARE) != 0;
        AudioNoInterrupts();
        buf->buffer_size = 0;
        if (intEnabled) AudioInterrupts();

        if (!buf->buffer) return 0;
        const uint64_t seekPos = uint64_t(i & buffer_mask) * element_size;
        const uint64_t fileSize = _file.size();
        if (seekPos >= fileSize || seekPos > UINT32_MAX) return 0;

        if constexpr (std::is_void<decltype(_file.seek(uint32_t(seekPos)))>::value) {
            _file.seek(uint32_t(seekPos));
        } else if (!_file.seek(uint32_t(seekPos))) {
            return 0;
        }

        const size_t capacity = BUFFER_SIZE * element_size;
        const int bytesRead = _file.read(buf->buffer, capacity);
        const size_t expected = fileSize - seekPos < capacity
            ? size_t(fileSize - seekPos) : capacity;
        if (bytesRead <= 0 || size_t(bytesRead) != expected) return 0;

        intEnabled = NVIC_IS_ENABLED(IRQ_SOFTWARE) != 0;
        AudioNoInterrupts();
        buf->index = i >> buffer_to_index_shift;
        buf->buffer_size = bytesRead;
        buf->status = loaded;
        if (intEnabled) AudioInterrupts();
        return bytesRead;
	}
	
	
    indexedbuffer* addBuffer(bool psram) {
        if (_buffer_count == MAX_NUM_BUFFERS) return nullptr;
        auto* buf = &_buffer_storage[_buffer_count];
        if (!buf->allocate(BUFFER_SIZE, psram)) return nullptr;

        const bool intEnabled = NVIC_IS_ENABLED(IRQ_SOFTWARE) != 0;
        AudioNoInterrupts();
        _buffers[_buffer_count++] = buf;
        if (intEnabled) AudioInterrupts();
        return buf;
    }

    // Retain cached blocks on both sides of the playhead.
    size_t fillWindow(uint32_t position, bool forwards, bool allocate, bool psram)
    {
        const uint64_t words = _file.size() / element_size;
        if (!words || uint64_t(position) >= words) return 0;

        const uint32_t last = (words - 1) >> buffer_to_index_shift;
        const uint32_t center = position >> buffer_to_index_shift;
        const uint32_t desired = last + 1 < MAX_NUM_BUFFERS ? last + 1 : MAX_NUM_BUFFERS;

        // Preserve playback with fewer buffers when RAM2 is tight.
        if (allocate) {
            while (_buffer_count < desired) {
                if (!addBuffer(psram)) break;
            }
        }
        const uint32_t count = _buffer_count < desired ? _buffer_count : desired;
        if (!count) {
            if (allocate) _preloadError = PlaybackLoadError::NoRam;
            return 0;
        }

        const uint32_t behind = (count - 1) / 3;
        const uint32_t left = forwards ? behind : count - 1 - behind;

        uint32_t first = center > left ? center - left : 0;
        if (first > last + 1 - count) first = last + 1 - count;
        const uint32_t end = first + count;

        size_t total = 0;
        for (uint32_t n = 0; n < count; ++n) {
            uint32_t block = n == 0 ? center : first + n - 1;
            if (n && block >= center) ++block;

            indexedbuffer* match = nullptr;
            indexedbuffer* victim = nullptr;

            for (auto* buf : _buffers) {
                if (!buf) break;
                if (buf->buffer_size > 0 && buf->index == block) {
                    match = buf;
                    break;
                }
                if (!buf->buffer_size || buf->index < first || buf->index >= end)
                    victim = buf;
            }

            const size_t valid = match ? size_t(match->buffer_size) :
                victim ? loadBuffer(victim, block << buffer_to_index_shift) : 0;

            if (n == 0 && !valid) return 0;
            total += valid;
        }
        return total;
    }

	/**
	 * Preload buffere.
	 */
	size_t preLoadBuffers(int i, 				//!< first sample number to load
						 bool bufInPSRAM,		//!< true if we want to use PSRAM to buffer audio
						 bool forwards = true) 	//!< true if playback is forwards (at the start)
	{
        _preloadError = PlaybackLoadError::FileIO;
        if (_loop_type == looptype_none) {
            if (i < 0) return 0;
            prevPlaybackRate = forwards ? 1.0f : -1.0f;
            const size_t total = fillWindow(uint32_t(i), forwards, true, bufInPSRAM);
            if (total) _preloadError = PlaybackLoadError::None;
            return total;
        }
        size_t total = 0, loaded;

        for (size_t bufn = 0; bufn < MAX_NUM_BUFFERS; ++bufn) {
            if (i < 0 || uint64_t(uint32_t(i) & buffer_mask) >= _file.size() / element_size)
                break;

            auto* buf = bufn < _buffer_count ? _buffers[bufn] : addBuffer(bufInPSRAM);
            if (!buf) {
                if (!total) _preloadError = PlaybackLoadError::NoRam;
                break;
            }

            loaded = loadBuffer(buf, i);
            if (!loaded) return 0;
            total += loaded;
            if (loaded < BUFFER_SIZE * element_size && forwards) break;

            if (forwards)
                i += BUFFER_SIZE;
            else if (i >= int(BUFFER_SIZE))
                i -= BUFFER_SIZE;
            else
                break;
        }
        if (total) _preloadError = PlaybackLoadError::None;
        return total;
    }
	
	/*
	 Retrieve a single sample from an "indexed file".
	 
	 By using a set of buffers as an in-memory cache, we aim to retrieve from the
	 cache most of the time, and only do a file read on a cache miss.
	 
	 Note that the index is independent of the channel count.
	*/
    PlaybackLoadError getPreloadError() const { return _preloadError; }

	int16_t zero = 0;
    int16_t &operator[](int i) {
        int32_t indexFor_i = i >> buffer_to_index_shift;
        indexedbuffer *match = find_with_index(indexFor_i); // find which buffer has the sample
		
        if (i < 0 || match == nullptr ||
            (i & ~buffer_mask) >= size_t(match->buffer_size) / element_size)
		{
			fails++;
			zero = 0; 		// in case someone wrote to the reference at some point!
			return zero;	// stutter, but don't crash due to reading filesystem under interrupt
        }
		match->status = 'r';
		
        return match->buffer[i & ~buffer_mask];
    }

    void close() {
		// close file if open
        if (_file) {
            _file.close();
        }

        // Release audio data; the fixed buffer descriptors never allocate.
        for (auto* buf : _buffers) {
            if (!buf) break;
            buf->release();
        }
        _buffers.fill(nullptr);
        _buffer_count = 0;
    }
	
	void setLoopType(loop_type l) { _loop_type = l; }
    void setLoopStart(uint32_t l) { _loop_start_blocks = l >> buffer_to_index_shift; }
    void setLoopFinish(uint32_t l) { _loop_finish_blocks = (l ? l - 1 : 0) >> buffer_to_index_shift; }

protected:
    TFile _file;
	
	// we need a copy of the loop parameters in
	// order to pre-load the buffers correctly
    loop_type _loop_type = loop_type::looptype_none;
    uint32_t _loop_start_blocks = 0;
    uint32_t _loop_finish_blocks = 0;
	
    // Fixed buffer descriptors and playback order; no vector heap allocation.
    std::array<indexedbuffer, MAX_NUM_BUFFERS> _buffer_storage{};
    std::array<indexedbuffer*, MAX_NUM_BUFFERS> _buffers{};
    size_t _buffer_count = 0;
    PlaybackLoadError _preloadError = PlaybackLoadError::FileIO;

	// search vector of buffers for the one with a 
	// specific sample (set) in it.
	// return pointer to correct indexedbuffer, or nullptr if not buffered
    indexedbuffer* find_with_index(uint32_t i) {
        for (auto* x : _buffers) {
            if (!x) break;
            if (x->index == i && x->buffer_size > 0) {
                return x;
            }
			if (read != x->status)
				x->status = unused;
        }
        return nullptr;
    }
};

}



#endif 
