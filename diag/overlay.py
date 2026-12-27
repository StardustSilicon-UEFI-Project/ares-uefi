"""Materialize an AArch64-only overlay in a *separate* EDK II WORKSPACE."""
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

PIN = '0f3867fa6ef0553e26c42f7d71ff6bdb98429742'
HERE = Path(__file__).resolve().parent


def replace(s, old, new):
    if s.count(old) != 1:
        raise ValueError(f'upstream pattern not unique: {old!r}')
    return s.replace(old, new)


# The complete ares DXE volume. Everything QEMU specific is absent, above all
# HighMemDxe, which would publish every carveout in /memory as free RAM.
SHELL_MODULES = """
ArmVirtPkg/Ares/DxeCore/DxeMain.inf
MdeModulePkg/Universal/PCD/Dxe/Pcd.inf
EmbeddedPkg/Drivers/FdtClientDxe/FdtClientDxe.inf
ArmPkg/Drivers/CpuDxe/CpuDxe.inf
MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf
MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf
MdeModulePkg/Universal/MonotonicCounterRuntimeDxe/MonotonicCounterRuntimeDxe.inf
MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf
EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf
EmbeddedPkg/MetronomeDxe/MetronomeDxe.inf
MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf
ArmPkg/Drivers/ArmGic/ArmGicDxe.inf
ArmPkg/Drivers/TimerDxe/TimerDxe.inf
MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf
ArmVirtPkg/Ares/AresPlatformDxe.inf
ArmVirtPkg/Ares/AresUfsDxe.inf
ArmVirtPkg/Ares/AresTouchDxe.inf
MdeModulePkg/Universal/Acpi/AcpiTableDxe/AcpiTableDxe.inf
ArmVirtPkg/Ares/AresAcpiDxe.inf
MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf
MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf
FatPkg/EnhancedFatDxe/Fat.inf
MdeModulePkg/Universal/Disk/RamDiskDxe/RamDiskDxe.inf
MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf
MdeModulePkg/Universal/DisplayEngineDxe/DisplayEngineDxe.inf
MdeModulePkg/Universal/SetupBrowserDxe/SetupBrowserDxe.inf
MdeModulePkg/Universal/BdsDxe/BdsDxe.inf
MdeModulePkg/Application/UiApp/UiApp.inf
ShellPkg/Application/Shell/Shell.inf
""".split()


# bootmgfw.efi returns an error with its own VBAR (and HCR_EL2) still live; the
# core then frees that image and the next interrupt lands in released memory.
CPU_STATE = r'''
STATIC UINT64  mAppVbar, mAppHcr;

STATIC UINTN
AresIsEl2 (VOID)
{
  UINT64  El;
  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
  return ((El >> 2) & 3) == 2;
}

STATIC VOID
AresSaveCpu (LOADED_IMAGE_PRIVATE_DATA *Image)
{
  if (Image->ImageContext.ImageType != EFI_IMAGE_SUBSYSTEM_EFI_APPLICATION) { return; }
  if (AresIsEl2 ()) {
    __asm__ volatile ("mrs %0, vbar_el2\n mrs %1, hcr_el2" : "=r" (mAppVbar), "=r" (mAppHcr));
  } else {
    __asm__ volatile ("mrs %0, vbar_el1" : "=r" (mAppVbar));
  }
}

STATIC VOID
AresRestoreCpu (LOADED_IMAGE_PRIVATE_DATA *Image)
{
  if (Image->ImageContext.ImageType != EFI_IMAGE_SUBSYSTEM_EFI_APPLICATION) { return; }
  if (AresIsEl2 ()) {
    __asm__ volatile ("msr vbar_el2, %0\n msr hcr_el2, %1\n isb" : : "r" (mAppVbar), "r" (mAppHcr) : "memory");
  } else {
    __asm__ volatile ("msr vbar_el1, %0\n isb" : : "r" (mAppVbar) : "memory");
  }
}
'''


