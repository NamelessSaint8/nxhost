// nn::chat: the parts of the chat library a Switch 2 title initialises at start-up. Local and remote camera video storage are chat's own capture paths,
// and Mario Kart World feeds the handles they hand back into NVN2: main+0xd32318 asks for an image handle, puts it in an NVNnativeImageBuilder and
// initialises a texture from it, so a handle has to name a real picture -- nvnTextureInitializeFromNativeImage resolves it through dm_native_image,
// which knows only pools (hle_codec_video.c). Each storage therefore owns a one-picture pool of its own instead of answering with nothing behind it,
// and the picture is the host's: no camera exists, so nothing ever writes into it.
#include "hle.h"

typedef struct { uint32_t handle, w, h; } cam_pic;
static cam_pic g_cam_local, g_cam_remote;

static Result cam_init(cam_pic *c, const char *which, void *type, int w, int h, int fmt, void *buffer, size_t size) {
    if (!c->handle && w > 0 && h > 0) {
        c->handle = dm_picture_pool_new((uint32_t)w, (uint32_t)h);   // resolved by dm_native_image
        c->w = (uint32_t)w; c->h = (uint32_t)h;
    }
    static int n;
    if (n++ < 8)
        LOG("[chat] Initialize%sCameraVideoStorage(type %p, %dx%d fmt %d, buf %p, %#zx) -> picture handle %#x", which, type, w, h, fmt, buffer, size,
            c->handle);
    return c->handle ? RES_OK : RES_FAIL;
}

HLE_FORCE("_ZN2nn4chat33InitializeLocalCameraVideoStorageEPNS0_20LocalCameraVideoTypeEiiiPvm",
          "the host's own picture stands in for the camera's: this title hands its handle to NVN2", Result, h_chat_InitLocal, void *type, int w, int h,
          int fmt, void *buffer, size_t size) {
    return cam_init(&g_cam_local, "Local", type, w, h, fmt, buffer, size);
}

HLE_FORCE("_ZN2nn4chat34InitializeRemoteCameraVideoStorageEPNS0_21RemoteCameraVideoTypeEiiiPvm",
          "the host's own picture stands in for the remote camera's", Result, h_chat_InitRemote, void *type, int w, int h, int fmt, void *buffer,
          size_t size) {
    return cam_init(&g_cam_remote, "Remote", type, w, h, fmt, buffer, size);
}

HLE_FORCE("_ZN2nn4chat25GetLocalCameraImageHandleEPKNS0_20LocalCameraVideoTypeEi", "the picture the local storage owns", uint32_t,
          h_chat_LocalHandle, const void *type, int index) {
    (void)type; (void)index;
    static int n;
    if (n++ < 8) LOG("[chat] GetLocalCameraImageHandle -> %#x (%ux%u)", g_cam_local.handle, g_cam_local.w, g_cam_local.h);
    return g_cam_local.handle;
}

HLE_FORCE("_ZN2nn4chat26GetRemoteCameraImageHandleEPKNS0_21RemoteCameraVideoTypeEi", "the picture the remote storage owns", uint32_t,
          h_chat_RemoteHandle, const void *type, int index) {
    (void)type; (void)index;
    static int n;
    if (n++ < 8) LOG("[chat] GetRemoteCameraImageHandle -> %#x (%ux%u)", g_cam_remote.handle, g_cam_remote.w, g_cam_remote.h);
    return g_cam_remote.handle;
}

// Star Fox (SDK 21.4.4) asks after the chat from its title screen on: who is chatting, the room, the sharing key, the virtual camera (what the game shows the other members instead of its
// screen), the members' audio levels, the camera streams and the full-screen sections. The SDK's versions go through the service object Initialize would have made: GetChattingUid read a null
// (sdk+0x6be4d4, from main+0xb57a9d0). No chat here: nobody is chatting (a zero Uid), there is no room (GetRoomInfo fails), the camera and sharing calls succeed and do nothing
typedef struct { uint64_t a, b; } chat_uid_t;   // nn::account::Uid, returned in two registers
HLE_FORCE("_ZN2nn4chat14GetChattingUidEv", "GameChat: the chatting user; nobody (a zero Uid)", chat_uid_t, h_chat_ChattingUid, void) { return (chat_uid_t){0, 0}; }
HLE_FORCE("_ZN2nn4chat11GetRoomInfoEPNS0_8RoomInfoE", "GameChat room: none (fails, the header written as an empty room)", Result, h_chat_RoomInfo, void *info) {
    // Mario Kart World (main+0x2996750) ignores the result, reads the member count at +0x38 and walks members from +0x40 (0x10 each): left as it was, a stack
    // buffer's garbage count walked off the stack. Both callers read the SDK's one RoomInfo, so its first 0x40 bytes are inside the structure for every game.
    if (info) memset(info, 0, 0x40);
    static int once; if (!once++) LOG("chat: GetRoomInfo with no chat room: fails"); return RES_FAIL;   // the chat library's real result is not known; the game reads any failure as "not in a room"
}
HLE_FORCE("_ZN2nn4chat13SetSharingKeyERKNS0_10SharingKeyE", "GameChat sharing key: kept nowhere (no chat)", Result, h_chat_SetKey, const void *key) { (void)key; return RES_OK; }
HLE_FORCE("_ZN2nn4chat15ClearSharingKeyEv", "GameChat sharing key cleared (no chat)", void, h_chat_ClearKey, void) {}
HLE_FORCE("_ZN2nn4chat13ShowChatStartERKNS_7account3UidE", "GameChat start applet: not shown (no chat)", Result, h_chat_ShowStart, const void *uid) { (void)uid; return RES_OK; }
HLE_FORCE("_ZN2nn4chat22ShowCameraSharingGuideEv", "GameChat camera sharing guide: not shown", Result, h_chat_ShowGuide, void) { return RES_OK; }
HLE_FORCE("_ZN2nn4chat28ShowLocalCameraConfigurationENS0_25CameraImageProcessingModeE", "GameChat camera configuration applet: not shown", Result, h_chat_ShowCamCfg, int mode) { (void)mode; return RES_OK; }
HLE_FORCE("_ZN2nn4chat44GetCameraImageProcessingModeForVirtualCameraEv", "GameChat camera image processing mode: the default", int, h_chat_CamMode, void) { return 0; }
HLE_FORCE("_ZN2nn4chat22GetRealtimeAudioLevelsEPNS0_10AudioLevelEiPKNS_7account23NetworkServiceAccountIdEi", "GameChat members' audio levels: no members, none written", int, h_chat_AudioLevels,
          void *levels, int n, const void *ids, int nids) { (void)levels; (void)n; (void)ids; (void)nids; return 0; }
