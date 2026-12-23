// Copyright (c) 2016 Patrick Dowling
//
// Author: Patrick Dowling (pld@gurkenkiste.com)
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <Arduino.h>
#include "display.h"

weegfx::Graphics graphics;

namespace display {

FrameBuffer<SH1106_128x64_Driver::kFrameSize, 2> frame_buffer;
PagedDisplayDriver<SH1106_128x64_Driver> driver;

void Init() {
  frame_buffer.Init();
#ifndef UOC_SIMULATOR
  driver.Init();
#endif
}

#if defined(GRID_FIRMWARE) && !defined(UOC_SIMULATOR)
void UpdateGrid() {
  using Driver = SH1106_128x64_Driver;
  static size_t cursor = 0;
  if (!frame_buffer.readable()) return;
  Driver::SendChunk(cursor / Driver::kPageSize, cursor % Driver::kPageSize,
                    frame_buffer.readable_frame() + cursor);
  cursor += Driver::kGridChunk;
  if (cursor == Driver::kFrameSize) {
    cursor = 0;
    frame_buffer.read();
  }
}
#endif

void AdjustOffset(uint8_t offset) {
	SH1106_128x64_Driver::AdjustOffset(offset);
}
void SetFlipMode(bool flip180) {
    SH1106_128x64_Driver::SetFlipMode(flip180);
}
void SetContrast(uint8_t contrast) {
#ifndef UOC_SIMULATOR
    SH1106_128x64_Driver::SetContrast(contrast);
#endif
}

};
