/* Engine plugin for DESFire. The core answers ISO-DEP, native, wrapped and ISO 7816
 * commands. This file adds the CRC, protocol parameter selection and the app's
 * events. It has no part of the .dfcb codec: the card comes as the memory that the
 * codec plugin filled. */
#include "dfc_card_radio.h"
#include "../dfc_card_status.h"
#include "../dfc_memory.h"

#include <flipper_application/flipper_application.h>
#include <furi.h>
#include <furi_hal.h>

#include "dfc_emulator_i.h"
#include "dfc_iso_dep.h"
#if DFC_ENABLE_LOOPBACK
#include "dfc_loopback_card.h"
#endif
#include "dfc_model.h"
#include "dfc_port.h"
#include "dfc_virtual_picc.h"

#ifdef DFC_BYTEBUF_IN_UNITY
#define DFC_COLD_CODE __attribute__((section(".code2"), noinline))
#else
#define DFC_COLD_CODE
#endif

#define DFC_EVENT_NONE 0xFFu

struct DfcRunningCard {
    DfcCredential* credential;
    DfcVirtualPiccSession* session;
    DfcRadio radio;
    DfcCardNotify notify;
    void* notify_context;
    DfcHardwareTiming timings[DfcTimingCount];
#if DFC_ENABLE_TRANSACTION_TIMER
    uint32_t last_tick;
    bool has_last_tick;
#endif
    bool read_chain_active;
    uint8_t pending_event;
    uint8_t last_notified_event;
};

#if DFC_ENABLE_TRANSACTION_TIMER
static uint32_t ticks_to_ms(uint32_t ticks) {
    const uint32_t freq = furi_kernel_get_tick_frequency();
    if(freq == 1000u || freq == 0u) return ticks;
    // Pure 32-bit math avoids linking libgcc's ~700 B 64-bit divider.
    const uint32_t seconds = ticks / freq;
    const uint32_t rem = ticks % freq;
    if(seconds > UINT32_MAX / 1000u) return UINT32_MAX;
    const uint32_t rem_ms = (rem <= UINT32_MAX / 1000u) ? ((rem * 1000u) / freq) :
                                                          (rem / (freq / 1000u));
    const uint32_t base_ms = seconds * 1000u;
    return UINT32_MAX - base_ms < rem_ms ? UINT32_MAX : base_ms + rem_ms;
}
#endif

// The engine reports events without a card. There is one at a time.
static DfcRunningCard* running;

static void emit_notify(DfcRunningCard* card, DfcCardEvent event) {
    if(!card->notify || card->last_notified_event == (uint8_t)event) return;
    card->last_notified_event = (uint8_t)event;
    card->notify(card->notify_context, event);
}

void dfc_port_notify(void* context, DfcEvent event) {
    UNUSED(context);
    if(!running || !running->notify) return;
    static const DfcCardEvent events[] = {
        [DfcEventApplicationSelected] = DfcCardEventAppSelected,
        [DfcEventAuthenticated] = DfcCardEventAuthenticated,
        [DfcEventFileRequested] = DfcCardEventFileRequested,
    };
    // Deferred until after TX so the GUI event queue never stalls the RF reply.
    running->pending_event = (uint8_t)events[event];
}

static void send(DfcRadio* radio, uint8_t* frame, size_t length) {
    const uint16_t crc = dfc_crc16_iso14443(frame, length);
    frame[length++] = (uint8_t)crc;
    frame[length++] = (uint8_t)(crc >> 8);
    dfc_radio_send(radio, frame, length * 8);
}

#ifndef DFC_DEBUG_TIMING
#define DFC_DEBUG_TIMING 0
#endif

