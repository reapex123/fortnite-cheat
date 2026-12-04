#include <wdm.h>
#include <ntddk.h>

#define SYM_NAME L"\\DosDevices\\vnreader"

#define VN_MAGIC 0x564E5244
#define VN_VER   2

#ifndef PROCESS_ALL_ACCESS
#define PROCESS_ALL_ACCESS 0x1FFFFF
#endif

#define IOCTL_BASE   CTL_CODE(0x8000, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_READ   CTL_CODE(0x8000, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_WRITE  CTL_CODE(0x8000, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_ALLOC  CTL_CODE(0x8000, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_THREAD CTL_CODE(0x8000, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef VOID (*VN_THREAD_START)(PVOID);

typedef struct _VN_KAPC_STATE
{
    LIST_ENTRY ApcListHead[2];
    PVOID Process;
    UCHAR InProgressFlags;
    UCHAR KernelApcPending;
    UCHAR UserApcPending;
    UCHAR Pad;
} VN_KAPC_STATE, *PVN_KAPC_STATE;

typedef struct _VN_LDR_ENTRY
{
    LIST_ENTRY InLoadOrderLinks;
    LIST_ENTRY InMemoryOrderLinks;
    LIST_ENTRY InInitializationOrderLinks;
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    UNICODE_STRING FullDllName;
    UNICODE_STRING BaseDllName;
} VN_LDR_ENTRY, *PVN_LDR_ENTRY;

typedef struct _VN_PEB_LDR
{
    ULONG Length;
    BOOLEAN Initialized;
    PVOID SsHandle;
    LIST_ENTRY InLoadOrderModuleList;
    LIST_ENTRY InMemoryOrderModuleList;
    LIST_ENTRY InInitializationOrderModuleList;
} VN_PEB_LDR, *PVN_PEB_LDR;

typedef struct _VN_PEB
{
    UCHAR Reserved1[2];
    UCHAR BeingDebugged;
    UCHAR Reserved2[1];
    PVOID Reserved3[2];
    PVN_PEB_LDR Ldr;
} VN_PEB, *PVN_PEB;

NTKERNELAPI NTSTATUS MmCopyVirtualMemory(PEPROCESS, PVOID, PEPROCESS, PVOID, SIZE_T, KPROCESSOR_MODE, PSIZE_T);
NTKERNELAPI PVOID PsGetProcessSectionBaseAddress(PEPROCESS);
NTKERNELAPI PVN_PEB NTAPI PsGetProcessPeb(PEPROCESS);
NTKERNELAPI NTSTATUS IoCreateDriver(PUNICODE_STRING, PDRIVER_INITIALIZE);
NTKERNELAPI NTSTATUS RtlCreateUserThread(HANDLE, PSECURITY_DESCRIPTOR, BOOLEAN, ULONG,
    SIZE_T, SIZE_T, VN_THREAD_START, PVOID, PHANDLE, PCLIENT_ID);
NTKERNELAPI NTSTATUS ObReferenceObjectByName(PUNICODE_STRING, ULONG, PACCESS_STATE,
    ACCESS_MASK, POBJECT_TYPE, KPROCESSOR_MODE, PVOID, PVOID *);
NTKERNELAPI VOID KeStackAttachProcess(PVOID, PVN_KAPC_STATE);
NTKERNELAPI VOID KeUnstackDetachProcess(PVN_KAPC_STATE);
NTKERNELAPI NTSTATUS PsLookupProcessByProcessId(HANDLE, PEPROCESS *);
NTKERNELAPI NTSTATUS ZwAllocateVirtualMemory(HANDLE, PVOID *, ULONG_PTR, PSIZE_T, ULONG, ULONG);
NTKERNELAPI NTSTATUS ObOpenObjectByPointer(PVOID, ULONG, PACCESS_STATE, ACCESS_MASK,
    POBJECT_TYPE, KPROCESSOR_MODE, PHANDLE);
