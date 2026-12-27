/* Redmi K40 Gaming (ares) touch screen: reads the contacts that the firmware's
 * spare core publishes as a UEFI variable and reports them through VHF.
 * SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include "Report.h"

#define POLL_MS    8
#define MAX_ERRORS 12     /* About 0.1 s without data lifts every finger. */

typedef struct {
  VHFHANDLE Vhf;
  PKTHREAD  Thread;
  KEVENT    Stop;
  WDFKEY    Key;
  AT_STATE  Last;
  ULONG     Errors, Reports, Features, Ticks, GapMax, ReadMax;
  NTSTATUS  ReadStatus, SubmitStatus;
} AT_DEVICE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(AT_DEVICE, AtGet)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD AtAdd;
EVT_WDF_DEVICE_D0_ENTRY AtD0Entry;
EVT_WDF_DEVICE_D0_EXIT AtD0Exit;
EVT_WDF_OBJECT_CONTEXT_CLEANUP AtCleanup;
EVT_VHF_ASYNC_OPERATION AtFeature;

static const GUID mGuid = { 0x6d1f0a52, 0x93c4, 0x4e0b, { 0xb1, 0x7e, 0x53, 0x54, 0x41, 0x52, 0x44, 0x55 } };

static void AtLog(AT_DEVICE *D, PCWSTR Name, ULONG Value)
{
  UNICODE_STRING N;
  RtlInitUnicodeString(&N, Name);
  if (D->Key != NULL) { (void)WdfRegistryAssignULong(D->Key, &N, Value); }
}

static NTSTATUS AtReadBox(ARES_TOUCH_BOX *Box)
{
  UNICODE_STRING Name = RTL_CONSTANT_STRING(L"AresTouch");
  GUID     Guid = mGuid;
  ULONG    Size = sizeof(*Box);
  NTSTATUS S = ExGetFirmwareEnvironmentVariable(&Name, &Guid, Box, &Size, NULL);
  if (!NT_SUCCESS(S)) { return S; }
  if (Size != sizeof(*Box) || Box->Magic != ARES_TOUCH_MAGIC ||
      Box->Width != AT_WIDTH || Box->Height != AT_HEIGHT) { return STATUS_REVISION_MISMATCH; }
  return Box->Step == 0x10 ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

static void AtSubmit(AT_DEVICE *D, const AT_STATE *Now)
{
  AT_REPORT       R;
  HID_XFER_PACKET P;
  int             Moved = 0;
  while (AtNext(&D->Last, Now, &Moved, &R)) {
    R.ScanTime     = (USHORT)(KeQueryInterruptTime() / 1000);
    P.reportBuffer = (PUCHAR)&R;
    P.reportBufferLen = sizeof(R);
    P.reportId     = R.ReportId;
    D->SubmitStatus = VhfReadReportSubmit(D->Vhf, &P);
    D->Reports++;
  }
}

static ULONG AtMs(ULONGLONG Since) { return (ULONG)((KeQueryInterruptTime() - Since) / 10000); }

/* Own thread: firmware variables need passive level, and a work item can be
 * starved long enough for Windows to drop a finger that is still down. */
static void AtThread(PVOID Context)
{
  AT_DEVICE      *D = Context;
  ARES_TOUCH_BOX Box;
  LARGE_INTEGER  Wait;
  ULONGLONG      Start, Sent = 0;
  ULONG          Before;
  KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
  do {
    AT_STATE Now = { 0 };
    Before = D->Last.Count;
    Start  = KeQueryInterruptTime();
    D->ReadStatus = AtReadBox(&Box);
    D->ReadMax = max(D->ReadMax, AtMs(Start));
    if (NT_SUCCESS(D->ReadStatus)) {
      D->Errors = 0;
      AtRead(&Box, &D->Last, &Now);
      if (Before && Sent) { D->GapMax = max(D->GapMax, AtMs(Sent)); }
      AtSubmit(D, &Now);
      Sent = KeQueryInterruptTime();
    } else if (++D->Errors == MAX_ERRORS) {
      AtSubmit(D, &Now);
    }
    /* Registry writes are slow, so never while a finger is down. */
    if (D->Ticks++ % 256 == 0 || Before) {
      if (!D->Last.Count) {
        AtLog(D, L"ReadStatus", (ULONG)D->ReadStatus);
        AtLog(D, L"SubmitStatus", (ULONG)D->SubmitStatus);
        AtLog(D, L"Reports", D->Reports);
        AtLog(D, L"Features", D->Features);
        AtLog(D, L"Ticks", D->Ticks);
        AtLog(D, L"GapMax", D->GapMax);
        AtLog(D, L"ReadMax", D->ReadMax);
      }
    }
    Wait.QuadPart = -10000LL * (D->Errors < MAX_ERRORS ? POLL_MS : 500);
  } while (KeWaitForSingleObject(&D->Stop, Executive, KernelMode, FALSE, &Wait) == STATUS_TIMEOUT);
  PsTerminateSystemThread(STATUS_SUCCESS);
}

void AtFeature(PVOID Context, VHFOPERATIONHANDLE Op, PVOID OpContext, PHID_XFER_PACKET P)
{
  NTSTATUS S = STATUS_INVALID_PARAMETER;
  UNREFERENCED_PARAMETER(OpContext);
  if (P->reportId == AT_FEATURE_ID && P->reportBufferLen >= 2) {
    P->reportBuffer[0] = AT_FEATURE_ID;
    P->reportBuffer[1] = ARES_TOUCH_POINTS;
    ((AT_DEVICE *)Context)->Features++;
    S = STATUS_SUCCESS;
  }
  (void)VhfAsyncOperationComplete(Op, S);
}

NTSTATUS AtD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE Previous)
{
  AT_DEVICE *D = AtGet(Device);
  HANDLE    H;
  NTSTATUS  S;
  UNREFERENCED_PARAMETER(Previous);
  KeInitializeEvent(&D->Stop, NotificationEvent, FALSE);
  S = PsCreateSystemThread(&H, THREAD_ALL_ACCESS, NULL, NULL, NULL, AtThread, D);
  AtLog(D, L"Thread", (ULONG)S);
  if (!NT_SUCCESS(S)) { return S; }
  /* Cannot fail for a kernel handle we just created with full access. */
  (void)ObReferenceObjectByHandle(H, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&D->Thread, NULL);
  ZwClose(H);
  return STATUS_SUCCESS;
}

