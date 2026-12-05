/* Flipper radio transport for the engine.
 *
 * Strips ISO-DEP framing, hands the engine a bare command, and returns the
 * response the engine wrote. The engine's buffer and the radio's buffer are
 * different types on purpose; they meet only in send_response.
 */
#include <lib/nfc/protocols/nfc_generic_event.h>
#include <lib/nfc/protocols/iso14443_4a/iso14443_4a_listener.h>
#include <lib/nfc/helpers/iso14443_crc.h>

#include "dfc_emulator_i.h"
#include "dfc_i.h"

#define TAG                  DFC_EMULATOR_TAG
#define ISO14443_4A_CID_MASK DFC_ISO14443_4A_CID_MASK
#define ISO14443_4A_NAD_MASK DFC_ISO14443_4A_NAD_MASK
#define ISO_DEP_FRAME_MAX    62U // 64-byte FSC minus CRC_A

// APDU/EV2 tracing, compiled out by default. Set to 1 (here or via -D) to log
// every RX/TX frame and the post-command EV2 session state to the CLI (`log`).
#ifndef DFC_DEBUG_APDU
#define DFC_DEBUG_APDU 0
#endif
// Heavy per-frame hex dumps (RX/TX frame bytes). Separate flag, default OFF: the
// per-frame snprintf loops run in the NFC radio callback and blow the ISO-DEP FWT on
// chained commands (a 250-byte chained write + its dumps took ~245 ms vs ~77 ms FWT),
// which desyncs the reader mid-enrollment. Keep OFF for a live reader; DFC_DEBUG_APDU
// alone keeps the compact one-liners (command/counter/status) that cost no FWT.
#ifndef DFC_DEBUG_APDU_HEX
#define DFC_DEBUG_APDU_HEX 0
#endif
// Narrow diagnostic: hex of the INCOMING frame only (logged before processing, one
// short snprintf per frame, ~5 ms). Unlike DFC_DEBUG_APDU_HEX it does not dump the
// decrypted/response buffers, so it does not accumulate on a single response and
// stays within the ISO-DEP FWT. Used to read the Length field and wire length of a
// chained EV2 write without desyncing the reader. Default OFF.
#ifndef DFC_DEBUG_RX_HEX
#define DFC_DEBUG_RX_HEX 0
#endif
// Per-command processing-time probe. Logs AFTER the response is sent, so it does
// NOT add latency before the response and cannot blow the ISO-DEP FWT (unlike
// DFC_DEBUG_APDU/HEX which log before send). Measures prepare cycles (RX -> just
// before send) in microseconds (64 MHz core) to find whether a big chained-write
// decrypt+MAC exceeds the ~77 ms FWT at release speed. Default OFF.
#ifndef DFC_DEBUG_TIMING
#define DFC_DEBUG_TIMING 0
#endif
#if DFC_DEBUG_APDU_HEX || DFC_DEBUG_RX_HEX
static void dfc_debug_log_hex(const char* label, const uint8_t* data, size_t len) {
    char hex[3 * 64 + 1];
    size_t n = len < 64 ? len : 64;
    size_t o = 0;
    for(size_t i = 0; i < n; i++)
        o += (size_t)snprintf(hex + o, sizeof(hex) - o, "%02X ", data[i]);
    hex[o] = '\0';
    FURI_LOG_I(TAG, "%s[%u] %s%s", label, (unsigned)len, hex, len > n ? "..." : "");
}
#endif

static void dfc_hardware_timing_add(DfcHardwareTiming* timing, uint32_t cycles) {
    timing->count++;
    timing->total_cycles += cycles;
    if(cycles > timing->max_cycles) timing->max_cycles = cycles;
}

static DfcHardwareTiming*
    dfc_hardware_timing_for(Dfc* dfc, uint8_t command, bool read_continuation, bool send) {
    if(command == DFC_CMD_READ_DATA) {
        return send ? &dfc->hardware_read_send : &dfc->hardware_read_prepare;
    }
    if(read_continuation) {
        return send ? &dfc->hardware_continuation_send : &dfc->hardware_continuation_prepare;
    }
    return NULL;
}

