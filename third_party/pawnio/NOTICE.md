# PawnIO

PawnIOLib 2.0.0, copyright 2026 namazso, LGPL-2.1-or-later.
The library is built separately from the user-provided [PawnIO source](https://github.com/namazso/PawnIO).
The device definitions in pawnio_um.h retain the original exception.

[PawnIO.Modules 0.2.12](https://github.com/namazso/PawnIO.Modules/releases/tag/0.2.12)
contains AMDFamily17, IntelMSR and Nvidia, copyright 2025–2026 namazso, CapFrameX and Blacktempel.
Unmodified binaries are embedded as resources 7101–7103. The archive SHA-256 is
09698897CE19B92F1043A2E322CFCF0B1FE823E0B576971B178A65244FB0AF9D.
See LICENSE for LGPL 2.1 and [module sources](https://github.com/namazso/PawnIO.Modules/tree/0.2.12).
The driver is not bundled or installed. The application reads temperature sensors only.

## User-mode library and module sources

### PawnIOLib.cpp

~~~
// PawnIOLib - Library and tooling source to be used with PawnIO.
// Copyright (C) 2026  namazso <admin@namazso.eu>
//
// This library is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public
// License as published by the Free Software Foundation; either
// version 2.1 of the License, or (at your option) any later version.
//
// This library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
// Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public
// License along with this library; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA

#include <ntstatus.h>

#define WIN32_NO_STATUS

#include <windows.h>

#include <winternl.h>

#include <limits.h>

#include <malloc.h>

#include <PawnIOLib.h>

#include <pawnio_um.h>

#undef RtlMoveMemory
EXTERN_C NTSYSAPI VOID NTAPI RtlMoveMemory(
  VOID UNALIGNED* Destination,
  CONST VOID UNALIGNED* Source,
  SIZE_T Length
);

typedef enum _EVENT_TYPE {
  NotificationEvent,
  SynchronizationEvent
} EVENT_TYPE;

EXTERN_C NTSYSCALLAPI NTSTATUS NTAPI NtCreateEvent(
  _Out_ PHANDLE EventHandle,
  _In_ ACCESS_MASK DesiredAccess,
  _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
  _In_ EVENT_TYPE EventType,
  _In_ BOOLEAN InitialState
);

static NTSTATUS synchronous_ioctl(
  _In_ HANDLE FileHandle,
  _In_ ULONG IoControlCode,
  _In_opt_ PVOID InputBuffer,
  _In_ ULONG InputBufferLength,
  _Out_opt_ PVOID OutputBuffer,
  _In_ ULONG OutputBufferLength,
  _Out_opt_ PSIZE_T OutputWritten
) {
  HANDLE event = nullptr;

  // Create an event for synchronization
  NTSTATUS status = NtCreateEvent(
    &event,
    EVENT_ALL_ACCESS,
    nullptr,
    NotificationEvent,
    FALSE
  );

  if (!NT_SUCCESS(status))
    return status;

  IO_STATUS_BLOCK iosb{};

  // Call the IoControl function with our event
  status = NtDeviceIoControlFile(
    FileHandle,
    event,
    nullptr,
    nullptr,
    &iosb,
    IoControlCode,
    InputBuffer,
    InputBufferLength,
    OutputBuffer,
    OutputBufferLength
  );

  // If the operation is pending, wait for completion
  if (status == STATUS_PENDING) {
    status = NtWaitForSingleObject(event, FALSE, nullptr);
    if (NT_SUCCESS(status)) {
      // Get the actual result from the IO status block
      status = iosb.Status;
    }
  }

  if (OutputWritten && NT_SUCCESS(status)) {
    *OutputWritten = iosb.Information;
  }

  // Clean up
  NtClose(event);
  return status;
}

static HRESULT nt_to_hresult(NTSTATUS status) {
  if (!NT_SUCCESS(status))
    return HRESULT_FROM_WIN32(RtlNtStatusToDosError(status));
  return S_OK;
}

static BOOL nt_to_win32(NTSTATUS status) {
  if (!NT_SUCCESS(status)) {
    SetLastError(RtlNtStatusToDosError(status));
    return FALSE;
  }
  return TRUE;
}

PAWNIOAPI pawnio_version(PULONG version) {
  return nt_to_hresult(pawnio_version_nt(version));
}

PAWNIOWINAPI pawnio_version_win32(PULONG version) {
  return nt_to_win32(pawnio_version_nt(version));
}

PAWNIONTAPI pawnio_version_nt(PULONG version) {
  *version = 0x00020000; // 2.0.0
  return STATUS_SUCCESS;
}

PAWNIOAPI pawnio_open(PHANDLE handle) {
  return nt_to_hresult(pawnio_open_nt(handle));
}

PAWNIOWINAPI pawnio_open_win32(PHANDLE handle) {
  return nt_to_win32(pawnio_open_nt(handle));
}

PAWNIONTAPI pawnio_open_nt(PHANDLE handle) {
  *handle = nullptr;
  UNICODE_STRING ustr{};
  RtlInitUnicodeString(&ustr, k_device_path);
  OBJECT_ATTRIBUTES attr{};
  attr.Length = sizeof(attr);
  attr.ObjectName = &ustr;
  IO_STATUS_BLOCK iosb{};
  return NtOpenFile(
    handle,
    GENERIC_READ | GENERIC_WRITE,
    &attr,
    &iosb,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
    0
  );
}

PAWNIOAPI pawnio_load(HANDLE handle, const UCHAR* blob, SIZE_T size) {
  return nt_to_hresult(pawnio_load_nt(handle, blob, size));
}

PAWNIOWINAPI pawnio_load_win32(HANDLE handle, const UCHAR* blob, SIZE_T size) {
  return nt_to_win32(pawnio_load_nt(handle, blob, size));
}

PAWNIONTAPI pawnio_load_nt(HANDLE handle, const UCHAR* blob, SIZE_T size) {
  if (size > ULONG_MAX)
    return STATUS_INVALID_PARAMETER;
  return synchronous_ioctl(
    handle,
    IOCTL_PIO_LOAD_BINARY,
    (PVOID)blob,
    (ULONG)size,
    nullptr,
    0,
    nullptr
  );
}

PAWNIOAPI pawnio_execute(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  PSIZE_T return_size
) {
  return nt_to_hresult(pawnio_execute_nt(handle, name, in, in_size, out, out_size, return_size));
}

PAWNIOWINAPI pawnio_execute_win32(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  PSIZE_T return_size
) {
  return nt_to_win32(pawnio_execute_nt(handle, name, in, in_size, out, out_size, return_size));
}

static constexpr auto FN_NAME_LENGTH = 32u;

PAWNIONTAPI pawnio_execute_nt(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  PSIZE_T return_size
) {
  *return_size = 0;
  if ((SIZE_T)lstrlenA(name) >= FN_NAME_LENGTH)
    return STATUS_NAME_TOO_LONG;
  if (in_size > (ULONG_MAX - FN_NAME_LENGTH) / sizeof(*in))
    return STATUS_INVALID_PARAMETER;
  if (out_size > ULONG_MAX / sizeof(*out))
    return STATUS_INVALID_PARAMETER;
  char* p = nullptr;
  HANDLE heap = nullptr;
  void* heapalloc = nullptr;
  const auto allocsize = in_size * sizeof(*in) + FN_NAME_LENGTH;
  if (allocsize > 512) {
    heap = GetProcessHeap();
    heapalloc = HeapAlloc(heap, 0, allocsize);
    p = (char*)heapalloc;
    if (!p)
      return STATUS_NO_MEMORY;
  } else {
    p = (char*)_alloca(allocsize);
  }
  RtlZeroMemory(p, FN_NAME_LENGTH);
  lstrcpynA(p, name, FN_NAME_LENGTH);
  p[FN_NAME_LENGTH - 1] = 0;
  if (in_size)
    RtlMoveMemory(p + 32, in, in_size * sizeof(*in));

  SIZE_T written = 0;
  const auto status = synchronous_ioctl(
    handle,
    IOCTL_PIO_EXECUTE_FN,
    p,
    (ULONG)allocsize,
    out,
    (ULONG)(out_size * sizeof(*out)),
    &written
  );
  if (NT_SUCCESS(status)) {
    *return_size = written / sizeof(*out);
  }
  if (heapalloc)
    HeapFree(heap, 0, p);
  return status;
}

PAWNIOAPI pawnio_execute_async(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  LPOVERLAPPED overlapped
) {
  // Partial recreation of Windows' own DeviceIoControl function

  overlapped->Internal = (ULONG)STATUS_PENDING;

  const auto status = pawnio_execute_async_nt(
    handle,
    name,
    overlapped->hEvent,
    nullptr,
    (ULONG_PTR)overlapped->hEvent & 1 ? nullptr : overlapped,
    &overlapped->Internal,
    in,
    in_size,
    out,
    out_size
  );

  if (!NT_SUCCESS(status)) {
    overlapped->Internal = (ULONG)status;
    overlapped->InternalHigh = 0;
  }

  if (NT_SUCCESS(status) && status != STATUS_PENDING) {
    return S_OK;
  }

  return HRESULT_FROM_WIN32(RtlNtStatusToDosError(status));
}

PAWNIOWINAPI pawnio_execute_async_win32(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  LPOVERLAPPED overlapped
  ) {
  // Partial recreation of Windows' own DeviceIoControl function

  overlapped->Internal = (ULONG)STATUS_PENDING;

  const auto status = pawnio_execute_async_nt(
    handle,
    name,
    overlapped->hEvent,
    nullptr,
    (ULONG_PTR)overlapped->hEvent & 1 ? nullptr : overlapped,
    &overlapped->Internal,
    in,
    in_size,
    out,
    out_size
  );

  if (!NT_SUCCESS(status)) {
    overlapped->Internal = (ULONG)status;
    overlapped->InternalHigh = 0;
  }

  if (NT_SUCCESS(status) && status != STATUS_PENDING) {
    return TRUE;
  }

  // We need to do this for STATUS_PENDING too, even though it isn't an error.
  SetLastError(RtlNtStatusToDosError(status));
  return FALSE;
}

PAWNIONTAPI pawnio_execute_async_nt(
  HANDLE handle,
  PCSTR name,
  HANDLE event,
  PVOID apc,
  PVOID apc_context,
  PVOID io_status_block,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size
) {
  const auto apc_routine = (PIO_APC_ROUTINE)apc;
  const auto iosb = (PIO_STATUS_BLOCK)io_status_block;

  if ((SIZE_T)lstrlenA(name) >= FN_NAME_LENGTH)
    return STATUS_NAME_TOO_LONG;
  if (in_size > (ULONG_MAX - FN_NAME_LENGTH) / sizeof(*in))
    return STATUS_INVALID_PARAMETER;
  if (out_size > ULONG_MAX / sizeof(*out))
    return STATUS_INVALID_PARAMETER;
  char* p = nullptr;
  HANDLE heap = nullptr;
  void* heapalloc = nullptr;
  const auto allocsize = in_size * sizeof(*in) + FN_NAME_LENGTH;
  if (allocsize > 512) {
    heap = GetProcessHeap();
    heapalloc = HeapAlloc(heap, 0, allocsize);
    p = (char*)heapalloc;
    if (!p)
      return STATUS_NO_MEMORY;
  } else {
    p = (char*)_alloca(allocsize);
  }
  RtlZeroMemory(p, FN_NAME_LENGTH);
  lstrcpynA(p, name, FN_NAME_LENGTH);
  p[FN_NAME_LENGTH - 1] = 0;
  if (in_size)
    RtlMoveMemory(p + 32, in, in_size * sizeof(*in));

  const auto status = NtDeviceIoControlFile(
    handle,
    event,
    apc_routine,
    apc_context,
    iosb,
    IOCTL_PIO_EXECUTE_FN,
    p,
    (ULONG)allocsize,
    out,
    (ULONG)(out_size * sizeof(*out))
  );
  // All PawnIO ioctls are buffered, so we're free to free this regardless of the status.
  if (heapalloc)
    HeapFree(heap, 0, p);
  return status;
}

PAWNIOAPI pawnio_close(HANDLE handle) {
  return nt_to_hresult(pawnio_close_nt(handle));
}

PAWNIOWINAPI pawnio_close_win32(HANDLE handle) {
  return nt_to_win32(pawnio_close_nt(handle));
}

PAWNIONTAPI pawnio_close_nt(HANDLE handle) {
  return NtClose(handle);
}

extern "C" BOOL WINAPI DllEntry(HINSTANCE, DWORD, LPVOID) {
  return TRUE;
}

~~~

### PawnIOLib.h

~~~
// PawnIOLib - Library and tooling source to be used with PawnIO.
// Copyright (C) 2026  namazso <admin@namazso.eu>
//
// This library is free software; you can redistribute it and/or
// modify it under the terms of the GNU Lesser General Public
// License as published by the Free Software Foundation; either
// version 2.1 of the License, or (at your option) any later version.
//
// This library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
// Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public
// License along with this library; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA

#ifndef PAWNIOLIB_LIBRARY_H
#define PAWNIOLIB_LIBRARY_H

#ifdef PawnIOLib_EXPORTS
#define PAWNIO_EXPORT __declspec(dllexport)
#else
#define PAWNIO_EXPORT __declspec(dllimport)
#endif

#define PAWNIOAPI    EXTERN_C PAWNIO_EXPORT HRESULT STDAPICALLTYPE
#define PAWNIOWINAPI EXTERN_C PAWNIO_EXPORT BOOL WINAPI
#define PAWNIONTAPI  EXTERN_C PAWNIO_EXPORT NTSTATUS NTAPI

/// Get PawnIOLib version.
///
/// @p version A pointer to a ULONG which receives the version as (major << 16) | (minor << 8) | patch
/// @return A HRESULT.
PAWNIOAPI pawnio_version(PULONG version);
PAWNIOWINAPI pawnio_version_win32(PULONG version);
PAWNIONTAPI pawnio_version_nt(PULONG version);

/// Open a PawnIO executor.
///
/// @p handle A handle to the executor, or NULL.
/// @return A HRESULT.
PAWNIOAPI pawnio_open(PHANDLE handle);
PAWNIOWINAPI pawnio_open_win32(PHANDLE handle);
PAWNIONTAPI pawnio_open_nt(PHANDLE handle);

/// Load a PawnIO blob.
///
/// @p handle Handle from @c pawnio_open.
/// @p blob Blob to load.
/// @p size Size of blob.
/// @return A HRESULT.
PAWNIOAPI pawnio_load(HANDLE handle, const UCHAR* blob, SIZE_T size);
PAWNIOWINAPI pawnio_load_win32(HANDLE handle, const UCHAR* blob, SIZE_T size);
PAWNIONTAPI pawnio_load_nt(HANDLE handle, const UCHAR* blob, SIZE_T size);

/// Executes a function from the loaded blob.
///
/// @p handle Handle from @c pawnio_open.
/// @p name Function name to execute.
/// @p in Input buffer.
/// @p in_size Input buffer count.
/// @p out Output buffer.
/// @p out_size Output buffer count.
/// @p return_size Entries written in out_size.
/// @return A HRESULT.
PAWNIOAPI pawnio_execute(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  PSIZE_T return_size
  );
PAWNIOWINAPI pawnio_execute_win32(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  PSIZE_T return_size
);
PAWNIONTAPI pawnio_execute_nt(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  PSIZE_T return_size
);

/// Asynchronously executes a function from the loaded blob.
///
/// Please see MSDN documentation for @c DeviceIoControl for details on how to use this function. The difference is that
/// the @c overlapped parameter is mandatory and cannot be NULL, and errors are returned as HRESULTs instead of
/// GetLastError.
///
/// @p handle Handle from @c pawnio_open.
/// @p name Function name to execute.
/// @p in Input buffer.
/// @p in_size Input buffer count.
/// @p out Output buffer.
/// @p out_size Output buffer count.
/// @p overlapped Overlapped structure.
/// @return A HRESULT.
PAWNIOAPI pawnio_execute_async(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  LPOVERLAPPED overlapped
  );
PAWNIOWINAPI pawnio_execute_async_win32(
  HANDLE handle,
  PCSTR name,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size,
  LPOVERLAPPED overlapped
);

/// NT version of @c pawnio_execute_async.
///
/// Please see MSDN documentation for @c NtDeviceIoControlFile for details on how to use this function.
///
/// @p handle Handle from @c pawnio_open.
/// @p name Function name to execute.
/// @p event Event to signal when the operation is complete, can be NULL.
/// @p apc APC routine to call when the operation is complete, can be NULL.
/// @p apc_context Context value to pass to the APC routine.
/// @p io_status_block IO status block to receive the result of the operation.
/// @p in Input buffer.
/// @p in_size Input buffer count.
/// @p out Output buffer.
/// @p out_size Output buffer count.
/// @return A NTSTATUS.
PAWNIONTAPI pawnio_execute_async_nt(
  HANDLE handle,
  PCSTR name,
  HANDLE event,
  /* PIO_APC_ROUTINE */ PVOID apc,
  PVOID apc_context,
  /* PIO_STATUS_BLOCK */ PVOID io_status_block,
  const ULONG64* in,
  SIZE_T in_size,
  PULONG64 out,
  SIZE_T out_size
);

/// Close a PawnIO executor.
///
/// @p handle Handle from @c pawnio_open.
/// @return A HRESULT.
PAWNIOAPI pawnio_close(HANDLE handle);
PAWNIOWINAPI pawnio_close_win32(HANDLE handle);
PAWNIONTAPI pawnio_close_nt(HANDLE handle);

#endif //PAWNIOLIB_LIBRARY_H

~~~

### pawnio_um.h

~~~
// PawnIO - Input-output driver
// Copyright (C) 2026  namazso <admin@namazso.eu>
// 
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
// 
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License along
// with this program; if not, write to the Free Software Foundation, Inc.,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
// 
// Linking PawnIO statically or dynamically with other modules is making a
// combined work based on PawnIO. Thus, the terms and conditions of the GNU
// General Public License cover the whole combination.
// 
// In addition, as a special exception, the copyright holders of PawnIO give
// you permission to combine PawnIO program with free software programs or
// libraries that are released under the GNU LGPL and with independent modules
// that communicate with PawnIO solely through the device IO control
// interface. You may copy and distribute such a system following the terms of
// the GNU GPL for PawnIO and the licenses of the other code concerned,
// provided that you include the source code of that other code when and as
// the GNU GPL requires distribution of source code.
// 
// Note that this exception does not include programs that communicate with
// PawnIO over the Pawn interface. This means that all modules loaded into
// PawnIO must be compatible with this licence, including the earlier
// exception clause. We recommend using the GNU Lesser General Public License
// version 2.1 to fulfill this requirement.
// 
// For alternative licensing options, please contact the copyright holder at
// admin@namazso.eu.
// 
// Note that people who make modified versions of PawnIO are not obligated to
// grant this special exception for their modified versions; it is their
// choice whether to do so. The GNU General Public License gives permission
// to release a modified version without this exception; this exception also
// makes it possible to release a modified version which carries forward this
// exception.

#pragma once

constexpr static ULONG k_device_type = 41394;
constexpr static wchar_t k_device_path[] = L"\\Device\\" PAWNIO_NAME;
constexpr static wchar_t k_device_dos_path_DEPRECATED[] = L"\\DosDevices\\" PAWNIO_NAME;

enum : ULONG {
  //IOCTL_PIO_GET_REFCOUNT = CTL_CODE(k_device_type, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS),
  IOCTL_PIO_LOAD_BINARY = CTL_CODE(k_device_type, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS),
  IOCTL_PIO_EXECUTE_FN = CTL_CODE(k_device_type, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS),
  IOCTL_PIO_VERSION = CTL_CODE(k_device_type, 0x861, METHOD_BUFFERED, FILE_ANY_ACCESS)
};

~~~

### AMDFamily17.p

~~~
//  PawnIO Modules - Modules for various hardware to be used with PawnIO.
//  Copyright (C) 2025  namazso <admin@namazso.eu>
//
//  This library is free software; you can redistribute it and/or
//  modify it under the terms of the GNU Lesser General Public
//  License as published by the Free Software Foundation; either
//  version 2.1 of the License, or (at your option) any later version.
//
//  This library is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
//  Lesser General Public License for more detaiNTSTATUS:ls.
//
//  You should have received a copy of the GNU Lesser General Public
//  License along with this library; if not, write to the Free Software
//  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
//
//  SPDX-License-Identifier: LGPL-2.1-or-later

#include <pawnio.inc>

#define MSR_AMD64_PATCH_LEVEL       (0x0000008B)

#define MSR_MCG_CAP                 (0x00000179)
#define MSR_MCG_STATUS              (0x0000017A)
#define MSR_MCG_CTL                 (0x0000017B)

#define MSR_MPERF_RO                (0xC00000E7)
#define MSR_APERF_RO                (0xC00000E8)

#define MSR_AMD64_SMCA_BASE         (0xC0002000)
#define MSR_AMD64_SMCA_END          (0xC00023FF)
#define SMCA_REGS_PER_BANK          (0x10)
#define SMCA_BANK_COUNT_MASK        (0xFF)

#define SMCA_CTL_OFFSET             (0x00)
#define SMCA_STATUS_OFFSET          (0x01)
#define SMCA_ADDR_OFFSET            (0x02)
#define SMCA_MISC0_OFFSET           (0x03)
#define SMCA_CONFIG_OFFSET          (0x04)
#define SMCA_IPID_OFFSET            (0x05)
#define SMCA_SYND_OFFSET            (0x06)
#define SMCA_DESTAT_OFFSET          (0x08)
#define SMCA_DEADDR_OFFSET          (0x09)
#define SMCA_MISC1_OFFSET           (0x0A)
#define SMCA_SYND1_OFFSET           (0x0E)
#define SMCA_SYND2_OFFSET           (0x0F)

#define MSR_K7_EVNTSEL0             (0xC0010000)
#define MSR_K7_PERFCTR0             (0xC0010004)
#define MSR_K7_HWCR                 (0xC0010015)

#define MSR_PSTATE_CURRENT_LIMIT    (0xC0010061)
#define MSR_PSTATE_STATUS           (0xC0010063)
#define MSR_PSTATE_0                (0xC0010064)
#define MSR_PSTATE_1                (0xC0010065)
#define MSR_PSTATE_2                (0xC0010066)
#define MSR_PSTATE_3                (0xC0010067)
#define MSR_PSTATE_4                (0xC0010068)
#define MSR_PSTATE_5                (0xC0010069)
#define MSR_PSTATE_6                (0xC001006A)
#define MSR_PSTATE_7                (0xC001006B)
#define MSR_K10_COFVID_STATUS       (0xC0010071)

#define MSR_PMGT_MISC               (0xC0010292)
#define MSR_HARDWARE_PSTATE_STATUS  (0xC0010293)
#define MSR_CSTATE_CONFIG           (0xC0010296)
#define MSR_PWR_UNIT                (0xC0010299)
#define MSR_CORE_ENERGY_STAT        (0xC001029A)
#define MSR_PKG_ENERGY_STAT         (0xC001029B)

#define MSR_AMD_CPPC_CAP1           (0xC00102B0)
#define MSR_AMD_CPPC_ENABLE         (0xC00102B1)
#define MSR_AMD_CPPC_CAP2           (0xC00102B2)
#define MSR_AMD_CPPC_REQ            (0xC00102B3)
#define MSR_AMD_CPPC_STATUS         (0xC00102B4)

// Load-store / cache / instruction-fetch configuration (AMD PPR, family 17h-1Ah).
// These hold the hardware prefetcher and speculation controls used for CPU tuning.
#define MSR_LS_CFG                  (0xC0011020)
#define MSR_IC_CFG                  (0xC0011021)
#define MSR_DC_CFG                  (0xC0011022)
#define MSR_LS_CFG2                 (0xC001102B)

#define SMN_INDEX_OFFSET	(0x60)
#define SMN_DATA_OFFSET		(0x64)

bool:is_allowed_msr_read(msr) {
    // SMCA dedicates sixteen MSRs to each bank. Restrict access to the
    // architected diagnostic registers of banks reported by MCG_CAP.
    if (msr >= MSR_AMD64_SMCA_BASE && msr <= MSR_AMD64_SMCA_END) {
        new mcg_cap = 0;
        if (!NT_SUCCESS(msr_read(MSR_MCG_CAP, mcg_cap)))
            return false;

        new bank = (msr - MSR_AMD64_SMCA_BASE) / SMCA_REGS_PER_BANK;
        if (bank >= (mcg_cap & SMCA_BANK_COUNT_MASK))
            return false;

        switch (msr & (SMCA_REGS_PER_BANK - 1)) {
            case SMCA_CTL_OFFSET, SMCA_STATUS_OFFSET, SMCA_ADDR_OFFSET,
                 SMCA_MISC0_OFFSET, SMCA_CONFIG_OFFSET, SMCA_IPID_OFFSET,
                 SMCA_SYND_OFFSET, SMCA_DESTAT_OFFSET, SMCA_DEADDR_OFFSET,
                 SMCA_MISC1_OFFSET, SMCA_SYND1_OFFSET, SMCA_SYND2_OFFSET:
                return true;
            default:
                return false;
        }
    }

    switch (msr) {
        case MSR_AMD64_PATCH_LEVEL, MSR_MCG_CAP, MSR_MCG_STATUS, MSR_MCG_CTL,
             MSR_MPERF_RO, MSR_APERF_RO,
             MSR_K7_EVNTSEL0, MSR_K7_PERFCTR0, MSR_K7_HWCR,
             MSR_PSTATE_CURRENT_LIMIT, MSR_PSTATE_STATUS,
             MSR_PSTATE_0, MSR_PSTATE_1, MSR_PSTATE_2, MSR_PSTATE_3,
             MSR_PSTATE_4, MSR_PSTATE_5, MSR_PSTATE_6, MSR_PSTATE_7,
             MSR_K10_COFVID_STATUS,
             MSR_PMGT_MISC, MSR_HARDWARE_PSTATE_STATUS, MSR_CSTATE_CONFIG,
             MSR_PWR_UNIT, MSR_CORE_ENERGY_STAT, MSR_PKG_ENERGY_STAT,
             MSR_AMD_CPPC_CAP1, MSR_AMD_CPPC_ENABLE, MSR_AMD_CPPC_CAP2,
             MSR_AMD_CPPC_REQ, MSR_AMD_CPPC_STATUS,
             MSR_LS_CFG, MSR_IC_CFG, MSR_DC_CFG, MSR_LS_CFG2:
            return true;
        default:
            return false;
    }
    return false;
}

bool:is_allowed_msr_write(msr) {
    switch (msr) {
        case MSR_K7_EVNTSEL0, MSR_K7_PERFCTR0, MSR_K7_HWCR,
             MSR_PSTATE_0, MSR_PSTATE_1, MSR_PSTATE_2, MSR_PSTATE_3,
             MSR_PSTATE_4, MSR_PSTATE_5, MSR_PSTATE_6, MSR_PSTATE_7,
             MSR_PMGT_MISC, MSR_CSTATE_CONFIG, MSR_AMD_CPPC_ENABLE,
             MSR_AMD_CPPC_REQ, MSR_AMD_CPPC_STATUS,
             MSR_LS_CFG, MSR_IC_CFG, MSR_DC_CFG, MSR_LS_CFG2:
            return true;
        default:
            return false;
    }
    return false;
}

/// Read MSR.
///
/// @param in [0] = MSR
/// @param in_size Must be 1
/// @param out [0] = Value read
/// @param out_size Must be 1
/// @return An NTSTATUS
DEFINE_IOCTL_SIZED(ioctl_read_msr, 1, 1) {
    new msr = in[0] & 0xFFFFFFFF;

    if (!is_allowed_msr_read(msr))
        return STATUS_ACCESS_DENIED;
        
    new value = 0;
    new NTSTATUS:status = msr_read(msr, value);

    out[0] = value;

    return status;
}

/// Write MSR.
///
/// @param in [0] = MSR, [1] = Value write
/// @param in_size Must be 2
/// @param out Unused
/// @param out_size Unused
/// @return An NTSTATUS
DEFINE_IOCTL_SIZED(ioctl_write_msr, 2, 0) {
    new msr = in[0] & 0xFFFFFFFF;

    if (!is_allowed_msr_write(msr))
        return STATUS_ACCESS_DENIED;
        
    new NTSTATUS:status = msr_write(msr, in[1]);

    return status;
}

/// Read SMN.
///
/// @param in [0] = Offset
/// @param in_size Must be 1
/// @param out [0] = Value read
/// @param out_size Must be 1
/// @return An NTSTATUS
/// @warning You should acquire the "\BaseNamedObjects\Access_PCI" mutant before calling this
DEFINE_IOCTL_SIZED(ioctl_read_smn, 1, 1) {
    new didvid;
    new NTSTATUS:status = pci_config_read_dword(0, 0, 0, 0, didvid);
    if (!NT_SUCCESS(status))
        return status;
    if ((didvid & 0xFFFF) != 0x1022)
        return STATUS_NOT_SUPPORTED;

    status = pci_config_write_dword(0, 0, 0, SMN_INDEX_OFFSET, in[0]);
    if (!NT_SUCCESS(status))
        return status;
    status = pci_config_read_dword(0, 0, 0, SMN_DATA_OFFSET, out[0]);
    if (!NT_SUCCESS(status))
        return status;
    return status;
}

NTSTATUS:main() {
    if (get_arch() != ARCH_X64)
        return STATUS_NOT_SUPPORTED;

    if (get_cpu_vendor() != CpuVendor_AMD)
        return STATUS_NOT_SUPPORTED;

    new fms = get_cpu_fms();

    new family = cpu_fms_family(fms);
    new model = cpu_fms_model(fms);

    debug_print(''AMDFamily17: family: %x model: %x\n'', family, model);

    if (family < 0x17 || family > 0x1A)
        return STATUS_NOT_SUPPORTED;
    
    return STATUS_SUCCESS;
}

~~~

### IntelMSR.p

~~~
//  PawnIO Modules - Modules for various hardware to be used with PawnIO.
//  Copyright (C) 2025  namazso <admin@namazso.eu>
//
//  This library is free software; you can redistribute it and/or
//  modify it under the terms of the GNU Lesser General Public
//  License as published by the Free Software Foundation; either
//  version 2.1 of the License, or (at your option) any later version.
//
//  This library is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
//  Lesser General Public License for more details.
//
//  You should have received a copy of the GNU Lesser General Public
//  License along with this library; if not, write to the Free Software
//  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
//
//  SPDX-License-Identifier: LGPL-2.1-or-later

#include <pawnio.inc>

#define MSR_IA32_BIOS_SIGN_ID		0x0000008b

#define MSR_IA32_PACKAGE_THERM_STATUS		0x000001b1
#define MSR_IA32_PERF_STATUS		0x00000198
#define MSR_IA32_TEMPERATURE_TARGET	0x000001a2
#define MSR_IA32_THERM_STATUS		0x0000019c

#define MSR_VR_CURRENT_CONFIG		0x00000601
#define MSR_VR_MAILBOX_INTERFACE    0x00000607
#define MSR_VR_MAILBOX_DATA         0x00000608
#define MSR_PKG_POWER_LIMIT		0x00000610
#define MSR_PKG_ENERGY_STATUS		0x00000611
#define MSR_PKG_PERF_STATUS		0x00000613
#define MSR_PKG_POWER_INFO		0x00000614

#define MSR_DRAM_POWER_LIMIT		0x00000618
#define MSR_DRAM_ENERGY_STATUS		0x00000619
#define MSR_DRAM_PERF_STATUS		0x0000061b
#define MSR_DRAM_POWER_INFO		0x0000061c

// Per Intel SDM Vol. 4, 0x620 is MSR_UNCORE_RATIO_LIMIT (uncore min/max ratio,
// R/W); the uncore performance global control MSR is at 0x391.
#define MSR_UNCORE_RATIO_LIMIT	0x00000620
#define MSR_UNC_PERF_GLOBAL_STATUS	0x00000621

#define MSR_PP0_POWER_LIMIT		0x00000638
#define MSR_PP0_ENERGY_STATUS		0x00000639
#define MSR_PP0_POLICY			0x0000063a
#define MSR_PP0_PERF_STATUS		0x0000063b

#define MSR_PP1_POWER_LIMIT		0x00000640
#define MSR_PP1_ENERGY_STATUS		0x00000641
#define MSR_PP1_POLICY			0x00000642

#define MSR_PLATFORM_ENERGY_STATUS	0x0000064D

// Limit-reason telemetry (Intel SDM Vol. 4): indicator of frequency clipping
// in the processor cores resp. in the ring/uncore domain.
#define MSR_PERF_LIMIT_REASONS		0x0000064f
#define MSR_RING_PERF_LIMIT_REASONS	0x000006b1

#define MSR_RAPL_POWER_UNIT		0x00000606

#define MSR_PLATFORM_INFO		0x000000ce

#define MSR_EBL_CR_POWERON		0x0000002a
#define MSR_TURBO_RATIO_LIMIT	0x000001ad
#define MSR_SECONDARY_TURBO_RATIO_LIMIT	0x00000650

#define MSR_IA32_MPERF			0x000000e7
#define MSR_IA32_APERF			0x000000e8

#define MSR_OC_MAILBOX          0x00000150

// Hardware prefetcher controls (Intel SDM Vol. 4): bit 0 L2 HW prefetcher, bit 1 L2
// adjacent-line, bit 2 DCU, bit 3 DCU IP. Used for CPU tuning.
#define MSR_MISC_FEATURE_CONTROL    0x000001a4

bool:is_allowed_msr_read(msr) {
    switch (msr) {
        case MSR_IA32_BIOS_SIGN_ID, MSR_IA32_PACKAGE_THERM_STATUS, MSR_IA32_PERF_STATUS, MSR_IA32_TEMPERATURE_TARGET,
            MSR_IA32_THERM_STATUS, MSR_IA32_MPERF, MSR_IA32_APERF,
            MSR_VR_CURRENT_CONFIG, MSR_PKG_POWER_LIMIT, MSR_PKG_ENERGY_STATUS, MSR_PKG_PERF_STATUS, MSR_PKG_POWER_INFO,
            MSR_DRAM_POWER_LIMIT, MSR_DRAM_ENERGY_STATUS, MSR_DRAM_PERF_STATUS, MSR_DRAM_POWER_INFO,
            MSR_UNCORE_RATIO_LIMIT, MSR_UNC_PERF_GLOBAL_STATUS,
            MSR_PP0_POWER_LIMIT, MSR_PP0_ENERGY_STATUS, MSR_PP0_POLICY, MSR_PP0_PERF_STATUS,
            MSR_PP1_POWER_LIMIT, MSR_PP1_ENERGY_STATUS, MSR_PP1_POLICY,
            MSR_PLATFORM_ENERGY_STATUS, MSR_PERF_LIMIT_REASONS, MSR_RING_PERF_LIMIT_REASONS, MSR_RAPL_POWER_UNIT, MSR_PLATFORM_INFO,
            MSR_EBL_CR_POWERON, MSR_TURBO_RATIO_LIMIT, MSR_SECONDARY_TURBO_RATIO_LIMIT, MSR_OC_MAILBOX, MSR_VR_MAILBOX_INTERFACE, MSR_VR_MAILBOX_DATA,
            MSR_MISC_FEATURE_CONTROL:
            return true;
        default:
            return false;
    }
    return false;
}

// Ratio-limit MSRs (P-core turbo, secondary/E-core turbo, uncore) are writable
// for CPU tuning; callers are expected to read-modify-write to preserve
// unrelated bit fields.
bool:is_allowed_msr_write(msr) {
    switch (msr) {
        case MSR_VR_CURRENT_CONFIG, MSR_PKG_POWER_LIMIT, MSR_OC_MAILBOX, MSR_VR_MAILBOX_INTERFACE, MSR_VR_MAILBOX_DATA,
             MSR_MISC_FEATURE_CONTROL, MSR_IA32_TEMPERATURE_TARGET,
             MSR_TURBO_RATIO_LIMIT, MSR_SECONDARY_TURBO_RATIO_LIMIT, MSR_UNCORE_RATIO_LIMIT:
            return true;
        default:
            return false;
    }
    return false;
}

/// Read MSR.
///
/// @param in [0] = MSR
/// @param in_size Must be 1
/// @param out [0] = Value read
/// @param out_size Must be 1
/// @return An NTSTATUS
DEFINE_IOCTL_SIZED(ioctl_read_msr, 1, 1) {
    new msr = in[0] & 0xFFFFFFFF;

    if (!is_allowed_msr_read(msr))
        return STATUS_ACCESS_DENIED;
        
    new value = 0;
    new NTSTATUS:status = msr_read(msr, value);

    out[0] = value;

    return status;
}

/// Write MSR.
///
/// @param in [0] = MSR, [1] = Value
/// @param in_size Must be 2
/// @param out_size Must be 0
/// @return An NTSTATUS
DEFINE_IOCTL_SIZED(ioctl_write_msr, 2, 0) {
    new msr = in[0] & 0xFFFFFFFF;

    if (!is_allowed_msr_write(msr))
        return STATUS_ACCESS_DENIED;
        
    return msr_write(msr, in[1]);
}


NTSTATUS:main() {
    if (get_arch() != ARCH_X64)
        return STATUS_NOT_SUPPORTED;

    if (get_cpu_vendor() != CpuVendor_Intel)
        return STATUS_NOT_SUPPORTED;

    return STATUS_SUCCESS;
}

~~~

### Nvidia.p

~~~
//  PawnIO Modules - Modules for various hardware to be used with PawnIO.
//  Copyright (C) 2026  CapFrameX, Blacktempel
//
//  This library is free software; you can redistribute it and/or
//  modify it under the terms of the GNU Lesser General Public
//  License as published by the Free Software Foundation; either
//  version 2.1 of the License, or (at your option) any later version.
//
//  This library is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
//  Lesser General Public License for more details.
//
//  You should have received a copy of the GNU Lesser General Public
//  License along with this library; if not, write to the Free Software
//  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
//
//  SPDX-License-Identifier: LGPL-2.1-or-later

#include <pawnio.inc>

#define PCI_VENDOR_ID_NVIDIA       0x10DE

#define PCI_COMMAND                0x04
#define PCI_COMMAND_MEMORY         0x02
#define PCI_CLASS_REVISION         0x08
#define PCI_CLASS_DISPLAY          0x03
#define PCI_BAR0_LOW               0x10
#define PCI_BAR0_HIGH              0x14
#define PCI_BAR_IO                 0x01
#define PCI_BAR_TYPE_MASK          0x06
#define PCI_BAR_TYPE_32            0x00
#define PCI_BAR_TYPE_64            0x04

#define NV_PMC_BOOT_0              0x000000
#define NV_PMC_BOOT_0_SIZE         0x04
#define NV_PMC_BOOT_0_CHIP_SHIFT   20
#define NV_PMC_BOOT_0_CHIP_MASK    0xFFF
#define NV_PMC_BOOT_0_GB202        0x1B2
#define NV_PMC_BOOT_0_GB203        0x1B3
#define NV_PMC_BOOT_0_GB205        0x1B5
#define NV_PMC_BOOT_0_GB206        0x1B6
#define NV_PMC_BOOT_0_GB207        0x1B7

#define THERMAL_MMIO_BASE          0xAD0A90
#define THERMAL_MMIO_SIZE          0x18
#define THERMAL_CHANNEL_COUNT      6

#define MEMORY_TEMPERATURE_MMIO_BASE       0x900000
#define MEMORY_TEMPERATURE_MMIO_SIZE       0x60000
#define MEMORY_TEMPERATURE_TOPOLOGY_OFFSET 0x200
#define MEMORY_TEMPERATURE_GROUP_STRIDE    0x4000
#define MEMORY_TEMPERATURE_MASK_OFFSET     0x24D0
#define MEMORY_TEMPERATURE_GROUP_COUNT     24
#define MEMORY_TEMPERATURE_SENSOR_COUNT    48
#define MEMORY_TEMPERATURE_REGISTER_COUNT  8
#define MEMORY_TEMPERATURE_UNAVAILABLE     (-2147483647 - 1)

new const g_memory_temperature_offsets[MEMORY_TEMPERATURE_REGISTER_COUNT] = [
    0x24C0,
    0x24C4,
    0x24C8,
    0x24CC,
    0x1348,
    0x134C,
    0x1350,
    0x1354
];

// Cache one target GPU per module instance. PCI identity and BAR0 are still
// checked on every request; the mapping is only replaced when either changes.
new g_thermal_bdf = -1;
new g_thermal_didvid = 0;
new g_thermal_bar0 = 0;
new VA:g_thermal_va = NULL;

new g_memory_temperature_bdf = -1;
new g_memory_temperature_didvid = 0;
new g_memory_temperature_bar0 = 0;
new VA:g_memory_temperature_va = NULL;

NTSTATUS:get_bar0(bus, device, function, &didvid, &bar0) {
    didvid = 0;
    bar0 = 0;

    new NTSTATUS:status = pci_config_read_dword(bus, device, function, 0, didvid);
    if (!NT_SUCCESS(status))
        return status;
    if ((didvid & 0xFFFF) != PCI_VENDOR_ID_NVIDIA)
        return STATUS_NOT_SUPPORTED;

    new class_revision = 0;
    status = pci_config_read_dword(bus, device, function, PCI_CLASS_REVISION, class_revision);
    if (!NT_SUCCESS(status))
        return status;
    if (((class_revision >> 24) & 0xFF) != PCI_CLASS_DISPLAY)
        return STATUS_NOT_SUPPORTED;

    new command = 0;
    status = pci_config_read_word(bus, device, function, PCI_COMMAND, command);
    if (!NT_SUCCESS(status))
        return status;
    if (!(command & PCI_COMMAND_MEMORY))
        return STATUS_DEVICE_NOT_READY;

    new bar_low = 0;
    status = pci_config_read_dword(bus, device, function, PCI_BAR0_LOW, bar_low);
    if (!NT_SUCCESS(status))
        return status;
    if (bar_low & PCI_BAR_IO)
        return STATUS_NOT_SUPPORTED;

    new bar_type = bar_low & PCI_BAR_TYPE_MASK;
    if (bar_type == PCI_BAR_TYPE_32) {
        bar0 = bar_low & 0xFFFFFFF0;
    } else if (bar_type == PCI_BAR_TYPE_64) {
        new bar_high = 0;
        status = pci_config_read_dword(bus, device, function, PCI_BAR0_HIGH, bar_high);
        if (!NT_SUCCESS(status))
            return status;
        bar0 = ((bar_high & 0xFFFFFFFF) << 32) | (bar_low & 0xFFFFFFF0);
    } else {
        return STATUS_NOT_SUPPORTED;
    }

    return bar0 == 0 ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
}

NTSTATUS:read_gpu_chip(bar0, &chip) {
    chip = 0;

    new VA:va = io_space_map(bar0 + NV_PMC_BOOT_0, NV_PMC_BOOT_0_SIZE);
    if (va == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    new boot0 = 0;
    new NTSTATUS:status = virtual_read_dword(va, boot0);
    io_space_unmap(va, NV_PMC_BOOT_0_SIZE);
    if (!NT_SUCCESS(status))
        return status;

    chip = (boot0 >> NV_PMC_BOOT_0_CHIP_SHIFT) & NV_PMC_BOOT_0_CHIP_MASK;
    return STATUS_SUCCESS;
}

NTSTATUS:check_thermal_architecture(bar0) {
    new chip = 0;
    new NTSTATUS:status = read_gpu_chip(bar0, chip);
    if (!NT_SUCCESS(status))
        return status;

    switch (chip) {
        case NV_PMC_BOOT_0_GB202,
             NV_PMC_BOOT_0_GB203,
             NV_PMC_BOOT_0_GB205,
             NV_PMC_BOOT_0_GB206,
             NV_PMC_BOOT_0_GB207:
            return STATUS_SUCCESS;
        default:
            return STATUS_NOT_SUPPORTED;
    }
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS:check_memory_temp_architecture(bar0) {
    new chip = 0;
    new NTSTATUS:status = read_gpu_chip(bar0, chip);
    if (!NT_SUCCESS(status))
        return status;

    if ((chip >= 0x170 && chip <= 0x17F)
     || (chip >= 0x190 && chip <= 0x19F)
     || (chip >= 0x1B0 && chip <= 0x1BF))
        return STATUS_SUCCESS;

    return STATUS_NOT_SUPPORTED;
}

unmap_thermal_registers() {
    if (g_thermal_va != NULL)
        io_space_unmap(g_thermal_va, THERMAL_MMIO_SIZE);

    g_thermal_bdf = -1;
    g_thermal_didvid = 0;
    g_thermal_bar0 = 0;
    g_thermal_va = NULL;
}

bool:thermal_mapping_matches(bdf, didvid, bar0) {
    return g_thermal_va != NULL
        && g_thermal_bdf == bdf
        && g_thermal_didvid == didvid
        && g_thermal_bar0 == bar0;
}

NTSTATUS:ensure_thermal_mapping(bdf, didvid, bar0) {
    if (thermal_mapping_matches(bdf, didvid, bar0))
        return STATUS_SUCCESS;

    unmap_thermal_registers();

    new NTSTATUS:status = check_thermal_architecture(bar0);
    if (!NT_SUCCESS(status))
        return status;

    new VA:va = io_space_map(bar0 + THERMAL_MMIO_BASE, THERMAL_MMIO_SIZE);
    if (va == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    g_thermal_bdf = bdf;
    g_thermal_didvid = didvid;
    g_thermal_bar0 = bar0;
    g_thermal_va = va;
    return STATUS_SUCCESS;
}

unmap_memory_temp_registers() {
    if (g_memory_temperature_va != NULL)
        io_space_unmap(g_memory_temperature_va, MEMORY_TEMPERATURE_MMIO_SIZE);

    g_memory_temperature_bdf = -1;
    g_memory_temperature_didvid = 0;
    g_memory_temperature_bar0 = 0;
    g_memory_temperature_va = NULL;
}

bool:memory_temp_mapping_matches(bdf, didvid, bar0) {
    return g_memory_temperature_va != NULL
        && g_memory_temperature_bdf == bdf
        && g_memory_temperature_didvid == didvid
        && g_memory_temperature_bar0 == bar0;
}

NTSTATUS:ensure_memory_temp_mapping(bdf, didvid, bar0) {
    if (memory_temp_mapping_matches(bdf, didvid, bar0))
        return STATUS_SUCCESS;

    unmap_memory_temp_registers();

    new NTSTATUS:status = check_memory_temp_architecture(bar0);
    if (!NT_SUCCESS(status))
        return status;

    new VA:va = io_space_map(
        bar0 + MEMORY_TEMPERATURE_MMIO_BASE,
        MEMORY_TEMPERATURE_MMIO_SIZE);
    if (va == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    g_memory_temperature_bdf = bdf;
    g_memory_temperature_didvid = didvid;
    g_memory_temperature_bar0 = bar0;
    g_memory_temperature_va = va;
    return STATUS_SUCCESS;
}

/// Read NVIDIA GB20x thermal registers.
///
/// @param in [0] = Bus, [1] = Device, [2] = Function
/// @param in_size Must be 3
/// @param out Six raw DWORDs from BAR0 + 0xAD0A90 through 0xAD0AA4.
///            Channel 0 is the Hot Spot value displayed by HWMonitor 1.65.1;
///            channels 1-5 are additional thermal channels. Consumers must
///            require bit 30 and decode valid samples as
///            (raw & 0xFFFF) / 256.0 degrees Celsius.
/// @param out_size Must be 6
/// @return An NTSTATUS
DEFINE_IOCTL_SIZED(ioctl_read_thermal_registers, 3, 6) {
    new bus = in[0];
    new device = in[1];
    new function = in[2];

    if (bus < 0 || bus > 0xFF || device < 0 || device > 0x1F || function < 0 || function > 0x07)
        return STATUS_INVALID_PARAMETER;

    new bdf = (bus << 8) | (device << 3) | function;
    new didvid = 0;
    new bar0 = 0;
    new NTSTATUS:status = get_bar0(bus, device, function, didvid, bar0);
    if (!NT_SUCCESS(status)) {
        if (g_thermal_bdf == bdf)
            unmap_thermal_registers();
        return status;
    }

    status = ensure_thermal_mapping(bdf, didvid, bar0);
    if (!NT_SUCCESS(status))
        return status;

    for (new channel = 0; channel < THERMAL_CHANNEL_COUNT; channel++) {
        status = virtual_read_dword(g_thermal_va + channel * 4, out[channel]);
        if (!NT_SUCCESS(status)) {
            unmap_thermal_registers();
            return status;
        }
    }

    return STATUS_SUCCESS;
}

/// Read per-chip NVIDIA memory temperatures.
///
/// @param in [0] = Bus, [1] = Device, [2] = Function
/// @param in_size Must be 3
/// @param out [0] = topology, [1] = sensor count, [2..49] = temperatures
///            in degrees Celsius. Unavailable positions contain INT32_MIN.
/// @param out_size Must be 50
/// @return An NTSTATUS
DEFINE_IOCTL_SIZED(ioctl_read_memory_temperatures, 3, 50) {
    new bus = in[0];
    new device = in[1];
    new function = in[2];

    if (bus < 0 || bus > 0xFF || device < 0 || device > 0x1F || function < 0 || function > 0x07)
        return STATUS_INVALID_PARAMETER;

    new bdf = (bus << 8) | (device << 3) | function;
    new didvid = 0;
    new bar0 = 0;

    new NTSTATUS:status = get_bar0(bus, device, function, didvid, bar0);

    if (!NT_SUCCESS(status)) {
        if (g_memory_temperature_bdf == bdf)
            unmap_memory_temp_registers();
        return status;
    }

    status = ensure_memory_temp_mapping(bdf, didvid, bar0);
    if (!NT_SUCCESS(status))
        return status;

    new topology = 0;
    status = virtual_read_dword(
        g_memory_temperature_va + MEMORY_TEMPERATURE_TOPOLOGY_OFFSET,
        topology);

    if (!NT_SUCCESS(status)) {
        unmap_memory_temp_registers();
        return status;
    }

    if (topology == 0xFFFFFFFF || (topology & 0xFFFF0000) == 0xBADF0000)
        return STATUS_DEVICE_DATA_ERROR;

    out[0] = topology;
    out[1] = MEMORY_TEMPERATURE_SENSOR_COUNT;

    for (new index = 0; index < MEMORY_TEMPERATURE_SENSOR_COUNT; index++)
        out[index + 2] = MEMORY_TEMPERATURE_UNAVAILABLE;

    for (new index = 0; index < MEMORY_TEMPERATURE_SENSOR_COUNT; index++) {
        new group = 0;
        new chip = 0;
        new first_input = 0;

        if (topology & 0x00400000) {
            group = index >> 2;
            chip = (index >> 1) & 1;
            first_input = index & 1;
        } else {
            group = index >> 1;
            chip = index & 1;
        }

        if (group >= MEMORY_TEMPERATURE_GROUP_COUNT)
            continue;

        new group_offset = group * MEMORY_TEMPERATURE_GROUP_STRIDE;
        new mask_raw = 0;

        status = virtual_read_dword(
            g_memory_temperature_va + group_offset + MEMORY_TEMPERATURE_MASK_OFFSET,
            mask_raw);

        if (!NT_SUCCESS(status)) {
            unmap_memory_temp_registers();
            return status;
        }

        if (mask_raw == 0xFFFFFFFF || (mask_raw & 0xFFFF0000) == 0xBADF0000)
            continue;

        new availability_mask = (mask_raw >>> 24) & 0xFF;
        new bool:has_temperature = false;
        new temperature = MEMORY_TEMPERATURE_UNAVAILABLE;

        for (new input_offset = 0; input_offset <= 2; input_offset += 2) {
            new input = first_input + input_offset;
            new sensor_index = chip + 2 * input;

            if (!(availability_mask & (1 << sensor_index)))
                continue;

            new raw = 0;
            status = virtual_read_dword(
                g_memory_temperature_va
                    + group_offset
                    + g_memory_temperature_offsets[sensor_index],
                raw);

            if (!NT_SUCCESS(status)) {
                unmap_memory_temp_registers();
                return status;
            }

            if (raw == 0xFFFFFFFF || (raw & 0xFFFF0000) == 0xBADF0000)
                continue;

            new current_temperature = (((raw >>> 16) & 0xFF) - 20) * 2;
            if (!has_temperature || current_temperature > temperature)
                temperature = current_temperature;

            has_temperature = true;
        }

        if (has_temperature)
            out[index + 2] = temperature;
    }

    return STATUS_SUCCESS;
}

NTSTATUS:main() {
    if (get_arch() != ARCH_X64)
        return STATUS_NOT_SUPPORTED;

    return STATUS_SUCCESS;
}

public NTSTATUS:unload() {
    unmap_thermal_registers();
    unmap_memory_temp_registers();

    return STATUS_SUCCESS;
}

~~~

### sensors.rc

~~~
#include <windows.h>
7101 RCDATA "AMDFamily17.bin"
7102 RCDATA "IntelMSR.bin"
7103 RCDATA "Nvidia.bin"

~~~