#if DFC_DEBUG_TIMING
// One line per command, written after the reply is on air, so that it costs the
// reader no waiting time. `st` is the native status: 00, AF for more, else an error.
static void log_timing(
    const DfcRunningCard* card,
    const uint8_t* frame,
    size_t length,
    const uint8_t* reply,
    size_t reply_length,
    uint32_t cycles) {
    if(!dfc_iso_dep_is_i_block(frame[0])) return;
    const size_t prefix = frame[0] & DFC_ISO_DEP_CID ? 2 : 1;
    if(length <= prefix) return;
    const bool wrapped = frame[prefix] == DFC_ISO7816_CLA_WRAPPER && length > prefix + 1;
    const uint8_t command = frame[prefix + (wrapped ? 1 : 0)];
    // A wrapped reply ends in 91 and the status. A native one starts with it.
    uint8_t status = 0xFF;
    if(reply_length > prefix) status = wrapped ? reply[reply_length - 1] : reply[prefix];
    const DfcEmulator* emulator = card->session->emulator;
    FURI_LOG_I(
        "DfcEmulator",
        "TMG cmd=%02X rx=%u proc_us=%lu st=%02X ch=%u chlen=%u",
        command,
        (unsigned)length,
        (unsigned long)(cycles / furi_hal_cortex_instructions_per_microsecond()),
        status,
        (unsigned)emulator->pending_chain_offset,
        (unsigned)emulator->pending_chain_len);
}
#endif

static void timing_add(DfcHardwareTiming* timing, uint32_t cycles) {
    timing->count++;
    timing->total_cycles += cycles;
    if(cycles > timing->max_cycles) timing->max_cycles = cycles;
}

// READ DATA and the additional frames after it, native or wrapped.
static bool
    is_read(DfcRunningCard* card, const uint8_t* frame, size_t length, DfcTimingKind* prepare) {
    if(!dfc_iso_dep_is_i_block(frame[0])) return false;
    size_t offset = frame[0] & DFC_ISO_DEP_CID ? 2 : 1;
    if(length > offset && frame[offset] == DFC_ISO7816_CLA_WRAPPER) offset++;
    if(length <= offset) return false;
    if(frame[offset] == DFC_CMD_READ_DATA) {
        *prepare = DfcTimingReadPrepare;
    } else if(frame[offset] == DFC_CMD_ADDITIONAL_FRAME && card->read_chain_active) {
        *prepare = DfcTimingContinuationPrepare;
    } else {
        return false;
    }
    return true;
}

void dfc_radio_card_field_off(void* context) {
    DfcRunningCard* card = context;
    dfc_virtual_picc_field_off(card->session);
    card->read_chain_active = false;
#if DFC_ENABLE_TRANSACTION_TIMER
    card->has_last_tick = false;
#endif
    card->pending_event = DFC_EVENT_NONE;
    emit_notify(card, DfcCardEventIdle);
}

DFC_COLD_CODE bool dfc_radio_card_select(void* context, DfcRadioIdentity* identity) {
    DfcRunningCard* card = context;
    card->read_chain_active = false;
#if DFC_ENABLE_TRANSACTION_TIMER
    card->has_last_tick = false;
#endif
    DfcVirtualPiccActivation activation;
    if(dfc_virtual_picc_scan_iso14443a(card->session, &activation) != DfcVirtualPiccStatusOk)
        return false;
    memcpy(identity->uid, activation.uid, activation.uid_len);
    identity->uid_length = (uint8_t)activation.uid_len;
    memcpy(identity->atqa, activation.atqa, sizeof(identity->atqa));
    identity->sak = activation.sak;
    return true;
}

// The core answers this for an EV1, as captured. For the others the plugin does.
// Only accept PPS as the first block after RATS, with the active CID, at 106 kbit/s.
static bool
    is_usable_pps(const DfcVirtualPiccSession* session, const uint8_t* frame, size_t length) {
    const bool first_block = session->picc_sequence == 0 && session->last_picc_block_len == 1 &&
                             session->last_picc_block[0] ==
                                 (DFC_ISO_DEP_I_BLOCK | DFC_ISO_DEP_SEQUENCE_BIT);
    if(!first_block || (frame[0] & 0x0F) != session->iso_dep_cid) return false;
    return (length == 2 && frame[1] == (DFC_ISO_DEP_PPS0 & 0x0F)) ||
           (length == 3 && frame[1] == DFC_ISO_DEP_PPS0 && frame[2] == 0x00);
}

