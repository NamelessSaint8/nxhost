#!/usr/bin/env python3
"""Find the ARM entry points for nxhost's AArch32 SDK startup hooks."""

import argparse
import os
from pathlib import Path
import re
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
    b'_ZN2nn4diag6detail18OnAssertionFailureENS0_13AssertionTypeEPKcS4_S4_iS4_z',
    b'_ZN2nn4diag6detail10VAbortImplEPKcS3_S3_iPKNS_6ResultEPKNS_2os17UserExceptionInfoES3_St9__va_list',
    b'_ZN2nn4diag6detail5AbortEPKNS_6ResultE',
    b'_ZN2nn2fs25EnableGlobalFileDataCacheEPvj',
    b'_ZN2nn2fs6detail18IsEnabledAccessLogEj',
    b'_ZN2nn2fs6detail18IsEnabledAccessLogEv',
    b'_ZN2nn2oe20SetFocusHandlingModeENS0_17FocusHandlingModeE',
    b'_ZN2nn2oe38SetUserInactivityDetectionTimeExtendedEb',
    b'_ZN2nn2oe42SetOperationModeChangedNotificationEnabledEb',
    b'_ZN2nn2oe44SetPerformanceModeChangedNotificationEnabledEb',
    b'_ZN2nn2oe16GetOperationModeEv',
    b'_ZN2nn2oe18GetPerformanceModeEv',
    b'_ZN2nn2oe27GetDefaultDisplayResolutionEPiS1_',
    b'_ZN2nn2oe18GetDesiredLanguageEv',
    b'_ZN2nn2oe22PopNotificationMessageEv',
    b'_ZN2nn2oe25TryPopNotificationMessageEPj',
    b'_ZN2nn3apm27SetPerformanceConfigurationENS0_15PerformanceModeENS0_24PerformanceConfigurationE',
    b'_ZN2nn4time10InitializeEv',
    b'_ZN2nn4time13ClockSnapshot29CreateWithStandardSystemClockEPS1_',
    b'_ZN2nn4time23StandardUserSystemClock14GetCurrentTimeEPNS0_9PosixTimeE',
    b'_ZN2nn4time48CalculateStandardUserSystemClockDifferenceByUserERKNS0_13ClockSnapshotES3_',
    b'_ZN2nn6socket10InitializeERKNS0_6ConfigE',
    b'_ZN2nn4nifm10InitializeEv',
    b'_ZN2nn3ssl10InitializeEv',
    b'_ZN2nn5prepo10PlayReport4SaveERKNS_7account3UidE',
    b'_ZN2nn3web19ShowOfflineHtmlPageEPNS0_26OfflineHtmlPageReturnValueERKNS0_22ShowOfflineHtmlPageArgE',
    b'_ZN2nn7account10InitializeEv',
    b'_ZN2nn7account19OpenPreselectedUserEPNS0_10UserHandleE',
    b'_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE',
    b'_ZN2nn7account17GetLastOpenedUserEPNS0_3UidE',
    b'_ZN2nn7account8OpenUserEPNS0_10UserHandleERKNS0_3UidE',
    b'_ZN2nn7account9GetUserIdEPNS0_3UidERKNS0_10UserHandleE',
    b'_ZN2nn7account13ListOpenUsersEPiPNS0_3UidEi',
    b'_ZN2nn7account11GetNicknameEPNS0_8NicknameERKNS0_3UidE',
    b'_ZN2nn7account9CloseUserERKNS0_10UserHandleE',
    b'_ZN2nn5audio41GetActiveAudioDeviceChannelCountForOutputEv',
    b'_ZN2nn5audio24GetActiveAudioDeviceNameEPNS0_15AudioDeviceNameE',
    b'_ZN2nn2os33AttachReadableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE',
    b'_ZN2nn5audio32CreateAudioRendererManagerByHipcEv',
    b'_ZN2nn5audio31CreateAudioRendererManagerByDfcEv',
    b'_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutERKNS0_17AudioOutParameterE',
    b'_ZN2nn5audio19OpenDefaultAudioOutEPNS0_8AudioOutEPNS_2os11SystemEventERKNS0_17AudioOutParameterE',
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
    b'_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci',
    b'_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl',
    b'_ZN2nn2fs13ReadDirectoryEPxPNS0_14DirectoryEntryENS0_15DirectoryHandleEx',
    b'_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE',
    b'_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE',
    b'_ZN2nn2fs22GetDirectoryEntryCountEPxNS0_15DirectoryHandleE',
    b'_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc',
    b'_ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE',
    b'_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE',
    b'_ZN2nn2fs7UnmountEPKc',
    b'_ZN2nn2fs10CreateFileEPKcx',
    b'_ZN2nn2fs9WriteFileENS0_10FileHandleExPKvjRKNS0_11WriteOptionE',
    b'_ZN2nn2fs6CommitEPKc',
    b'_ZN2nn2fs9FlushFileENS0_10FileHandleE',
    b'_ZN2nn2fs11SetFileSizeENS0_10FileHandleEx',
    b'_ZN2nv18InitializeGraphicsEPvj',
    b'_ZN2nv9InitCheckEv',
    b'NvOsDrvOpen',
    b'NvOsDrvClose',
    b'NvOsDrvIoctl',
    b'NvOsDrvIoctl2',
    b'NvOsDrvIoctl3',
    b'NvOsDrvMapSharedMem',
    b'_Z17NvOsDrvQueryEventijPN2nn2os15SystemEventTypeE',
    b'_ZN2nn2am17GetSelfControllerEv',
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
    b'_ZN2nn3hid6detail21GetSixAxisSensorStateEPNS0_18SixAxisSensorStateERKNS0_19SixAxisSensorHandleE',
    b'_ZN2nn3hid23GetSixAxisSensorHandlesEPNS0_19SixAxisSensorHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE',
    b'_ZN2nn3hid18StartSixAxisSensorERKNS0_19SixAxisSensorHandleE',
    b'_ZN2nn3hid17StopSixAxisSensorERKNS0_19SixAxisSensorHandleE',
    b'_ZN2nn3hid25SetGyroscopeZeroDriftModeERKNS0_19SixAxisSensorHandleERKNS0_22GyroscopeZeroDriftModeE',
    b'_ZN2nn3hid25EnableSixAxisSensorFusionERKNS0_19SixAxisSensorHandleEb',
    b'_ZN2nn3hid25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE',
    b'_ZN2nn3hid25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE',
    b'_ZN2nn3hid6detail15PermitVibrationEb',
    b'_ZN2nn3hid6detail22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE',
    b'_ZN2nn3hid22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE',
    b'_ZN2nn3hid6detail19SendVibrationValuesEPKNS0_21VibrationDeviceHandleEPKNS0_14VibrationValueEi',
    b'_ZN2nn2oe15EnableRecordingEv',
    b'_ZN2nn2oe16DisableRecordingEv',
    b'_ZN2nn2oe30InitializeCopyrightFrameBufferEPvj',
    b'_ZN2nn2oe17SetCopyrightImageEPKvjiiiiNS0_16WindowOriginModeE',
    b'_ZN2nn2oe31EnterExitRequestHandlingSectionEv',
    b'_ZN2nn2oe31LeaveExitRequestHandlingSectionEv',
    b'_ZN2nn2oe27SetPerformanceConfigurationENS0_15PerformanceModeEi',
    b'_ZN2nn2vi19SetLayerScalingModeEPNS0_5LayerENS0_11ScalingModeE',
    b'_ZN2nn2vi12DestroyLayerEPNS0_5LayerE',
    b'_ZN2nn2vi12CloseDisplayEPNS0_7DisplayE',
    b'_ZN2nn2vi8FinalizeEv',
    b'_ZN2nn2fs10DeleteFileEPKc',
    b'_ZN2nn2fs10RenameFileEPKcS2_',
    b'_ZN2nn3hid18SendVibrationValueERKNS0_21VibrationDeviceHandleERKNS0_14VibrationValueE',
    b'_ZN2nn3hid21ShowControllerSupportEPNS0_27ControllerSupportResultInfoERKNS0_20ControllerSupportArgE',
})
OPUS_WORK_SIZE_PAIR = frozenset({
    '_ZN2nn5codec36GetHardwareOpusDecoderWorkBufferSizeEiii',
    '_ZN2nn5codec28GetOpusDecoderWorkBufferSizeEii',
})
NV_INIT_CHECK = '__nx_aarch32_nv_init_check'
NV_INIT_CHECK_PREFIX = bytes.fromhex('00482de90db0a0e108d04de274009fe500008fe00410d0e5000051e3')
MAIN_NAME = b'nnMain'
MOVIE_SYMBOLS = {
    label.encode(): kind for kind, label in re.findall(
        r'^A32_MOVIE_SYMBOL\((\w+), "([^"]+)"\)$',
        (Path(__file__).resolve().parents[1] / 'engine/host/aarch32/aarch32_movie_symbols.h').read_text(),
        re.MULTILINE,
    )
}
MOVIE_VTABLE = b'_ZTVN5movie7DecoderE'
MOVIE_ALIASES = {'CONSTRUCT_BASE': 'CONSTRUCT', 'DESTROY_BASE': 'DESTROY'}
# The bridge reads these Buffer fields directly. Require the SDK's own
# accessors to use the layout before emitting any decoder hooks.
MOVIE_BUFFER_LAYOUT = {
    b'_ZNK5movie6Buffer4DataEv': (0xe5901000, 0xe5900020, 0xe0800001, 0xe12fff1e),
    b'_ZNK5movie6Buffer4SizeEv': (0xe5900004, 0xe12fff1e),
    b'_ZNK5movie6Buffer8CapacityEv': (0xe5900014, 0xe12fff1e),
    b'_ZNK5movie6Buffer10GetNvnSyncEv': (0xe5900028, 0xe12fff1e),
}
# SDK 5.3 (Valkyria Chronicles) has no decoding into NVN textures: its Buffer ends before the sync
# word and the accessor does not exist. Absent is fine; present with other code still refuses.
MOVIE_BUFFER_OPTIONAL = {b'_ZNK5movie6Buffer10GetNvnSyncEv'}
ELF32_DYNAMIC = struct.Struct('<II')
ELF32_SYMBOL = struct.Struct('<IIIBBH')
DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT = 4, 5, 6, 10, 11
DT_SYMBOL_TAGS = frozenset({DT_HASH, DT_STRTAB, DT_SYMTAB, DT_STRSZ, DT_SYMENT})
STT_OBJECT, STT_FUNC = 1, 2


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
    names = INIT_NAMES | MOVIE_SYMBOLS.keys() | MOVIE_BUFFER_LAYOUT.keys()
    if plan.path.name == 'main':
        names |= {MAIN_NAME}
    max_name = max(map(len, names))
    text_end = plan.segments[0].file_size
    movie_rows = []
    movie_layout = set()
    movie_absent = set(MOVIE_BUFFER_OPTIONAL)
    for index in range(1, count):
        entry = symbols + index * ELF32_SYMBOL.size
        name, value, size, info, _, section = ELF32_SYMBOL.unpack_from(image, entry)
        if name >= str_size:
            raise ValueError(f'{plan.path}: symbol {index} has an invalid ELF32 string offset')
        start = strings + name
        end = image.find(b'\0', start, str_end)
        if end < 0:
            raise ValueError(f'{plan.path}: symbol {index} has an unterminated ELF32 name')
        if end - start > max_name or not section or info >> 4 not in (1, 2):
            continue
        label = bytes(image[start:end])
        if label == MOVIE_VTABLE and (info & 15) == STT_OBJECT:
            span_limit(plan, value, 12, 'AArch32 movie decoder vtable')
        elif (info & 15) != STT_FUNC or value & 3 or value + 4 > text_end or 0 < size < 4:
            continue
        # The first milestone hooks only 4-byte aligned A32 instructions.
        # Thumb symbols have bit 0 set and never produce an A32 row.
        if label not in names:
            continue
        if label in MOVIE_BUFFER_LAYOUT:
            movie_absent.discard(label)
            words = MOVIE_BUFFER_LAYOUT[label]
            if value + 4 * len(words) <= text_end and struct.unpack_from(f'<{len(words)}I', image, value) == words:
                movie_layout.add(label)
            continue
        first_word, = struct.unpack_from('<I', image, value)
        row = plan.address + value, first_word, label.decode('ascii')
        if label in MOVIE_SYMBOLS and label not in (b'_ZdlPv', b'_ZN2nn2os11SignalEventEPNS0_9EventTypeE'):
            movie_rows.append(row)
        else:
            yield row
    if movie_layout | movie_absent == MOVIE_BUFFER_LAYOUT.keys():
        yield from movie_rows