def copy_tree(src, tree, dest, contents):
    """Copy an upstream module directory into the overlay so it can be patched."""
    names = subprocess.check_output(['git', '-C', str(src), 'ls-tree', '-r', '--name-only', PIN, tree + '/'],
                                    text=True).split()
    if not names:
        raise ValueError(f'no such upstream directory: {tree}')
    for name in names:
        contents[dest + name[len(tree):]] = subprocess.check_output(
            ['git', '-C', str(src), 'show', f'{PIN}:{name}']).decode('utf-8').replace('\r\n', '\n')


def shell(src, original, replace, contents, sim):
    copy_tree(src, 'MdeModulePkg/Core/Dxe', 'Ares/DxeCore', contents)
    image = 'Ares/DxeCore/Image/Image.c'
    text = replace(contents[image], '#include "Image.h"\n', '#include "Image.h"\n' + CPU_STATE)
    entry = '    Image->Status  = Image->EntryPoint (ImageHandle, Image->Info.SystemTable);\n'
    text = replace(text, entry, '    AresSaveCpu (Image);\n' + entry + '    AresRestoreCpu (Image);\n')
    contents[image] = replace(text, '  // Set status\n  //\n', '  // Set status\n  //\n  AresRestoreCpu (Image);\n')
    # Shell first: a disk must never boot by itself on the phone.
    copy_tree(src, 'ArmPkg/Library/PlatformBootManagerLib', 'Ares/PlatformBm', contents)
    bm = 'Ares/PlatformBm/PlatformBm.c'
    text = replace(contents[bm], 'EfiBootManagerAddLoadOptionVariable (&NewOption, MAX_UINTN)',
                   'EfiBootManagerAddLoadOptionVariable (&NewOption, 0)')
    # Inactive options are skipped by BDS, whatever their position.
    # Connect the disk stack first, or the Shell starts without any FSx: mapping.
    contents[bm] = replace(text, 'PlatformRegisterFvBootOption (&gUefiShellFileGuid, L"UEFI Shell", 0, &Key)',
                           'EfiBootManagerConnectAll ();\n  PlatformRegisterFvBootOption (&gUefiShellFileGuid, L"UEFI Shell", LOAD_OPTION_ACTIVE, &Key)')

    font = subprocess.check_output(['git', '-C', str(src), 'show',
        f'{PIN}:MdeModulePkg/Universal/Console/GraphicsConsoleDxe/LaffStd.c'], text=True)
    glyphs = dict((int(c, 16), row) for c, row in re.findall(
        r'\{\s*0x([0-9a-fA-F]{4}),\s*0x00,\s*\{([^}]*)\}', font))
    rows = [glyphs[c] for c in range(32, 127)]
    if any(len(r.split(',')) != 19 for r in rows):
        raise ValueError('unexpected console font')
    contents['Ares/AresFont.h'] = ''.join('  {%s},\n' % r for r in rows)
    for path in sorted((HERE / 'shell').glob('Ares*')):
        contents['Ares/' + path.name] = path.read_text(encoding='utf-8')
    for name in ('AresMemInfoLib.c', 'AresMemInfoLib.inf'):
        contents['Ares/' + name] = (HERE / name).read_text(encoding='utf-8')

    # GIC state left by LK is cleaned before ArmGicDxe configures anything.
    gic = 'Library/ArmVirtGicArchLib/ArmVirtGicArchLib.c'
    text = replace(original(gic), '#include <Protocol/FdtClient.h>\n',
                   '#include <Protocol/FdtClient.h>\n#include "../../Ares/AresGic.h"\n')
    contents[gic] = replace(text, '      mGicArchRevision = ARM_GIC_ARCH_REVISION_3;\n',
                            '      AresGicPrepare (DistBase, RedistBase);\n'
                            '      mGicArchRevision = ARM_GIC_ARCH_REVISION_3;\n')

    volume = original('ArmVirtQemuFvMain.fdf.inc')
    head = volume[:volume.index('  INF ')]
    head = '\n'.join(l for l in head.splitlines() if not l.lstrip().startswith(('#', '!', 'APRIORI', '}')))
    contents['Ares/AresFvMain.fdf.inc'] = head + '\n' + ''.join(f'  INF {m}\n' for m in SHELL_MODULES)
    fdf = contents['ArmVirtQemuKernel.fdf']
    contents['ArmVirtQemuKernel.fdf'] = replace(fdf, '!include ArmVirtQemuFvMain.fdf.inc',
                                                '!include ArmVirtPkg/Ares/AresFvMain.fdf.inc')

    dsc = contents['ArmVirtQemuKernel.dsc']
    for old, new in [
        ('SerialPortLib|MdePkg/Library/BaseSerialPortLibNull/BaseSerialPortLibNull.inf',
         'SerialPortLib|ArmVirtPkg/Ares/AresSerialPortLib.inf'),
        ('ArmVirtMemInfoLib|ArmVirtPkg/Library/QemuVirtMemInfoLib/QemuVirtMemInfoLib.inf',
         'ArmVirtMemInfoLib|ArmVirtPkg/Ares/AresMemInfoLib.inf'),
        ('ArmMonitorLib|ArmVirtPkg/Library/ArmVirtQemuMonitorLib/ArmVirtQemuMonitorLib.inf',
         'ArmMonitorLib|ArmPkg/Library/ArmMonitorLib/ArmMonitorLib.inf'),
        ('PlatformBootManagerLib|OvmfPkg/Library/PlatformBootManagerLibLight/PlatformBootManagerLib.inf',
         'PlatformBootManagerLib|ArmVirtPkg/Ares/PlatformBm/PlatformBootManagerLib.inf\n'
         '  AresPanelLib|ArmVirtPkg/Ares/AresPanelLib.inf\n'
         '  SerialPortLib|ArmVirtPkg/Ares/AresSerialPortLib.inf\n'
         '  DebugLib|MdePkg/Library/BaseDebugLibSerialPort/BaseDebugLibSerialPort.inf\n'
         '  RealTimeClockLib|EmbeddedPkg/Library/VirtualRealTimeClockLib/VirtualRealTimeClockLib.inf'),
        ('      NULL|ArmVirtPkg/Library/ArmVirtPL031FdtClientLib/ArmVirtPL031FdtClientLib.inf\n', ''),
        ('DEFINE TTY_TERMINAL            = FALSE', 'DEFINE TTY_TERMINAL            = TRUE'),
        ('PcdVideoHorizontalResolution|1280', 'PcdVideoHorizontalResolution|1200'),
        ('PcdVideoVerticalResolution|800', 'PcdVideoVerticalResolution|500'),
        ('PcdSetupVideoHorizontalResolution|640', 'PcdSetupVideoHorizontalResolution|1200'),
        ('PcdSetupVideoVerticalResolution|480', 'PcdSetupVideoVerticalResolution|500'),
        ('  GCC:*_*_*_CC_FLAGS = -fno-jump-tables',
         '  GCC:*_*_*_CC_FLAGS = -fno-jump-tables -DARES_SHELL=1' + (' -DARES_SHELL_SIM=1' if sim else '') +
         (' -DARES_GIC_NOFIX=1' if sim and os.environ.get('ARES_GIC_NOFIX') else '')),
        ('      NULL|MdeModulePkg/Library/VarCheckUefiLib/VarCheckUefiLib.inf\n'
         '      NULL|EmbeddedPkg/Library/NvVarStoreFormattedLib/NvVarStoreFormattedLib.inf\n',
         '      NULL|MdeModulePkg/Library/VarCheckUefiLib/VarCheckUefiLib.inf\n'),
    ]:
        dsc = replace(dsc, old, new)
    dsc = replace(dsc, '  MdeModulePkg/Core/Dxe/DxeMain.inf {', '  ArmVirtPkg/Ares/DxeCore/DxeMain.inf {')
    # Drop every component the volume does not use, with its override block.
    keep = set(SHELL_MODULES) | {'ArmVirtPkg/PrePi/ArmVirtPrePiUniCoreRelocatable.inf'}
    pos = dsc.index('[Components.common]')
    out, skip = [], False
    for line in dsc[pos:].splitlines():
        bare = line.strip()
        if skip:
            skip = bare != '}'
            continue
        module = bare.split(' ')[0]
        if line.startswith('  ') and not line.startswith('   ') and module.endswith('.inf') and module not in keep:
            skip = bare.endswith('{')
            continue
        if bare.startswith('!include NetworkPkg'):
            continue
        out.append(line)
    contents['ArmVirtQemuKernel.dsc'] = dsc[:pos] + '\n'.join(out) + """
[Components.common]
  ArmVirtPkg/Ares/AresPlatformDxe.inf
  ArmVirtPkg/Ares/AresUfsDxe.inf
  ArmVirtPkg/Ares/AresAcpiDxe.inf
  ArmVirtPkg/Ares/AresTouchDxe.inf

[LibraryClasses.common.DXE_RUNTIME_DRIVER]
  DebugLib|MdePkg/Library/DxeRuntimeDebugLibSerialPort/DxeRuntimeDebugLibSerialPort.inf

[PcdsFixedAtBuild.common]
  gArmTokenSpaceGuid.PcdUefiShellDefaultBootEnable|TRUE
  gEfiMdeModulePkgTokenSpaceGuid.PcdEmuVariableNvModeEnable|TRUE
""" + ('' if sim else '  gArmTokenSpaceGuid.PcdMonitorConduitHvc|FALSE\n')   # The phone takes PSCI by SMC.