NTSTATUS AtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE Target)
{
  AT_DEVICE *D = AtGet(Device);
  AT_STATE  None = { 0 };
  UNREFERENCED_PARAMETER(Target);
  if (D->Thread != NULL) {
    KeSetEvent(&D->Stop, IO_NO_INCREMENT, FALSE);
    KeWaitForSingleObject(D->Thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(D->Thread);
    D->Thread = NULL;
  }
  AtSubmit(D, &None);
  return STATUS_SUCCESS;
}

void AtCleanup(WDFOBJECT Object)
{
  AT_DEVICE *D = AtGet(Object);
  if (D->Vhf != NULL) { VhfDelete(D->Vhf, TRUE); D->Vhf = NULL; }
}

NTSTATUS AtAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
  WDF_PNPPOWER_EVENT_CALLBACKS Power;
  WDF_OBJECT_ATTRIBUTES A;
  VHF_CONFIG            V;
  WDFDEVICE             Device;
  AT_DEVICE             *D;
  ARES_TOUCH_BOX        Box;
  NTSTATUS              S;

  WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Power);
  Power.EvtDeviceD0Entry = AtD0Entry;
  Power.EvtDeviceD0Exit  = AtD0Exit;
  WdfDeviceInitSetPnpPowerEventCallbacks(Init, &Power);
  WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&A, AT_DEVICE);
  A.EvtCleanupCallback = AtCleanup;
  S = WdfDeviceCreate(&Init, &A, &Device);
  if (!NT_SUCCESS(S)) { return S; }
  D = AtGet(Device);
  (void)WdfDriverOpenParametersRegistryKey(Driver, KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &D->Key);

  S = AtReadBox(&Box);
  AtLog(D, L"FirstRead", (ULONG)S);
  if (!NT_SUCCESS(S)) { return S; }

  VHF_CONFIG_INIT(&V, WdfDeviceWdmGetDeviceObject(Device), sizeof(AtDescriptor), (PUCHAR)AtDescriptor);
  V.VhfClientContext = D;
  V.VendorID         = 0x2717;
  V.ProductID        = 0x3658;
  V.VersionNumber    = 1;
  V.EvtVhfAsyncOperationGetFeature = AtFeature;
  S = VhfCreate(&V, &D->Vhf);
  AtLog(D, L"VhfCreate", (ULONG)S);
  if (!NT_SUCCESS(S)) { D->Vhf = NULL; return S; }
  S = VhfStart(D->Vhf);
  AtLog(D, L"VhfStart", (ULONG)S);
  return S;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT Object, PUNICODE_STRING Path)
{
  WDF_DRIVER_CONFIG C;
  WDF_DRIVER_CONFIG_INIT(&C, AtAdd);
  return WdfDriverCreate(Object, Path, WDF_NO_OBJECT_ATTRIBUTES, &C, WDF_NO_HANDLE);
}