HLE_FORCE("_ZN2nn4chat23InitializeVirtualCameraEPNS0_17VirtualCameraTypeE", "GameChat virtual camera: nothing to show it to", Result, h_chat_VcamInit, void *cam) { (void)cam; return RES_OK; }
HLE_FORCE("_ZN2nn4chat21FinalizeVirtualCameraEPNS0_17VirtualCameraTypeE", "GameChat virtual camera finalized", void, h_chat_VcamFini, void *cam) { (void)cam; }
HLE_FORCE("_ZN2nn4chat19EnableVirtualCameraEPNS0_17VirtualCameraTypeE", "GameChat virtual camera enabled: nothing to show it to", Result, h_chat_VcamOn, void *cam) { (void)cam; return RES_OK; }
HLE_FORCE("_ZN2nn4chat20DisableVirtualCameraEPNS0_17VirtualCameraTypeE", "GameChat virtual camera disabled", Result, h_chat_VcamOff, void *cam) { (void)cam; return RES_OK; }
HLE_FORCE("_ZN2nn4chat43SetVirtualCameraContainPhotographedContentsEPNS0_17VirtualCameraTypeEb", "GameChat virtual camera flag: kept nowhere", void, h_chat_VcamPhoto, void *cam, unsigned on) { (void)cam; (void)on; }
HLE_FORCE("_ZN2nn4chat34GetVirtualCameraNativeWindowHandleEPKNS0_17VirtualCameraTypeE", "GameChat virtual camera window: none", uint64_t, h_chat_VcamWindow, const void *cam) {
    (void)cam; static int once; if (!once++) LOG("chat: GetVirtualCameraNativeWindowHandle: no window (0)"); return 0;
}
HLE_FORCE("_ZN2nn4chat25StartLocalCameraStreamingEv", "GameChat local camera streaming: no camera, nothing streams", Result, h_chat_LocalStart, void) { return RES_OK; }
HLE_FORCE("_ZN2nn4chat24StopLocalCameraStreamingEv", "GameChat local camera streaming stopped", Result, h_chat_LocalStop, void) { return RES_OK; }
HLE_FORCE("_ZN2nn4chat26StartRemoteCameraStreamingERKNS_7account23NetworkServiceAccountIdE", "GameChat remote camera streaming: no members", Result, h_chat_RemoteStart, const void *id) { (void)id; return RES_OK; }
HLE_FORCE("_ZN2nn4chat25StopRemoteCameraStreamingERKNS_7account23NetworkServiceAccountIdE", "GameChat remote camera streaming stopped", Result, h_chat_RemoteStop, const void *id) { (void)id; return RES_OK; }
HLE_FORCE("_ZN2nn4chat27RequestNextLocalCameraImageEPNS_2gs16NativeSyncHandleEPNS0_20LocalCameraVideoTypeEiS2_", "GameChat next local camera image: none comes (fails)", Result, h_chat_LocalNext,
          void *sync, void *type, int i, void *sync2) { (void)sync; (void)type; (void)i; (void)sync2; return RES_FAIL; }
HLE_FORCE("_ZN2nn4chat28RequestNextRemoteCameraImageEPNS_2gs16NativeSyncHandleEPNS0_21RemoteCameraVideoTypeEiS2_RKNS_7account23NetworkServiceAccountIdE", "GameChat next remote camera image: none comes (fails)",
          Result, h_chat_RemoteNext, void *sync, void *type, int i, void *sync2, const void *id) { (void)sync; (void)type; (void)i; (void)sync2; (void)id; return RES_FAIL; }
HLE_FORCE("_ZN2nn4chat46BeginFullScreenWithLocalCameraAvailableSectionEb", "GameChat full-screen section begun: no chat to tell", Result, h_chat_FullBegin, unsigned on) { (void)on; return RES_OK; }
HLE_FORCE("_ZN2nn4chat44EndFullScreenWithLocalCameraAvailableSectionEv", "GameChat full-screen section ended", void, h_chat_FullEnd, void) {}