bool dfc_radio_card_receive(void* context, DfcRadio* radio, const uint8_t* data, size_t bits) {
    DfcRunningCard* card = context;
    size_t length = bits / 8;
    // A short frame is a wake-up. The card drops out, and the next one finds it.
    if(bits == 7) {
        card->read_chain_active = false;
        if(card->session->iso_dep_selected) emit_notify(card, DfcCardEventIdle);
        return false;
    }
    // Damage goes unanswered, and the reader asks again.
    if(bits % 8 || length < 3) return true;
    length -= 2;
    const uint16_t crc = dfc_crc16_iso14443(data, length);
    if(data[length] != (uint8_t)crc || data[length + 1] != (uint8_t)(crc >> 8)) return true;

    // Lives on the 8 KB NfcWorker stack rather than DfcRunningCard heap.
    uint8_t reply[DFC_RADIO_FRAME_MAX];
    const bool was_active = card->session->iso_dep_selected;
#if DFC_ENABLE_TRANSACTION_TIMER
    if(was_active) {
        const uint32_t now = furi_get_tick();
        if(card->has_last_tick) {
            dfc_virtual_picc_advance_time(card->session, ticks_to_ms(now - card->last_tick));
            if(!card->session->activated) {
                card->read_chain_active = false;
                card->has_last_tick = false;
                card->pending_event = DFC_EVENT_NONE;
                emit_notify(card, DfcCardEventIdle);
                return false;
            }
        }
        card->last_tick = now;
        card->has_last_tick = true;
    }
#endif
    if(was_active && dfc_iso_dep_is_pps(data[0]) &&
       card->credential->card.generation != DfcGenerationEv1) {
        if(is_usable_pps(card->session, data, length)) {
            reply[0] = data[0];
            send(radio, reply, 1);
        }
        return true;
    }

    DfcTimingKind kind = DfcTimingCount;
    const bool timed = was_active && is_read(card, data, length, &kind);
    card->pending_event = DFC_EVENT_NONE;
    const uint32_t started = DWT->CYCCNT;
    size_t reply_length = 0;
    const DfcVirtualPiccStatus status = dfc_virtual_picc_iso_dep_frame_exchange(
        card->session, data, length, reply, sizeof(reply) - 2, &reply_length);
    if(!was_active && status == DfcVirtualPiccStatusOk && card->session->iso_dep_selected) {
        // Stock Flipper firmware enforces a 10 ms ST25R3916 TXE timeout at
        // 106 kbps, so cap outgoing I-blocks to 64 B (FSDI=5 -> 61 B INF,
        // ~5.6 ms on air) instead of letting FSDI>=7 readers trigger 256 B
        // (~22 ms) READ_DATA_ISO / READ_RECORDS_ISO replies.
        const uint8_t tx_inf_limit = dfc_iso_dep_max_inf(5);
        if(card->session->iso_dep_reader_max_inf > tx_inf_limit)
            card->session->iso_dep_reader_max_inf = tx_inf_limit;
        if(card->session->iso_dep_max_inf > tx_inf_limit)
            card->session->iso_dep_max_inf = tx_inf_limit;
#if DFC_ENABLE_TRANSACTION_TIMER
        card->last_tick = furi_get_tick();
        card->has_last_tick = true;
#endif
    }
    const uint32_t prepared = DWT->CYCCNT;
    if(status == DfcVirtualPiccStatusOk && reply_length) send(radio, reply, reply_length);
    if(timed) {
        timing_add(&card->timings[kind], prepared - started);
        timing_add(&card->timings[kind + 1], DWT->CYCCNT - prepared);
        const DfcEmulator* emulator = card->session->emulator;
        card->read_chain_active = emulator->pending_chain_offset < emulator->pending_chain_len;
    } else if(was_active) {
        card->read_chain_active = false;
    }
#if DFC_DEBUG_TIMING
    if(was_active) log_timing(card, data, length, reply, reply_length, prepared - started);
#endif
    if(reply_length)
        dfc_secure_wipe(reply, reply_length + (status == DfcVirtualPiccStatusOk ? 2u : 0u));
    if(card->pending_event != DFC_EVENT_NONE) {
        emit_notify(card, (DfcCardEvent)card->pending_event);
        card->pending_event = DFC_EVENT_NONE;
    }
    // Before RATS nothing else keeps the card, and DESELECT lets go of it.
    if(card->session->iso_dep_selected) return true;
    card->read_chain_active = false;
#if DFC_ENABLE_TRANSACTION_TIMER
    card->has_last_tick = false;
#endif
    if(was_active && dfc_iso_dep_is_deselect(data[0])) emit_notify(card, DfcCardEventIdle);
    return false;
}