static void send_frame(
    Dfc* dfc,
    Iso14443_4aListener* iso14443_4a_listener,
    const uint8_t* data,
    size_t length) {
    if(!data || length > DFC_BYTEBUF_MAX) {
        FURI_LOG_W(TAG, "Refusing invalid Tx frame length %u", (unsigned)length);
        return;
    }
    BitBuffer* radio_buffer = dfc->radio_tx_buffer;
    if(!radio_buffer) {
        FURI_LOG_W(TAG, "Tx buffer allocation failed");
        return;
    }
    bit_buffer_reset(radio_buffer);
    bit_buffer_append_bytes(radio_buffer, data, length);
#if __has_include(<lib/nfc/protocols/type_4_tag/type_4_tag.h>)
    UNUSED(dfc);
    Iso14443_4aError error = iso14443_4a_listener_send_block(iso14443_4a_listener, radio_buffer);
    if(error != Iso14443_4aErrorNone) {
        FURI_LOG_W(TAG, "Tx error: %d", error);
    }
#else
    UNUSED(iso14443_4a_listener);
    iso14443_crc_append(Iso14443CrcTypeA, radio_buffer);
    NfcError error = nfc_listener_tx(dfc->nfc, radio_buffer);
    if(error != NfcErrorNone) {
        FURI_LOG_W(TAG, "Tx error: %d", error);
    }
#endif
}

#if __has_include(<lib/nfc/protocols/type_4_tag/type_4_tag.h>)
static void send_response(Dfc* dfc, Iso14443_4aListener* listener, const DfcByteBuf* response) {
    send_frame(
        dfc, listener, dfc_bytebuf_get_data(response), dfc_bytebuf_get_size_bytes(response));
}
#endif

#if !__has_include(<lib/nfc/protocols/type_4_tag/type_4_tag.h>)
static void
    send_control(Dfc* dfc, Iso14443_4aListener* listener, uint8_t pcb, bool use_cid, uint8_t cid) {
    uint8_t block[2] = {pcb | (use_cid ? ISO14443_4A_CID_MASK : 0), cid};
    send_frame(dfc, listener, block, use_cid ? 2 : 1);
}

static void send_next_i_response(Dfc* dfc, Iso14443_4aListener* listener) {
    const DfcByteBuf* response = dfc->dfc_emulator->tx_buffer;
    const size_t response_len = dfc_bytebuf_get_size_bytes(response);
    const uint8_t* data = dfc_bytebuf_get_data(response);
    const size_t prefix_len = 1 + ((data[0] & ISO14443_4A_CID_MASK) ? 1 : 0);
    if(response_len < prefix_len) return;

    size_t remaining = response_len - dfc->iso_dep_response_offset;
    size_t chunk_len = ISO_DEP_FRAME_MAX - prefix_len;
    if(chunk_len > remaining) chunk_len = remaining;
    bool more = chunk_len < remaining;
    uint8_t* frame = dfc->iso_dep_last_frame;
    memcpy(frame, data, prefix_len);
    frame[0] = (frame[0] & (uint8_t)~0x11) | dfc->iso_dep_picc_block;
    if(more) frame[0] |= 0x10;
    memcpy(frame + prefix_len, data + dfc->iso_dep_response_offset, chunk_len);
    dfc->iso_dep_last_frame_len = prefix_len + chunk_len;
    dfc->iso_dep_response_offset += chunk_len;
    if(!more) dfc->iso_dep_response_offset = 0;
    dfc->iso_dep_last_response_valid = true;
    send_frame(dfc, listener, frame, dfc->iso_dep_last_frame_len);
}
#endif

static void send_i_response(Dfc* dfc, Iso14443_4aListener* listener, DfcByteBuf* response) {
    if(dfc_bytebuf_get_size_bytes(response) == 0) return;
#if DFC_DEBUG_APDU_HEX
    dfc_debug_log_hex("TX", dfc_bytebuf_get_data(response), dfc_bytebuf_get_size_bytes(response));
#endif
#if !__has_include(<lib/nfc/protocols/type_4_tag/type_4_tag.h>)
    dfc->iso_dep_picc_block = dfc->iso_dep_expected_pcd_block;
    dfc->iso_dep_expected_pcd_block ^= 1;
    dfc->iso_dep_response_offset = 1 + ((response->data[0] & ISO14443_4A_CID_MASK) ? 1 : 0);
    send_next_i_response(dfc, listener);
#else
    send_response(dfc, listener, response);
#endif
}

