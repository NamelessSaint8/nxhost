#!/usr/bin/env python3
"""Find the ARM entry points for nxhost's AArch32 SDK startup hooks."""

import argparse
import os
from pathlib import Path
import struct
import tempfile

from pack_aarch32 import CODE_BASE, MODULE_NAMES, check_npdm, module_layout, read_module


# The translated runner recognizes these exact AArch32 SDK signatures.
# AAPCS32 encodes size_t as "j", including in filesystem and audio calls.
INIT_NAMES = frozenset({
    b'nndiagStartup',
    b'_ZN2nn2oe10InitializeEv',
    b'_ZN2nn3aoc10InitializeEv',
    b'_ZN2nn3err26InitializeContextWriterApiEv',
    b'_ZN2nn2fs24InitializeForApplicationEv',
    b'_ZN2nn4pctl10InitializeEv',
    b'_ZN2nn4diag34InitializeApplicationAbortObserverEv',
    b'_ZN2nn2fs25EnableGlobalFileDataCacheEPvj',
    b'_ZN2nn2oe20SetFocusHandlingModeENS0_17FocusHandlingModeE',
    b'_ZN2nn2oe38SetUserInactivityDetectionTimeExtendedEb',
    b'_ZN2nn2oe42SetOperationModeChangedNotificationEnabledEb',
    b'_ZN2nn2oe16GetOperationModeEv',
    b'_ZN2nn2oe18GetDesiredLanguageEv',
    b'_ZN2nn2oe22PopNotificationMessageEv',
    b'_ZN2nn3apm27SetPerformanceConfigurationENS0_15PerformanceModeENS0_24PerformanceConfigurationE',
    b'_ZN2nn4time10InitializeEv',
    b'_ZN2nn4time13ClockSnapshot29CreateWithStandardSystemClockEPS1_',
    b'_ZN2nn4time23StandardUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE',
    b'_ZN2nn4time48CalculateStandardUserSystemClockDifferenceByUserERKNS0_13ClockSnapshotES3_',
    b'_ZN2nn6socket10InitializeERKNS0_6ConfigE',
    b'_ZN2nn4nifm10InitializeEv',
    b'_ZN2nn3ssl10InitializeEv',
    b'_ZN2nn5prepo10PlayReport4SaveERKNS_7account3UidE',
    b'_ZN2nn7account10InitializeEv',
    b'_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE',
    b'_ZN2nn7account17GetLastOpenedUserEPNS0_3UidE',
    b'_ZN2nn7account8OpenUserEPNS0_10UserHandleERKNS0_3UidE',
    b'_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE',
    b'_ZN2nn7account13ListOpenUsersEPiPNS0_3UidEi',
    b'_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE',
    b'_ZN2nn7account9CloseUserERKNS0_10UserHandleE',
    b'_ZN2nn5audio41GetActiveAudioDeviceChannelCountForOutputEv',
    b'_ZN2nn5audio24GetActiveAudioDeviceNameEPNS0_15AudioDeviceNameE',
    b'_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutERKNS0_17AudioOutParameterE',
    b'_ZN2nn5audio13StartAudioOutEPNS0_8AudioOutE',
    b'_ZN2nn5audio12StopAudioOutEPNS0_8AudioOutE',
    b'_ZN2nn5audio13CloseAudioOutEPNS0_8AudioOutE',
    b'_ZN2nn5audio20AppendAudioOutBufferEPNS0_8AudioOutEPNS0_14AudioOutBufferE',
    b'_ZN2nn5audio25GetReleasedAudioOutBufferEPNS0_8AudioOutE',
    b'_ZN2nn5audio16GetAudioOutStateEPKNS0_8AudioOutE',
    b'_ZN2nn5codec36GetHardwareOpusDecoderWorkBufferSizeEiii',
    b'_ZN2nn5codec28GetOpusDecoderWorkBufferSizeEii',
    b'_ZN2nn2fs22QueryMountRomCacheSizeEPj',
    b'_ZN2nn2fs8MountRomEPKcPvj',
    b'_ZN2nn2fs8MountRomEPKc',
    b'_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci',
    b'_ZN2nn2fs11GetFileSizeEPxNS0_10FileHandleE',
    b'_ZN2nn2fs8ReadFileEPjNS0_10FileHandleExPvj',
    b'_ZN2nn2fs8ReadFileENS0_10FileHandleExPvj',
    b'_ZN2nn2fs9CloseFileENS0_10FileHandleE',
    b'_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc',
    b'_ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE',
    b'_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE',
    b'_ZN2nn2fs10CreateFileEPKcx',
    b'_ZN2nn2fs9WriteFileENS0_10FileHandleExPKvjRKNS0_11WriteOptionE',
    b'_ZN2nn2fs6CommitEPKc',
    b'_ZN2nn2fs9FlushFileENS0_10FileHandleE',
    b'_ZN2nn2fs11SetFileSizeENS0_10FileHandleEx',
    b'_ZN2nv18InitializeGraphicsEPvj',
    b'_ZN2nn2vi10InitializeEv',
    b'_ZN2nn2vi18OpenDefaultDisplayEPPNS0_7DisplayE',
    b'_ZN2nn2vi11CreateLayerEPPNS0_5LayerEPNS0_7DisplayE',
    b'_ZN2nn2vi15GetNativeWindowEPPvPNS0_5LayerE',
    b'nvnBootstrapLoader',
    b'_ZN2nn3hid14InitializeNpadEv',
    b'_ZN2nn3hid24SetSupportedNpadStyleSetENS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE',
    b'_ZN2nn3hid22SetSupportedNpadIdTypeEPKjj',
    b'_ZN2nn3hid18SetNpadJoyHoldTypeENS0_15NpadJoyHoldTypeE',
    b'_ZN2nn3hid27BindNpadStyleSetUpdateEventERKjPNS_2os15SystemEventTypeENS3_14EventClearModeE',
    b'_ZN2nn3hid15GetNpadStyleSetERKj',
    b'_ZN2nn3hid24GetSupportedNpadStyleSetEv',
    b'_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj',
    b'_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj',
    b'_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj',
    b'_ZN2nn3hid21InitializeTouchScreenEv',
    b'_ZN2nn3hid20GetTouchScreenStatesILj16EEEiPNS0_16TouchScreenStateIXT_EEEi',
    b'_ZN2nn3hid22GetSixAxisSensorStatesEPNS0_18SixAxisSensorStateEiRKNS0_19SixAxisSensorHandleE',
    b'_ZN2nn3hid23GetSixAxisSensorHandlesEPNS0_19SixAxisSensorHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE',
    b'_ZN2nn3hid18StartSixAxisSensorERKNS0_19SixAxisSensorHandleE',
    b'_ZN2nn3hid17StopSixAxisSensorERKNS0_19SixAxisSensorHandleE',
    b'_ZN2nn3hid25SetGyroscopeZeroDriftModeERKNS0_19SixAxisSensorHandleERKNS0_22GyroscopeZeroDriftModeE',
    b'_ZN2nn3hid25EnableSixAxisSensorFusionERKNS0_19SixAxisSensorHandleEb',
    b'_ZN2nn3hid25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE',
    b'_ZN2nn3hid25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE',
    b'_ZN2nn3hid6detail19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi',
})
OPUS_WORK_SIZE_PAIR = frozenset({
    '_ZN2nn5codec36GetHardwareOpusDecoderWorkBufferSizeEiii',
    '_ZN2nn5codec28GetOpusDecoderWorkBufferSizeEii',
})
MAIN_NAME = b'nnMain'
ELF32_DYNAMIC = struct.Struct('<II')
ELF32_SYMBOL = struct.Struct('<IIIBBH')
DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT = 4, 5, 6, 10, 11
DT_SYMBOL_TAGS = frozenset({DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT})
STT_FUNC = 2