def internal_hooks(plan, image):
    if plan.path.name != 'sdk':
        return
    text = image[:plan.segments[0].file_size]
    found = []
    start = 0
    while True:
        offset = text.find(NV_INIT_CHECK_PREFIX, start)
        if offset < 0:
            break
        if not offset & 3:
            found.append(offset)
        start = offset + 1
    if len(found) > 1:
        raise ValueError(f'{plan.path}: ambiguous internal AArch32 nv::InitCheck signature')
    if found:
        first_word, = struct.unpack_from('<I', image, found[0])
        yield plan.address + found[0], first_word, NV_INIT_CHECK


def build_hooks(exefs):
    exefs = Path(exefs)
    check_npdm(exefs / 'main.npdm')
    address = CODE_BASE
    by_name, by_address = {}, {}
    movie = {}
    for name in MODULE_NAMES:
        path = exefs / name
        if name not in ('rtld', 'main') and not path.exists():
            continue
        plan, address = module_layout(path, address)
        image = read_module(plan)
        for hook in (*module_hooks(plan, image), *internal_hooks(plan, image)):
            guest, _, label = hook
            movie_kind = MOVIE_SYMBOLS.get(label.encode())
            if movie_kind:
                # A game may define its own operator delete (Valkyria Chronicles); the loader binds
                # every module to the first definition in load order.
                if movie_kind == 'DELETE' and movie_kind in movie:
                    continue
                movie.setdefault(movie_kind, set()).add(hook)
                continue
            if by_name.setdefault(label, hook) != hook or by_address.setdefault(guest, hook) != hook:
                raise ValueError(f'{path}: ambiguous AArch32 hook {label} at {guest:#x}')
    if not OPUS_WORK_SIZE_PAIR <= by_name.keys():
        for label in OPUS_WORK_SIZE_PAIR:
            by_name.pop(label, None)
    # Install the complete decoder takeover as a unit. A build can expose only
    # part of this SDK ABI, or omit the movie module altogether.
    required = set(MOVIE_SYMBOLS.values()) - MOVIE_ALIASES.keys()
    if required <= movie.keys() and all(len(rows) == 1 for rows in movie.values()):
        for kind, (hook,) in movie.items():
            guest, _, label = hook
            alias = MOVIE_ALIASES.get(kind)
            if alias and guest == next(iter(movie[alias]))[0]:
                continue
            if guest in by_address:
                raise ValueError(f'ambiguous AArch32 movie hook {label} at {guest:#x}')
            by_address[guest] = by_name[label] = hook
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