NTKERNELAPI VOID ObMakeTemporaryObject(PVOID);
extern POBJECT_TYPE IoDeviceObjectType;

#pragma pack(push, 8)
typedef struct _BASE_REQ
{
    ULONG Pid; ULONG Pad; WCHAR Name[64];
    ULONGLONG Out;
    ULONG Count; ULONG Found; ULONG Magic; ULONG Ver; ULONG Del; ULONG Pad3;
} BASE_REQ;
typedef struct _READ_REQ  { ULONG Pid; ULONG Pad; ULONGLONG Addr; ULONGLONG Buf; ULONG Size; ULONG Pad2; } READ_REQ;
typedef struct _WRITE_REQ { ULONG Pid; ULONG Pad; ULONGLONG Addr; ULONGLONG Buf; ULONG Size; ULONG Pad2; } WRITE_REQ;
typedef struct _ALLOC_REQ { ULONG Pid; ULONG Pad; ULONGLONG Size; ULONG Protect; ULONG Pad2; ULONGLONG Out; } ALLOC_REQ;
typedef struct _THREAD_REQ{ ULONG Pid; ULONG Pad; ULONGLONG Start; ULONGLONG Param; } THREAD_REQ;
#pragma pack(pop)

static PCWSTR kDevNames[] =
{
    L"\\Device\\vnreader",
    L"\\Device\\vnreader1",
    L"\\Device\\vnreader2",
    L"\\Device\\vnreader3",
    L"\\Device\\vnreader4",
    L"\\Device\\vnreader5",
    L"\\Device\\vnreader6",
    L"\\Device\\vnreader7",
    L"\\Device\\vnreader8",
    L"\\Device\\vnreader9",
    L"\\Device\\vnreader10",
    L"\\Device\\vnreader11",
    L"\\Device\\vnreader12",
    L"\\Device\\vnreader13",
    L"\\Device\\vnreader14",
    L"\\Device\\vnreader15"
};

static PDEVICE_OBJECT g_dev = NULL;
static NTSTATUS g_del = 0;

static BOOLEAN NameEq(PCWSTR a, PCWSTR b)
{
    WCHAR x, y;
    for (;;)
    {
        x = *a++;
        y = *b++;
        if (x >= L'A' && x <= L'Z') x = (WCHAR)(x + 32);
        if (y >= L'A' && y <= L'Z') y = (WCHAR)(y + 32);
        if (x != y) return FALSE;
        if (x == 0) return TRUE;
    }
}