def span_limit(plan, offset, size, what):
    """Return the end of the initialized segment containing the span."""
    for segment in plan.segments:
        start = segment.address - plan.address
        end = start + segment.file_size
        if start <= offset <= end and size <= end - offset:
            return end
    raise ValueError(f'{plan.path}: {what} is outside the initialized NSO segments')


def dynamic_tags(plan, image):
    mod0, = struct.unpack_from('<I', image, 4)
    span_limit(plan, mod0, 8, 'MOD0 header')
    if image[mod0:mod0 + 4] != b'MOD0':
        raise ValueError(f'{plan.path}: missing MOD0 header')
    displacement, = struct.unpack_from('<i', image, mod0 + 4)
    dynamic = mod0 + displacement
    size = ELF32_DYNAMIC.size
    end = span_limit(plan, dynamic, size, 'ELF32 dynamic table')
    tags = {}
    for offset in range(dynamic, end - size + 1, size):
        tag, value = ELF32_DYNAMIC.unpack_from(image, offset)
        if not tag:
            return tags
        if tag in DT_SYMBOL_TAGS:
            if tag in tags:
                raise ValueError(f'{plan.path}: duplicate ELF32 dynamic symbol tag {tag}')
            tags[tag] = value
    raise ValueError(f'{plan.path}: unterminated ELF32 dynamic table')