def render(src, profile='p03'):
    def original(name):
        return subprocess.check_output(['git', '-C', str(src), 'show',
                                        f'{PIN}:ArmVirtPkg/{name}'], text=True)

    fdf = original('ArmVirtQemuKernel.fdf')
    for before, after in [
        ('0x2f8000', '0x280000'),
        ('0x00000000|0x00008000', '0x00000000|0x00080000'),
        ('0x00008000|$(FVMAIN_COMPACT_SIZE)', '0x00080000|$(FVMAIN_COMPACT_SIZE)'),
        ('0xff, 0x1f, 0x00, 0x14', '0xff, 0xff, 0x01, 0x14'),
        ('code1: b 0x8000', 'code1: b 0x80000'),
        ('round it up to 32 KB', 'reserve 512 KiB including early diagnostics'),
    ]:
        fdf = replace(fdf, before, after)
    dsc = original('ArmVirtQemuKernel.dsc')
    # The SEC image runs before PcdDeviceTreeInitialBaseAddress is valid.
    # Do not let relocation debug output probe QEMU's hard-coded 0x40000000.
    pos = '  ArmVirtPkg/PrePi/ArmVirtPrePiUniCoreRelocatable.inf {\n    <LibraryClasses>\n'
    dsc = replace(dsc, pos, pos +
                  '      DebugLib|MdePkg/Library/BaseDebugLibNull/BaseDebugLibNull.inf\n'
                  '      SerialPortLib|MdePkg/Library/BaseSerialPortLibNull/BaseSerialPortLibNull.inf\n')
    inf = 'PrePi/ArmVirtPrePiUniCoreRelocatable.inf'
    module = replace(original(inf), '  FdtParser.c\n',
                     '  AresDispatch.c\n  AresSignal.c\n  AresScreen.c\n  AresDiag.h\n')
    flags = ' -fno-omit-frame-pointer -mno-omit-leaf-frame-pointer -fno-optimize-sibling-calls'
    module += '\n[BuildOptions]\n  GCC:*_GCC5_AARCH64_CC_FLAGS ='+flags+'\n  GCC:*_GCC5_AARCH64_DLINK_FLAGS ='+flags+'\n'
    if profile == 'display-timing':
        module = replace(module, 'CC_FLAGS ='+flags, 'CC_FLAGS ='+flags+' -DARES_DISPLAY_TIMING=1')
    if profile == 'display-relaxed':
        module = replace(module, 'CC_FLAGS ='+flags, 'CC_FLAGS ='+flags+
                         ' -DARES_DISPLAY_TIMING=1 -DARES_DISPLAY_RELAXED=1')
    if profile in ('display-retry', 'shell', 'shell-sim'):
        module = replace(module, 'CC_FLAGS ='+flags, 'CC_FLAGS ='+flags+
                         ' -DARES_DISPLAY_TIMING=1 -DARES_DISPLAY_RELAXED=1 -DARES_DISPLAY_RETRY=1')
    entry = 'PrePi/AArch64/ModuleEntryPoint.S'
    original_entry = original(entry)
    start = original_entry.index('  // Get ID of this CPU')
    end = original_entry.index('_NeverReturn:', start)
    asm = (HERE / 'AresEntry.S').read_text() + '\n' + original_entry[start:end] + '  b _NeverReturn\n'
    # Propagate errors explicitly, including those that DEBUG previously only asserted.
    pre = original('PrePi/PrePi.c')
    start = pre.index('VOID\nRelocatePeCoffImage (')
    tail = pre[start:].replace('VOID\nRelocatePeCoffImage (', 'BOOLEAN\nRelocatePeCoffImage (')
    tail = tail.replace('ASSERT_EFI_ERROR (Status);', 'if (EFI_ERROR (Status)) { return FALSE; }')
    tail = replace(tail, '  PeCoffLoaderGetImageInfo (&ImageContext);',
                   '  Status = PeCoffLoaderGetImageInfo (&ImageContext);\n'
                   '  if (RETURN_ERROR (Status)) { return FALSE; }')
    tail = replace(tail, '    PeCoffLoaderRelocateImage (&ImageContext);\n  }',
                   '    Status = PeCoffLoaderRelocateImage (&ImageContext);\n'
                   '    if (RETURN_ERROR (Status)) { return FALSE; }\n  }\n  return TRUE;')
    contents = {'ArmVirtQemuKernel.fdf': fdf, 'ArmVirtQemuKernel.dsc': dsc,
                inf: module, entry: asm, 'PrePi/PrePi.c': pre[:start] + tail}
    for name in ('AresDiag.h', 'AresDispatch.c', 'AresSignal.c', 'AresScreen.c', 'Logo.h'):
        contents['PrePi/' + name] = (HERE / name).read_text(encoding='utf-8')
    if profile in ('shell', 'shell-sim'):
        shell(src, original, replace, contents, profile == 'shell-sim')
    return contents