NfcCommand dfc_worker_listener_callback(NfcGenericEvent event, void* context) {
    furi_assert(context);
    furi_assert(event.protocol == NfcProtocolIso14443_4a);
    furi_assert(event.event_data);
    Dfc* dfc = context;
    DfcEmulator* emulator = dfc->dfc_emulator;

    NfcCommand ret = NfcCommandContinue;
    Iso14443_4aListenerEvent* iso14443_4a_event = event.event_data;
    Iso14443_4aListener* iso14443_4a_listener = event.instance;

    DfcByteBuf* tx_buffer = emulator->tx_buffer;
    uint8_t scratch_buffer[DFC_WORKER_MAX_BUFFER_SIZE];
    size_t scratch_len = 0;

    switch(iso14443_4a_event->type) {
    case Iso14443_4aListenerEventTypeReceivedData: {
        BitBuffer* rx_buffer = iso14443_4a_event->data->buffer;
        const uint8_t* rx_data = bit_buffer_get_data(rx_buffer);
        size_t rx_len = bit_buffer_get_size_bytes(rx_buffer);
        if(rx_len == 0) break;
#if __has_include(<lib/nfc/protocols/type_4_tag/type_4_tag.h>)
        uint8_t offset = 0;
        UNUSED(rx_data);
#else
        uint8_t pcb = rx_data[0];
        uint8_t offset = 1;
        const bool use_cid = (pcb & ISO14443_4A_CID_MASK) != 0;
        if(use_cid) offset++;
        if(rx_len < offset) break;
        const uint8_t cid = use_cid ? rx_data[1] : 0;

        // PPS may only keep the radio at 106 kbit/s. The ATS advertises no
        // higher rate, and the Flipper listener cannot switch rates here.
        if((pcb & 0xF0) == 0xD0) {
            if((rx_len == 2 && rx_data[1] == 0x01) ||
               (rx_len == 3 && rx_data[1] == 0x11 && rx_data[2] == 0x00)) {
                send_control(dfc, iso14443_4a_listener, pcb, false, 0);
            }
            break;
        }

        if((pcb & 0xC0) == 0x80) {
            if((pcb & 0xE6) != 0xA2 || rx_len != offset) break;
            if(dfc->iso_dep_cid_valid != use_cid || (use_cid && cid != dfc->iso_dep_cid)) break;
            if(dfc->iso_dep_last_response_valid && (pcb & 1) == dfc->iso_dep_picc_block) {
                send_frame(
                    dfc,
                    iso14443_4a_listener,
                    dfc->iso_dep_last_frame,
                    dfc->iso_dep_last_frame_len);
            } else if(dfc->iso_dep_response_offset && !(pcb & 0x10)) {
                dfc->iso_dep_picc_block ^= 1;
                send_next_i_response(dfc, iso14443_4a_listener);
                dfc->iso_dep_expected_pcd_block = dfc->iso_dep_picc_block ^ 1;
            } else if(pcb & 0x10) {
                send_control(
                    dfc, iso14443_4a_listener, 0xA2 | dfc->iso_dep_picc_block, use_cid, cid);
            }
            break;
        }
        if((pcb & 0xC0) == 0xC0) {
            if((pcb & (uint8_t)~ISO14443_4A_CID_MASK) == 0xC2 && rx_len == offset &&
               dfc->iso_dep_cid_valid == use_cid && (!use_cid || cid == dfc->iso_dep_cid)) {
                send_frame(dfc, iso14443_4a_listener, rx_data, rx_len);
                dfc_emulator_reset_activation(emulator);
                dfc->iso_dep_last_response_valid = false;
                dfc->iso_dep_expected_pcd_block = 0;
                dfc->iso_dep_picc_block = 1;
                dfc->iso_dep_command_len = 0;
                dfc->iso_dep_response_offset = 0;
                dfc->iso_dep_cid_valid = false;
                // After echoing the DESELECT, return the radio to HALT so it
                // answers the reader's follow-up WUPA and re-selection (a
                // genuine chip does this; some access readers require the full
                // DESELECT->WUPA->re-RATS cycle before granting access). The 4a
                // listener drops back to Idle on this same frame so the
                // re-selection's RATS is answered with the ATS.
                ret = NfcCommandSleep;
            }
            break;
        }
        if((pcb & 0xE2) != 0x02 || (pcb & ISO14443_4A_NAD_MASK)) break;
        if(dfc->iso_dep_cid_valid != use_cid || (use_cid && cid != dfc->iso_dep_cid)) {
            if(dfc->iso_dep_last_response_valid || dfc->iso_dep_command_len) break;
            dfc->iso_dep_cid_valid = use_cid;
            dfc->iso_dep_cid = cid;
        }
        if((pcb & 1) != dfc->iso_dep_expected_pcd_block) {
            if(dfc->iso_dep_last_response_valid && !dfc->iso_dep_command_len) {
                send_frame(
                    dfc,
                    iso14443_4a_listener,
                    dfc->iso_dep_last_frame,
                    dfc->iso_dep_last_frame_len);
            } else {
                send_control(
                    dfc,
                    iso14443_4a_listener,
                    dfc->iso_dep_command_len ? (0xA2 | (pcb & 1)) :
                                               (0xB2 | dfc->iso_dep_expected_pcd_block),
                    use_cid,
                    cid);
            }
            break;
        }
        if(dfc->iso_dep_response_offset) {
            send_control(
                dfc, iso14443_4a_listener, 0xB2 | dfc->iso_dep_expected_pcd_block, use_cid, cid);
            break;
        }
#endif

        if(rx_len <= offset) {
#if !__has_include(<lib/nfc/protocols/type_4_tag/type_4_tag.h>)
            send_control(
                dfc, iso14443_4a_listener, 0xB2 | dfc->iso_dep_expected_pcd_block, use_cid, cid);
#endif
            break;
        }

#if !__has_include(<lib/nfc/protocols/type_4_tag/type_4_tag.h>)
        const uint8_t* apdu = rx_data + offset;
        size_t apdu_len = rx_len - offset;
        if((pcb & 0x10) || dfc->iso_dep_command_len) {
            if(apdu_len > sizeof(dfc->iso_dep_command) - dfc->iso_dep_command_len) {
                dfc->iso_dep_command_len = 0;
                send_control(
                    dfc,
                    iso14443_4a_listener,
                    0xB2 | dfc->iso_dep_expected_pcd_block,
                    use_cid,
                    cid);
                break;
            }
            memcpy(dfc->iso_dep_command + dfc->iso_dep_command_len, apdu, apdu_len);
            dfc->iso_dep_command_len += apdu_len;
            if(pcb & 0x10) {
                dfc->iso_dep_expected_pcd_block ^= 1;
                send_control(dfc, iso14443_4a_listener, 0xA2 | (pcb & 1), use_cid, cid);
                break;
            }
            apdu = dfc->iso_dep_command;
            apdu_len = dfc->iso_dep_command_len;
            dfc->iso_dep_command_len = 0;
        }
        dfc_bytebuf_reset(tx_buffer);
        dfc_bytebuf_append_bytes(tx_buffer, rx_data, offset);
#else
        dfc_bytebuf_reset(tx_buffer);
        const uint8_t* apdu = rx_data + offset;
        size_t apdu_len = rx_len - offset;
#endif
        if(apdu_len > DFC_WORKER_MAX_BUFFER_SIZE) {
            dfc_bytebuf_append_byte(tx_buffer, 0x91);
            dfc_bytebuf_append_byte(tx_buffer, DFC_STATUS_LENGTH_ERROR);
            send_i_response(dfc, iso14443_4a_listener, tx_buffer);
            break;
        }
        const uint8_t* native_apdu = apdu;
        size_t native_apdu_len = apdu_len;
        bool iso_wrapped = false;

        if(apdu_len >= 4 && apdu[0] == DFC_ISO7816_CLA_STANDARD) {
            bool app_selected = false;
            if(dfc_emulator_handle_iso7816_select(
                   emulator, apdu, apdu_len, tx_buffer, offset, &app_selected)) {
                if(app_selected && dfc) {
                    view_dispatcher_send_custom_event(
                        dfc->view_dispatcher, DfcCustomEventAppSelected);
                }
                send_i_response(dfc, iso14443_4a_listener, tx_buffer);
                break;
            }
        }

        if(apdu_len >= 5 && apdu[0] == DFC_ISO7816_CLA_WRAPPER) {
            iso_wrapped = true;
            uint8_t ins = apdu[1];
            uint8_t lc = apdu[4];
            if((size_t)lc > sizeof(scratch_buffer) - 1 || apdu_len < (size_t)5 + lc) {
                dfc_bytebuf_append_byte(tx_buffer, 0x91);
                dfc_bytebuf_append_byte(tx_buffer, DFC_STATUS_LENGTH_ERROR);
                send_i_response(dfc, iso14443_4a_listener, tx_buffer);
                break;
            }
            scratch_len = 0;
            scratch_buffer[scratch_len++] = ins;
            if(lc > 0) {
                memcpy(&scratch_buffer[scratch_len], &apdu[5], lc);
                scratch_len += lc;
            }

            native_apdu = scratch_buffer;
            native_apdu_len = scratch_len;
        }

        const uint8_t hardware_command = native_apdu[0];
        const bool hardware_read_continuation = hardware_command == DFC_CMD_ADDITIONAL_FRAME &&
                                                dfc->hardware_read_chain_active;
        const uint32_t hardware_prepare_start = DWT->CYCCNT;
#if DFC_DEBUG_APDU_HEX || DFC_DEBUG_RX_HEX
        dfc_debug_log_hex("RX", native_apdu, native_apdu_len);
#endif
        // Route through the EV2 secure-messaging envelope so EV2/EV3 secure
        // sessions (enrollment, authenticated reads/writes) work on hardware.
        // Stock 2.0.0 applies the envelope only in the FFI virtual PICC.
#if DFC_ENABLE_EV2_SECURE_MESSAGING
        if(!dfc_emulator_handle_command_secured(
               emulator, native_apdu, native_apdu_len, tx_buffer, dfc)) {
#else
        if(!dfc_emulator_handle_command(emulator, native_apdu, native_apdu_len, tx_buffer, dfc)) {
#endif
            view_dispatcher_send_custom_event(dfc->view_dispatcher, DfcCustomEventEmulate);
        }
#if DFC_DEBUG_APDU
        FURI_LOG_I(
            TAG,
            "EV2 cmd=%02X sel=%d ev2act=%d ctr=%u plain=%d authk=%u rx=%u tx=%u ch=%d chlen=%u chexp=%u",
            (unsigned)(native_apdu_len ? native_apdu[0] : 0),
            (int)emulator->selected_application,
            (int)emulator->ev2_session_active,
            (unsigned)emulator->ev2_command_counter,
            (int)emulator->ev2_response_plain,
            (unsigned)emulator->ev2_authenticated_key_no,
            (unsigned)native_apdu_len,
            (unsigned)dfc_bytebuf_get_size_bytes(tx_buffer),
            (int)emulator->command_chain_active,
            (unsigned)emulator->command_chain_len,
            (unsigned)emulator->command_chain_expected);
#endif
        if(hardware_command == DFC_CMD_READ_DATA) {
            dfc->hardware_read_chain_active = emulator->pending_chain_offset <
                                              emulator->pending_chain_len;
        } else if(hardware_read_continuation) {
            dfc->hardware_read_chain_active = emulator->pending_chain_offset <
                                              emulator->pending_chain_len;
        }

#if DFC_DEBUG_TIMING
        // Capture the native response status and the native command bytes BEFORE
        // the ISO-7816 wrap below rewrites tx_buffer (and possibly scratch_buffer,
        // which native_apdu may point into). Printed post-send in the TMG block, so
        // this stays FWT-safe. The status byte is the native DESFire SW (0x00 OK /
        // 0xAF additional / else an error code), which pins why a CreateApplication
        // was rejected; the APDU bytes carry the AID + KeySettings for that app.
        // The native DESFire status is the first byte AFTER the ISO-DEP prefix the
        // hardware path staged (offset bytes: PCB [+ CID]); the type-4 path has no
        // prefix (offset 0). Reading [0] would log the I-block PCB, not the SW.
        const size_t dbg_tx_len = dfc_bytebuf_get_size_bytes(tx_buffer);
        const uint8_t dbg_status = dbg_tx_len > offset ? dfc_bytebuf_get_data(tx_buffer)[offset] :
                                                         0xFF;
        char dbg_apdu[3 * 24 + 1];
        {
            size_t dn = native_apdu_len < 24 ? native_apdu_len : 24;
            size_t o = 0;
            for(size_t i = 0; i < dn; i++)
                o += (size_t)snprintf(dbg_apdu + o, sizeof(dbg_apdu) - o, "%02X ", native_apdu[i]);
            dbg_apdu[o] = '\0';
        }
#endif

        if(iso_wrapped) {
            size_t tx_len = dfc_bytebuf_get_size_bytes(tx_buffer);
            if(tx_len > offset) {
                const uint8_t* tx_data = dfc_bytebuf_get_data(tx_buffer);
                scratch_len = 0;
                if(dfc_wrap_native_response_as_iso7816(
                       tx_data,
                       tx_len,
                       offset,
                       scratch_buffer,
                       sizeof(scratch_buffer),
                       &scratch_len)) {
                    dfc_bytebuf_reset(tx_buffer);
                    dfc_bytebuf_append_bytes(tx_buffer, scratch_buffer, scratch_len);
                }
            }
        }

        if(dfc->hardware_test_mode) {
            DfcHardwareTiming* timing =
                dfc_hardware_timing_for(dfc, hardware_command, hardware_read_continuation, false);
            if(timing) dfc_hardware_timing_add(timing, DWT->CYCCNT - hardware_prepare_start);
        }
        const uint32_t hardware_send_start = DWT->CYCCNT;
        send_i_response(dfc, iso14443_4a_listener, tx_buffer);
        if(dfc->hardware_test_mode) {
            DfcHardwareTiming* timing =
                dfc_hardware_timing_for(dfc, hardware_command, hardware_read_continuation, true);
            if(timing) dfc_hardware_timing_add(timing, DWT->CYCCNT - hardware_send_start);
        }
#if DFC_DEBUG_TIMING
        // Post-send: measuring here never delays the response, so it is FWT-safe.
        FURI_LOG_I(
            TAG,
            "TMG cmd=%02X rx=%u proc_us=%lu st=%02X ch=%d chlen=%u chexp=%u",
            (unsigned)hardware_command,
            (unsigned)native_apdu_len,
            (unsigned long)((hardware_send_start - hardware_prepare_start) / 64u),
            (unsigned)dbg_status,
            (int)emulator->command_chain_active,
            (unsigned)emulator->command_chain_len,
            (unsigned)emulator->command_chain_expected);
        // CreateApplication (0xCA): dump the native command so a rejected app shows
        // its AID + KeySettings alongside the status, pinning the exact reject cause.
        if(hardware_command == 0xCA) {
            FURI_LOG_I(
                TAG,
                "CA apdu=%s st=%02X napps=%u",
                dbg_apdu,
                (unsigned)dbg_status,
                (unsigned)emulator->credential->num_apps);
        }
#endif
        break;
    }
    case Iso14443_4aListenerEventTypeHalted:
        dfc_emulator_reset_activation(emulator);
        dfc->iso_dep_last_response_valid = false;
        dfc->iso_dep_expected_pcd_block = 0;
        dfc->iso_dep_picc_block = 1;
        dfc->iso_dep_last_frame_len = 0;
        dfc->iso_dep_command_len = 0;
        dfc->iso_dep_response_offset = 0;
        dfc->iso_dep_cid_valid = false;
        dfc->hardware_read_chain_active = false;
        view_dispatcher_send_custom_event(dfc->view_dispatcher, DfcCustomEventEmulate);
        FURI_LOG_I(TAG, "Halted");
        break;
    case Iso14443_4aListenerEventTypeFieldOff:
        dfc_emulator_reset_activation(emulator);
        dfc->iso_dep_last_response_valid = false;
        dfc->iso_dep_expected_pcd_block = 0;
        dfc->iso_dep_picc_block = 1;
        dfc->iso_dep_last_frame_len = 0;
        dfc->iso_dep_command_len = 0;
        dfc->iso_dep_response_offset = 0;
        dfc->iso_dep_cid_valid = false;
        dfc->hardware_read_chain_active = false;
        view_dispatcher_send_custom_event(dfc->view_dispatcher, DfcCustomEventEmulate);
        FURI_LOG_I(TAG, "Field Off");
        break;
    }

    return ret;
}