def module_hooks(plan, image):
    tags = dynamic_tags(plan, image)
    if not tags:
        return
    if tags.keys() != DT_SYMBOL_TAGS or tags[DT_SYMENT] != ELF32_SYMBOL.size:
        raise ValueError(f'{plan.path}: incomplete or invalid ELF32 dynamic symbol metadata')
    hashes, strings, symbols, str_size = (tags[key] for key in (DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ))
    span_limit(plan, hashes, 8, 'ELF32 symbol hash header')
    buckets, count = struct.unpack_from('<II', image, hashes)
    if not buckets or not count or not str_size:
        raise ValueError(f'{plan.path}: empty ELF32 hash or string table')
    span_limit(plan, hashes, 4 * (2 + buckets + count), 'ELF32 symbol hash table')
    span_limit(plan, symbols, count * ELF32_SYMBOL.size, 'ELF32 symbol table')
    span_limit(plan, strings, str_size, 'ELF32 symbol string table')
    str_end = strings + str_size
    names = INIT_NAMES | {MAIN_NAME} if plan.path.name == 'main' else INIT_NAMES
    max_name = max(map(len, names))
    text_end = plan.segments[0].file_size
    for index in range(1, count):
        entry = symbols + index * ELF32_SYMBOL.size
        name, value, size, info, _, section = ELF32_SYMBOL.unpack_from(image, entry)
        if name >= str_size:
            raise ValueError(f'{plan.path}: symbol {index} has an invalid ELF32 string offset')
        start = strings + name
        end = image.find(b'\0', start, str_end)
        if end < 0:
            raise ValueError(f'{plan.path}: symbol {index} has an unterminated ELF32 name')
        if end - start > max_name or not section or (info & 15) != STT_FUNC or info >> 4 not in (1, 2):
            continue
        label = bytes(image[start:end])
        # The first milestone hooks only 4-byte aligned A32 instructions.
        # Thumb symbols have bit 0 set and never produce an A32 row.
        if label not in names or value & 3 or value + 4 > text_end or 0 < size < 4:
            continue
        first_word, = struct.unpack_from('<I', image, value)
        yield plan.address + value, first_word, label.decode('ascii')


def build_hooks(exefs):
    exefs = Path(exefs)
    check_npdm(exefs / 'main.npdm')
    address = CODE_BASE
    by_name, by_address = {}, {}
    for name in MODULE_NAMES:
        path = exefs / name
        if name not in ('rtld', 'main') and not path.exists():
            continue
        plan, address = module_layout(path, address)
        for hook in module_hooks(plan, read_module(plan)):
            guest, _, label = hook
            if by_name.setdefault(label, hook) != hook or by_address.setdefault(guest, hook) != hook:
                raise ValueError(f'{path}: ambiguous AArch32 hook {label} at {guest:#x}')
    if not OPUS_WORK_SIZE_PAIR <= by_name.keys():
        for label in OPUS_WORK_SIZE_PAIR:
            by_name.pop(label, None)
    return sorted(by_name.values())


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exefs', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args(argv)
    try:
        inputs = tuple(args.exefs / name for name in (*MODULE_NAMES, 'main.npdm'))
        if any(args.output.resolve() == path.resolve() for path in inputs):
            raise ValueError('the AArch32 hook table needs a separate output path')
        hooks = build_hooks(args.exefs)
        with tempfile.TemporaryDirectory(dir=args.output.parent) as staging:
            partial = Path(staging) / args.output.name
            partial.write_bytes(''.join(f'{guest:08x}\t{first:08x}\t{name}\n' for guest, first, name in hooks).encode('ascii'))
            os.replace(partial, args.output)
    except (OSError, ValueError) as error:
        parser.exit(1, f'[RED] {error}\n')
    print(f'Wrote {len(hooks)} AArch32 SDK entries into {args.output}')


if __name__ == '__main__':
    main()