def main():
    src = Path(sys.argv[1]).resolve(strict=True)
    profile = sys.argv[2] if len(sys.argv) > 2 else 'p03'
    if profile not in ('p03', 'display-timing', 'display-relaxed', 'display-retry', 'shell', 'shell-sim'):
        raise SystemExit('Unknown overlay profile')
    dest = Path.cwd().resolve()
    stamp = dest / f'.stardust-{profile}.json'
    if dest == src or src in dest.parents or not stamp.is_file():
        raise SystemExit('Use build.sh with a separate WORKSPACE')
    manifest = json.loads(stamp.read_text())
    if manifest['base'] != PIN:
        raise SystemExit('Incorrect edk2 snapshot')
    package = dest / 'ArmVirtPkg'
    inputs = render(src, profile)
    hashes = {}
    for name, text in inputs.items():
        path = package / name
        if path.resolve() != path:
            raise SystemExit(f'Not a regular overlay path: {path}')
        if name in manifest['generated'] and (not path.is_file() or
                hashlib.sha256(path.read_bytes()).hexdigest() != manifest['generated'][name]):
            raise SystemExit(f'Preserve local edits first: {path}')
        hashes[name] = hashlib.sha256(text.encode()).hexdigest()
    for name, text in inputs.items():
        if hashes[name] != manifest['generated'].get(name):
            (package / name).parent.mkdir(parents=True, exist_ok=True)
            (package / name).write_bytes(text.encode())
    stamp.write_text(json.dumps({'base': PIN, 'generated': hashes}, indent=2) + '\n')


if __name__ == '__main__':
    main()
