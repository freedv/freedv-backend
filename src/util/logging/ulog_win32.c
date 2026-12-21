//==========================================================================
// Name:            ulog_win32.c
//
// Purpose:         A FILE stream for ulog_event_to_cstr() on Windows, which has no
//                  fmemopen().
// Created:         December 14, 2026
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

#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdint.h>

#include "ulog_win32.h"

FILE *ulog_win32_temp_stream(void)
{
    wchar_t dir[MAX_PATH + 1];
    wchar_t path[MAX_PATH + 1];
    DWORD dirLength = GetTempPathW(MAX_PATH + 1, dir);
    if (dirLength == 0 || dirLength > MAX_PATH)
    {
        return NULL;
    }
    if (GetTempFileNameW(dir, L"ulg", 0, path) == 0)
    {
        return NULL;
    }

    // Opened over the (empty) file GetTempFileNameW() created, which then
    // goes when the handle is closed, through fclose().
    HANDLE file = CreateFileW(
        path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (file == INVALID_HANDLE_VALUE)
    {
        DeleteFileW(path);
        return NULL;
    }

    int fd = _open_osfhandle((intptr_t)file, _O_RDWR | _O_BINARY);
    if (fd == -1)
    {
        CloseHandle(file);
        return NULL;
    }

    FILE *stream = _fdopen(fd, "w+b");
    if (stream == NULL)
    {
        _close(fd);
    }
    return stream;
}
