#include "aarch32_boot_ipc.h"
#include "aarch32_boot_svc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    SVC_CLOSE_HANDLE = 0x16,
    SVC_CONNECT_TO_NAMED_PORT = 0x1f,
    SVC_SEND_SYNC_REQUEST = 0x21,
    SERVICE_MANAGER = 1,
    SERVICE_LOG_MANAGER,
    SERVICE_LOGGER,
    SERVICE_APM_MANAGER,
    SERVICE_APM_SESSION,
    SERVICE_CSRNG,
    SERVICE_FSP,
    SERVICE_AUDOUT_MANAGER,
    SERVICE_AUDOUT,
    SESSION_BASE = 0xd1000,
    TLS_COMMAND_SIZE = 0x100,
    REPLY_WORDS = 16,
    CMIF_CLOSE = 2,
    CMIF_REQUEST = 4,
    CMIF_REQUEST_WITH_CONTEXT = 6,
    CMIF_CONTROL = 5,
    CMIF_CONTROL_WITH_CONTEXT = 7,
    TIPC_CLOSE = 15,
    TIPC_REGISTER_CLIENT = 16,
    TIPC_GET_SERVICE = 17,
    CMIF_INPUT_MAGIC = 0x49434653,
    CMIF_OUTPUT_MAGIC = 0x4f434653,
    CMIF_CONVERT_TO_DOMAIN = 0,
    CMIF_QUERY_POINTER_BUFFER = 3,
    DOMAIN_ROOT_OBJECT = 1,
    DOMAIN_SEND = 1,
    DOMAIN_CLOSE = 2,
    HIPC_MOVE_HANDLE = 1 << 5,
};

#define HIPC_SPECIAL UINT32_C(0x80000000)

struct message {
    const uint8_t *bytes;
    uint32_t type, special;
    size_t raw_start, raw_end, cmif_start;
};

