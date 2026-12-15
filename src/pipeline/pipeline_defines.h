//==========================================================================
// Name:            pipeline_defines.h
//
// Purpose:         Constants shared by the audio pipeline.
// Authors:         Mooneer Salem
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions
// are met:
//
// - Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//
// - Redistributions in binary form must reproduce the above copyright
// notice, this list of conditions and the following disclaimer in the
// documentation and/or other materials provided with the distribution.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
// OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
// EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
// PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
// LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
// NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
//==========================================================================

#ifndef PIPELINE_DEFINES_H
#define PIPELINE_DEFINES_H

#ifndef FRAME_DURATION_MS
#define FRAME_DURATION_MS   20                             // default frame length of 20 mS = 0.02 seconds
#endif // !FRAME_DURATION_MS

#ifndef MS_TO_SEC
#define MS_TO_SEC           1000
#endif // !MS_TO_SEC

// Real-time memory block size
#ifndef CODEC2_REAL_TIME_MEMORY_SIZE
#define CODEC2_REAL_TIME_MEMORY_SIZE (512*1024)
#endif // !CODEC2_REAL_TIME_MEMORY_SIZE

#ifndef FIFO_SIZE
#define FIFO_SIZE           640                            // default fifo size in ms
#endif // !FIFO_SIZE

#endif // PIPELINE_DEFINES_H