static VOID ResolveBase(PEPROCESS proc, PWCHAR name, PULONGLONG out, PULONG count, PULONG found)
{
    VN_KAPC_STATE apc;
    PVN_PEB peb;
    PLIST_ENTRY head, e;
    PVN_LDR_ENTRY ent;

    *out = 0;
    *count = 0;
    *found = 0;

    if (name[0] == 0)
    {
        *out = (ULONGLONG)(ULONG_PTR)PsGetProcessSectionBaseAddress(proc);
        *found = *out ? 1 : 3;
        return;
    }

    KeStackAttachProcess(proc, &apc);
    __try
    {
        peb = PsGetProcessPeb(proc);
        if (peb)
        {
            *count = 1;
            if (peb->Ldr)
            {
                *count = 2;
                head = &peb->Ldr->InLoadOrderModuleList;
                for (e = head->Flink; e != head && *count < 500; e = e->Flink)
                {
                    (*count)++;
                    ent = CONTAINING_RECORD(e, VN_LDR_ENTRY, InLoadOrderLinks);
                    if (ent->BaseDllName.Buffer && ent->BaseDllName.Length &&
                        NameEq(ent->BaseDllName.Buffer, name))
                    {
                        *out = (ULONGLONG)(ULONG_PTR)ent->DllBase;
                        *found = 1;
                        break;
                    }
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        *found = 2;
    }
    KeUnstackDetachProcess(&apc);
}

NTSTATUS DispatchCreate(PDEVICE_OBJECT dev, PIRP irp)
{
    UNREFERENCED_PARAMETER(dev);
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS DispatchControl(PDEVICE_OBJECT dev, PIRP irp)
{
    PIO_STACK_LOCATION st = IoGetCurrentIrpStackLocation(irp);
    PVOID in = irp->AssociatedIrp.SystemBuffer;
    ULONG inLen = st->Parameters.DeviceIoControl.InputBufferLength;
    ULONG code = st->Parameters.DeviceIoControl.IoControlCode;
    ULONG outLen = st->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    PEPROCESS proc = NULL;
    VN_KAPC_STATE apc;
    SIZE_T done = 0;
    PVOID base = NULL;
    SIZE_T sz = 0;
    HANDLE hProc = NULL, hThread = NULL;

    UNREFERENCED_PARAMETER(dev);

    switch (code)
    {
    case IOCTL_BASE:
    {
        BASE_REQ *r = (BASE_REQ *)in;
        if (inLen < sizeof(BASE_REQ)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        r->Magic = VN_MAGIC;
        r->Ver = VN_VER;
        r->Del = (ULONG)g_del;
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r->Pid, &proc);
        if (!NT_SUCCESS(status)) break;
        ResolveBase(proc, r->Name, &r->Out, &r->Count, &r->Found);
        ObDereferenceObject(proc);
        status = STATUS_SUCCESS;
        break;
    }
    case IOCTL_READ:
    {
        READ_REQ *r = (READ_REQ *)in;
        if (inLen < sizeof(READ_REQ)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        if (r->Size == 0) { status = STATUS_INVALID_PARAMETER; break; }
        if (r->Addr < 0x10000ULL || r->Addr >= 0x7FFFFFFFFFFFULL)
        { status = STATUS_INVALID_ADDRESS; break; }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r->Pid, &proc);
        if (!NT_SUCCESS(status)) break;
        done = 0;
        status = MmCopyVirtualMemory(proc, (PVOID)(ULONG_PTR)r->Addr,
                                     PsGetCurrentProcess(), (PVOID)(ULONG_PTR)r->Buf,
                                     (SIZE_T)r->Size, KernelMode, &done);
        if (done > 0) status = STATUS_SUCCESS;
        ObDereferenceObject(proc);
        break;
    }
    case IOCTL_WRITE:
    {
        WRITE_REQ *r = (WRITE_REQ *)in;
        if (inLen < sizeof(WRITE_REQ)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        if (r->Size == 0) { status = STATUS_INVALID_PARAMETER; break; }
        if (r->Addr < 0x10000ULL || r->Addr >= 0x7FFFFFFFFFFFULL)
        { status = STATUS_INVALID_ADDRESS; break; }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r->Pid, &proc);
        if (!NT_SUCCESS(status)) break;
        done = 0;
        status = MmCopyVirtualMemory(PsGetCurrentProcess(), (PVOID)(ULONG_PTR)r->Buf,
                                     proc, (PVOID)(ULONG_PTR)r->Addr,
                                     (SIZE_T)r->Size, KernelMode, &done);
        if (done > 0) status = STATUS_SUCCESS;
        ObDereferenceObject(proc);
        break;
    }
    case IOCTL_ALLOC:
    {
        ALLOC_REQ *r = (ALLOC_REQ *)in;
        if (inLen < sizeof(ALLOC_REQ)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        if (r->Size == 0) { status = STATUS_INVALID_PARAMETER; break; }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r->Pid, &proc);
        if (!NT_SUCCESS(status)) break;
        KeStackAttachProcess(proc, &apc);
        sz = (SIZE_T)r->Size;
        status = ZwAllocateVirtualMemory(NtCurrentProcess(), &base, 0, &sz,
                                         MEM_COMMIT | MEM_RESERVE,
                                         r->Protect ? r->Protect : PAGE_EXECUTE_READWRITE);
        KeUnstackDetachProcess(&apc);
        if (NT_SUCCESS(status)) r->Out = (ULONGLONG)(ULONG_PTR)base;
        ObDereferenceObject(proc);
        break;
    }
    case IOCTL_THREAD:
    {
        THREAD_REQ *r = (THREAD_REQ *)in;
        if (inLen < sizeof(THREAD_REQ)) { status = STATUS_BUFFER_TOO_SMALL; break; }
        if (r->Start == 0) { status = STATUS_INVALID_PARAMETER; break; }
        status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)r->Pid, &proc);
        if (!NT_SUCCESS(status)) break;

        status = ObOpenObjectByPointer(proc, OBJ_KERNEL_HANDLE, NULL,
                                       PROCESS_ALL_ACCESS, *PsProcessType,
                                       KernelMode, &hProc);
        if (!NT_SUCCESS(status)) { ObDereferenceObject(proc); break; }

        KeStackAttachProcess(proc, &apc);
        status = RtlCreateUserThread(hProc, NULL, FALSE, 0, 0x100000, 0x1000,
                                     (VN_THREAD_START)(ULONG_PTR)r->Start,
                                     (PVOID)(ULONG_PTR)r->Param, &hThread, NULL);
        KeUnstackDetachProcess(&apc);

        if (hThread) ZwClose(hThread);
        ZwClose(hProc);
        ObDereferenceObject(proc);
        break;
    }
    default:
        break;
    }

    irp->IoStatus.Status = status;
    irp->IoStatus.Information = 0;
    if (NT_SUCCESS(status))
    {
        ULONG info = inLen < outLen ? inLen : outLen;
        irp->IoStatus.Information = info;
    }
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

VOID DriverUnload(PDRIVER_OBJECT drv)
{
    UNICODE_STRING s;
    UNREFERENCED_PARAMETER(drv);
    RtlInitUnicodeString(&s, SYM_NAME);
    IoDeleteSymbolicLink(&s);
    if (g_dev) { IoDeleteDevice(g_dev); g_dev = NULL; }
}

NTSTATUS VnCreate(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    UNICODE_STRING name, sym;
    PDEVICE_OBJECT old = NULL;
    NTSTATUS status = STATUS_OBJECT_NAME_COLLISION;
    ULONG i;

    UNREFERENCED_PARAMETER(reg);

    RtlInitUnicodeString(&name, kDevNames[0]);
    g_del = ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, NULL, 0,
                                    IoDeviceObjectType, KernelMode, NULL,
                                    (PVOID *)&old);
    if (NT_SUCCESS(g_del) && old)
    {
        IoDeleteDevice(old);
        ObDereferenceObject(old);
    }

    for (i = 0; i < sizeof(kDevNames) / sizeof(kDevNames[0]); i++)
    {
        RtlInitUnicodeString(&name, kDevNames[i]);
        status = IoCreateDevice(drv, 0, &name, FILE_DEVICE_UNKNOWN,
                                FILE_DEVICE_SECURE_OPEN, FALSE, &g_dev);
        if (NT_SUCCESS(status)) break;
        g_dev = NULL;
        if (status != STATUS_OBJECT_NAME_COLLISION) return status;
    }
    if (!NT_SUCCESS(status)) return status;

    g_dev->Flags &= ~DO_DEVICE_INITIALIZING;

    RtlInitUnicodeString(&sym, SYM_NAME);
    IoDeleteSymbolicLink(&sym);
    IoCreateSymbolicLink(&sym, &name);

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) drv->MajorFunction[i] = DispatchCreate;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = DispatchControl;
    drv->DriverUnload = DriverUnload;

    ObMakeTemporaryObject(drv);
    return STATUS_SUCCESS;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    UNREFERENCED_PARAMETER(drv);
    UNREFERENCED_PARAMETER(reg);
    return IoCreateDriver(NULL, VnCreate);
}