static uint32_t word(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int fail(struct dm_a32_boot_ipc *ipc, const char *message)
{
    snprintf(ipc->last_error, sizeof ipc->last_error, "%s", message);
    return -1;
}

static struct dm_a32_boot_ipc_session *session_at(struct dm_a32_boot_ipc_session *sessions, uint32_t handle)
{
    uint32_t slot = handle - SESSION_BASE;
    return slot < DM_A32_BOOT_IPC_SESSIONS && sessions[slot].service ? &sessions[slot] : NULL;
}

static uint32_t open_session(struct dm_a32_boot_ipc_session *sessions, uint8_t service)
{
    for (unsigned slot = 0; slot < DM_A32_BOOT_IPC_SESSIONS; ++slot) {
        if (sessions[slot].service) continue;
        sessions[slot] = (struct dm_a32_boot_ipc_session){ .service = service };
        return SESSION_BASE + slot;
    }
    return 0;
}

static uint32_t next_child_object(struct dm_a32_boot_ipc_session *session)
{
    for (unsigned id = 2; id < 32; ++id) {
        uint32_t bit = UINT32_C(1) << id;
        if (session->child_objects & bit) continue;
        session->child_objects |= bit;
        return id;
    }
    return 0;
}

static int decode_message(const uint8_t bytes[TLS_COMMAND_SIZE], struct message *m)
{
    uint32_t first = word(bytes);
    uint32_t second = word(bytes + 4);
    uint32_t special = 0;
    size_t data = 8;
    if (second & HIPC_SPECIAL) {
        special = word(bytes + data);
        data += 4 * (1 + 2 * (special & 1) + ((special >> 1) & 15) + ((special >> 5) & 15));
    }
    size_t descriptors = 8 * ((first >> 16) & 15);
    for (unsigned shift = 20; shift < 32; shift += 4)
        descriptors += 12 * ((first >> shift) & 15);
    data += descriptors;
    size_t end = data + 4 * (second & 0x3ff);
    if (end > TLS_COMMAND_SIZE) return -1;
    *m = (struct message){ bytes, first & 0xffff, special, data, end, (data + 15) & ~(size_t)15 };
    return 0;
}

static void cmif_reply(uint32_t reply[REPLY_WORDS], uint32_t version, uint32_t token,
                       uint32_t move_handle, int domain, const uint32_t *output);

static int handle_sm(struct dm_a32_boot_ipc *ipc, struct dm_a32_boot_ipc_session *sessions,
                     struct dm_a32_boot_ipc_session *session, const struct message *m,
                     uint32_t reply[REPLY_WORDS])
{
    if (m->type == TIPC_CLOSE && m->raw_start == 8 && m->raw_end == 8)
        return 0;
    if (m->type == TIPC_REGISTER_CLIENT && m->special == 1 && m->raw_start == 20 && m->raw_end == 20) {
        session->registered = 1;
        reply[1] = 1;
        return 0;  /* TIPC raw data is one Result word. */
    }
    uint32_t version = 0, token = 0, service_words[2] = {0};
    int legacy = m->type == CMIF_REQUEST || m->type == CMIF_REQUEST_WITH_CONTEXT;
    if (legacy) {
        size_t cmif = m->cmif_start;
        if (cmif + 16 > m->raw_end || word(m->bytes + cmif) != CMIF_INPUT_MAGIC)
            return fail(ipc, "invalid legacy sm CMIF header");
        version = word(m->bytes + cmif + 4);
        token = word(m->bytes + cmif + 12);
        switch (word(m->bytes + cmif + 8)) {
        case 0:
            session->registered = 1;
            cmif_reply(reply, version, token, 0, 0, NULL);
            return 0;
        case 1:
            if (!session->registered || cmif + 24 > m->raw_end)
                return fail(ipc, "legacy sm GetService without registration or service name");
            service_words[0] = word(m->bytes + cmif + 16);
            service_words[1] = word(m->bytes + cmif + 20);
            break;
        default:
            return fail(ipc, "unsupported legacy sm CMIF command");
        }
    } else if (m->type == TIPC_GET_SERVICE && session->registered &&
               m->raw_start == 8 && m->raw_end == 16) {
        memcpy(service_words, m->bytes + 8, sizeof service_words);
    } else {
        snprintf(ipc->last_error, sizeof ipc->last_error,
                 "unsupported sm request type=%u special=%u raw=%u..%u registered=%u",
                 m->type, m->special, (unsigned)m->raw_start, (unsigned)m->raw_end, session->registered);
        return -1;
    }
    uint8_t service_kind;
    if (!memcmp(service_words, "lm\0\0\0\0\0", 8)) {
        service_kind = SERVICE_LOG_MANAGER;
    } else if (!memcmp(service_words, "apm\0\0\0\0", 8)) {
        service_kind = SERVICE_APM_MANAGER;
    } else if (!memcmp(service_words, "csrng\0\0", 8)) {
        service_kind = SERVICE_CSRNG;
    } else if (!memcmp(service_words, "fsp-srv", 7)) {
        service_kind = SERVICE_FSP;
    } else if (!memcmp(service_words, "audout:u", 8)) {
        service_kind = SERVICE_AUDOUT_MANAGER;
    } else {
        char service[9] = {0};
        for (unsigned i = 0; i < 8 && ((const uint8_t *)service_words)[i]; ++i) {
            uint8_t c = ((const uint8_t *)service_words)[i];
            service[i] = c >= 32 && c < 127 ? (char)c : '?';
        }
        snprintf(ipc->last_error, sizeof ipc->last_error, "unsupported sm service %.8s", service);
        return -1;
    }
    uint32_t handle = open_session(sessions, service_kind);
    if (!handle) return fail(ipc, "bootstrap IPC session table is full");
    if (legacy)
        cmif_reply(reply, version, token, handle, 0, NULL);
    else {
        reply[1] = HIPC_SPECIAL | 1;
        reply[2] = HIPC_MOVE_HANDLE;
        reply[3] = handle;
    }
    return 0;
}

static void cmif_reply(uint32_t reply[REPLY_WORDS], uint32_t version, uint32_t token,
                       uint32_t move_handle, int domain, const uint32_t *output)
{
    size_t cmif = domain ? 8 : 4;
    size_t raw_start = move_handle ? 4 : 2;
    reply[1] = (uint32_t)(cmif + 4 + (output != NULL) - raw_start);
    if (move_handle) {
        reply[1] |= HIPC_SPECIAL;
        reply[2] = HIPC_MOVE_HANDLE;
        reply[3] = move_handle;
    }
    reply[cmif] = CMIF_OUTPUT_MAGIC;
    reply[cmif + 1] = version;
    reply[cmif + 3] = token;
    if (output) reply[cmif + 4] = *output;
}

static int open_cmif_object(struct dm_a32_boot_ipc *ipc, struct dm_a32_boot_ipc_session *sessions,
                            struct dm_a32_boot_ipc_session *session, uint8_t service,
                            uint32_t version, uint32_t token, uint32_t reply[REPLY_WORDS])
{
    if (session->domain) {
        uint32_t id = next_child_object(session);
        if (!id) return fail(ipc, "bootstrap IPC domain table is full");
        reply[4] = 1;
        cmif_reply(reply, version, token, 0, 1, &id);
    } else {
        uint32_t handle = open_session(sessions, service);
        if (!handle) return fail(ipc, "bootstrap IPC session table is full");
        cmif_reply(reply, version, token, handle, 0, NULL);
    }
    return 0;
}

static int writable_guest_range(struct dm_a32_boot_ipc *ipc, uint64_t address, uint64_t end)
{
    const uint64_t address_space = UINT64_C(1) << 32;
    while (address < end) {
        struct dm_a32_memory_info region = {0};
        if (ipc->query_memory(ipc->context, (uint32_t)address, &region) || !(region.permission & 2) ||
            region.base > address || region.size <= address - region.base ||
            region.size > address_space - region.base)
            return 0;
        address = region.base + region.size;
    }
    return 1;
}

static int random_output(struct dm_a32_boot_ipc *ipc, const struct message *m)
{
    // csrng::GenerateRandomBytes takes one writable MapAlias (B) descriptor.
    // An AArch32 process cannot supply a high address or any size above 4 GiB.
    if ((word(m->bytes) & 0xffff0000) != 0x01000000 || m->raw_start != 20 ||
        (word(m->bytes + 4) & 0x3c00) || word(m->bytes + 16))
        return fail(ipc, "csrng requires one AArch32 MapAlias output buffer");
    uint64_t size = word(m->bytes + 8);
    uint64_t address = word(m->bytes + 12);
    uint64_t end = address + size;
    if (end > (UINT64_C(1) << 32) || (size && !address))
        return fail(ipc, "csrng output exceeds the AArch32 address space");
    if (size && (!ipc->query_memory || !writable_guest_range(ipc, address, end)))
        return fail(ipc, "csrng output is outside writable guest memory");
    uint8_t random_bytes[4096];
    while (address < end) {
        size_t count = end - address < sizeof random_bytes ? (size_t)(end - address) : sizeof random_bytes;
        arc4random_buf(random_bytes, count);
        if (ipc->write_memory(ipc->context, (uint32_t)address, random_bytes, count))
            return fail(ipc, "cannot write csrng output to guest memory");
        address += count;
    }
    return 0;
}

static int handle_cmif(struct dm_a32_boot_ipc *ipc, struct dm_a32_boot_ipc_session *sessions,
                       struct dm_a32_boot_ipc_session *session, const struct message *m,
                       uint32_t configurations[2], uint32_t reply[REPLY_WORDS])
{
    if (m->type == CMIF_CLOSE && m->raw_start == 8 && m->raw_end == 8)
        return 0;
    int control = m->type == CMIF_CONTROL || m->type == CMIF_CONTROL_WITH_CONTEXT;
    int domain = !control && session->domain;
    if (!control && m->type != CMIF_REQUEST && m->type != CMIF_REQUEST_WITH_CONTEXT)
        return fail(ipc, "unsupported CMIF HIPC request type");
    size_t cmif = m->cmif_start;
    uint32_t object = DOMAIN_ROOT_OBJECT;
    if (domain) {
        if (cmif + 16 > m->raw_end) return fail(ipc, "incomplete CMIF domain header");
        object = word(m->bytes + cmif + 4);
        uint8_t command = m->bytes[cmif];
        if (command == DOMAIN_CLOSE && object > DOMAIN_ROOT_OBJECT && object < 32 &&
            (session->child_objects & (UINT32_C(1) << object))) {
            session->child_objects &= ~(UINT32_C(1) << object);
            return 0;
        }
        if (command != DOMAIN_SEND) return fail(ipc, "unsupported CMIF domain command");
        cmif += 16;
    }
    if (cmif + 16 > m->raw_end || word(m->bytes + cmif) != CMIF_INPUT_MAGIC)
        return fail(ipc, "invalid CMIF header");
    uint32_t version = word(m->bytes + cmif + 4);
    uint32_t command = word(m->bytes + cmif + 8);
    uint32_t token = word(m->bytes + cmif + 12);
    if (control) {
        const uint32_t root_object = DOMAIN_ROOT_OBJECT;
        const uint32_t pointer_buffer_size = 0x1000;
        if (command == CMIF_QUERY_POINTER_BUFFER) {
            cmif_reply(reply, version, token, 0, 0, &pointer_buffer_size);
            return 0;
        }
        if (command == CMIF_CONVERT_TO_DOMAIN && !session->domain) {
            session->domain = 1;
            cmif_reply(reply, version, token, 0, 0, &root_object);
            return 0;
        }
        return fail(ipc, "unsupported CMIF control command");
    }
    uint8_t service = session->service;
    if (object != DOMAIN_ROOT_OBJECT) {
        if (object >= 32 || !(session->child_objects & (UINT32_C(1) << object)))
            return fail(ipc, "unknown CMIF domain object");
        service = service == SERVICE_LOG_MANAGER ? SERVICE_LOGGER : SERVICE_APM_SESSION;
    }
    if (service == SERVICE_LOG_MANAGER &&
        command == 0 && (m->special & 1) && cmif + 24 <= m->raw_end) {
        return open_cmif_object(ipc, sessions, session, SERVICE_LOGGER, version, token, reply);
    }
    if (service == SERVICE_APM_MANAGER) {
        if (command == 0)
            return open_cmif_object(ipc, sessions, session, SERVICE_APM_SESSION, version, token, reply);
        if (command == 1 || command == 6) {
            /* Bootstrap defaults to handheld. This service does not change host clocks. */
            const uint32_t value = command == 1 ? ipc->performance_mode : 0;
            cmif_reply(reply, version, token, 0, domain, &value);
            return 0;
        }
    }
    if (service == SERVICE_APM_SESSION && command <= 1 && cmif + 20 <= m->raw_end) {
        const uint32_t mode = word(m->bytes + cmif + 16);
        if (mode >= 2) return fail(ipc, "unsupported APM performance mode");
        if (command == 0) {
            if (cmif + 24 > m->raw_end) return fail(ipc, "missing APM performance configuration");
            configurations[mode] = word(m->bytes + cmif + 20);
            cmif_reply(reply, version, token, 0, domain, NULL);
        } else {
            /* Same mode defaults as nxhost's native nn::oe implementation. */
            const uint32_t value = configurations[mode] ? configurations[mode] : 0x00010000 + mode;
            cmif_reply(reply, version, token, 0, domain, &value);
        }
        return 0;
    }
    if (service == SERVICE_CSRNG && command == 0) {
        if (random_output(ipc, m)) return -1;
        cmif_reply(reply, version, token, 0, domain, NULL);
        return 0;
    }
    if (service == SERVICE_FSP && command == 1) {
        // The AArch32 startup records its process ID with fsp-srv. File calls
        // are already handled by the host, so no service-side PID state exists.
        cmif_reply(reply, version, token, 0, domain, NULL);
        return 0;
    }
    if (service == SERVICE_AUDOUT_MANAGER && command == 1)
        return open_cmif_object(ipc, sessions, session, SERVICE_AUDOUT, version, token, reply);
    if (service == SERVICE_AUDOUT && command == 4) {
        const uint32_t handle = ipc->create_audio_event ? ipc->create_audio_event(ipc->context) : 0;
        if (!handle) return fail(ipc, "cannot create audout buffer event");
        cmif_reply(reply, version, token, handle, 0, NULL);
        return 0;
    }
    /* Retail Log and SetDestination accept the call without a logging backend. */
    if (service == SERVICE_LOGGER && ((command == 0 && (word(m->bytes) & 0x00f00000)) ||
                                     (command == 1 && cmif + 20 <= m->raw_end))) {
        cmif_reply(reply, version, token, 0, domain, NULL);
        return 0;
    }
    snprintf(ipc->last_error, sizeof ipc->last_error,
             "unsupported bootstrap CMIF service command service=%u command=%u",
             service, command);
    return -1;
}

static int send_sync(struct dm_a32_boot_ipc *ipc, uint32_t regs[16])
{
    struct dm_a32_boot_ipc_session sessions[DM_A32_BOOT_IPC_SESSIONS];
    memcpy(sessions, ipc->sessions, sizeof sessions);
    struct dm_a32_boot_ipc_session *session = session_at(sessions, regs[0]);
    if (!session) return fail(ipc, "unrecognized bootstrap IPC session");
    uint8_t bytes[TLS_COMMAND_SIZE];
    if (!ipc->tls_address || ipc->read_memory(ipc->context, ipc->tls_address, bytes, sizeof bytes))
        return fail(ipc, "cannot read the TLS command buffer");
    struct message m;
    if (decode_message(bytes, &m))
        return fail(ipc, "HIPC request exceeds the TLS command buffer");
    uint32_t reply[REPLY_WORDS] = {0};
    uint32_t configurations[2];
    memcpy(configurations, ipc->performance_configurations, sizeof configurations);
    int status = session->service == SERVICE_MANAGER ? handle_sm(ipc, sessions, session, &m, reply) :
                 handle_cmif(ipc, sessions, session, &m, configurations, reply);
    if (status) return status;
    memset(bytes, 0, sizeof bytes);
    for (unsigned i = 0; i < REPLY_WORDS; ++i)
        for (unsigned j = 0; j < 4; ++j)
            bytes[4 * i + j] = (uint8_t)(reply[i] >> (8 * j));
    if (ipc->write_memory(ipc->context, ipc->tls_address, bytes, sizeof bytes))
        return fail(ipc, "cannot write the TLS command response");
    memcpy(ipc->sessions, sessions, sizeof sessions);
    memcpy(ipc->performance_configurations, configurations, sizeof configurations);
    regs[0] = 0;
    return 0;
}

int dm_a32_boot_ipc_handle(struct dm_a32_boot_ipc *ipc, uint32_t immediate, uint32_t regs[16])
{
    ipc->last_error[0] = 0;
    if (!ipc->read_memory || !ipc->write_memory)
        return fail(ipc, "missing bootstrap IPC memory callbacks");
    switch (immediate) {
    case SVC_CONNECT_TO_NAMED_PORT: {
        char name[4];
        if (!regs[1] || ipc->read_memory(ipc->context, regs[1], name, sizeof name))
            return fail(ipc, "cannot read the named port");
        if (memcmp(name, "sm:", sizeof name))
            return fail(ipc, "unsupported named port");
        uint32_t handle = open_session(ipc->sessions, SERVICE_MANAGER);
        if (!handle) return fail(ipc, "bootstrap IPC session table is full");
        regs[0] = 0;
        regs[1] = handle;
        return 0;
    }
    case SVC_SEND_SYNC_REQUEST:
        return send_sync(ipc, regs);
    case SVC_CLOSE_HANDLE: {
        struct dm_a32_boot_ipc_session *session = session_at(ipc->sessions, regs[0]);
        if (!session) return fail(ipc, "cannot close an unrecognized bootstrap IPC handle");
        *session = (struct dm_a32_boot_ipc_session){0};
        regs[0] = 0;
        return 0;
    }
    default:
        return fail(ipc, "unsupported bootstrap IPC syscall");
    }
}

const char *dm_a32_boot_ipc_error(const struct dm_a32_boot_ipc *ipc)
{
    return ipc->last_error;
}