DFC_COLD_CODE static bool card_stop(DfcRunningCard* card) {
    dfc_radio_stop(&card->radio);
    running = NULL;
    // Rolls back a transaction that the reader left open.
    if(card->session) dfc_virtual_picc_session_free(card->session);
    const bool changed = card->credential->dirty;
    dfc_discard(card, sizeof(*card));
    return changed;
}

DFC_COLD_CODE static DfcRunningCard* card_start(
    void* model,
    uint32_t layout,
    Nfc* nfc,
    DfcCardNotify notify,
    void* context,
    DfcCardStatus* status) {
    *status = dfc_card_status_of(dfc_model_accept(model, layout));
    if(*status != DfcCardOk) return NULL;
    *status = DfcCardOutOfMemory;
    DfcRunningCard* card = dfc_try_alloc(sizeof(DfcRunningCard));
    if(!card) return NULL;
    memset(card, 0, sizeof(*card));
    card->credential = model;
    card->notify = notify;
    card->notify_context = context;
    card->pending_event = DFC_EVENT_NONE;
    card->last_notified_event = DFC_EVENT_NONE;
    card->session = dfc_virtual_picc_session_alloc(card->credential);
    bool started = false;
    if(card->session) {
        running = card;
        started = dfc_radio_start(&card->radio, nfc, card);
    }
    if(!started) {
        card_stop(card);
        return NULL;
    }
    *status = DfcCardOk;
    return card;
}

DFC_COLD_CODE static const DfcHardwareTiming* card_timings(const DfcRunningCard* card) {
    return card->timings;
}

#if DFC_ENABLE_LOOPBACK
// The session of the card that the development link drives. There is one at a time.
static DfcVirtualPiccSession* attached;

static void card_loopback_detach(void* handle) {
    dfc_loopback_card_free(handle);
    if(attached) dfc_virtual_picc_session_free(attached);
    attached = NULL;
}

static void* card_loopback_attach(void* model, uint32_t layout, DfcCardStatus* status) {
    *status = dfc_card_status_of(dfc_model_accept(model, layout));
    if(*status != DfcCardOk) return NULL;
    *status = DfcCardOutOfMemory;
    attached = dfc_virtual_picc_session_alloc(model);
    if(!attached) return NULL;
    DfcLoopbackCard* handle = dfc_loopback_card_attach_desfire(attached);
    if(handle)
        *status = DfcCardOk;
    else
        card_loopback_detach(NULL);
    return handle;
}

static void card_loopback_saved(void* handle) {
    dfc_loopback_card_saved(handle);
}
#endif

static const DfcCardEngine engine = {
    .start = card_start,
    .stop = card_stop,
    .timings = card_timings,
#if DFC_ENABLE_LOOPBACK
    .loopback_ops = &dfc_loopback_card_ops,
    .loopback_attach = card_loopback_attach,
    .loopback_detach = card_loopback_detach,
    .loopback_saved = card_loopback_saved,
#endif
};

static const FlipperAppPluginDescriptor descriptor = {
    .appid = DFC_CARD_PLUGIN_ID,
    .ep_api_version = DFC_CARD_PLUGIN_API_VERSION,
    .entry_point = &engine,
};

#ifdef DFC_UNITY_PLUGIN
__attribute__((externally_visible)) const FlipperAppPluginDescriptor*
    dfc_card_plugin_ep_impl(void) {
#else
const FlipperAppPluginDescriptor* dfc_card_plugin_ep(void) {
#endif
    return &descriptor;
}
