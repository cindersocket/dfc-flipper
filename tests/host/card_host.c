/* Runs the codec and the engine of one build on a computer:
 * card_host CARD.dfcb [CHANGED.dfcb]
 *
 * Each input line is a frame from the reader as on air, CRC included, in hex. A
 * short frame has its number of bits in front, as in `7 26`. `off` removes the
 * field. Each output line is the reply, `-` for none, and `sleep` when the card
 * waits for a wake-up.
 */
#include <furi.h>
#include <flipper_application/flipper_application.h>
#include <lib/nfc/nfc.h>

#include "../../dfc_card_plugin.h"
#include "host_common.h"

const FlipperAppPluginDescriptor* dfc_card_codec_ep(void);
const FlipperAppPluginDescriptor* dfc_card_plugin_ep(void);

struct Nfc {
    NfcEventCallback callback;
    void* context;
    unsigned sent;
};

void nfc_config(Nfc* nfc, NfcMode mode, NfcTech tech) {
    UNUSED(nfc);
    UNUSED(mode);
    UNUSED(tech);
}
void nfc_set_fdt_listen_fc(Nfc* nfc, uint32_t fdt) {
    UNUSED(nfc);
    UNUSED(fdt);
}
void nfc_start(Nfc* nfc, NfcEventCallback callback, void* context) {
    nfc->callback = callback;
    nfc->context = context;
}
void nfc_stop(Nfc* nfc) {
    assert(nfc->callback);
    nfc->callback = NULL;
}

NfcError nfc_listener_tx(Nfc* nfc, const BitBuffer* buffer) {
    assert(++nfc->sent == 1);
    if(buffer->bits % 8) printf("%zu ", buffer->bits);
    for(size_t i = 0; i < (buffer->bits + 7) / 8; i++)
        printf("%02X", buffer->data[i]);
    return NfcErrorNone;
}
NfcError nfc_iso14443a_listener_set_col_res_data(
    Nfc* nfc,
    uint8_t* uid,
    uint8_t uid_length,
    uint8_t* atqa,
    uint8_t sak) {
    UNUSED(nfc);
    fprintf(stderr, "selected as ");
    for(uint8_t i = 0; i < uid_length; i++)
        fprintf(stderr, "%02X", uid[i]);
    fprintf(stderr, " %02X%02X %02X\n", atqa[0], atqa[1], sak);
    return NfcErrorNone;
}

static void exchange(Nfc* nfc, char* line) {
    if(strncmp(line, "tick ", 5) == 0) {
        host_tick_ms += (uint32_t)strtoul(line + 5, NULL, 10);
        puts("ok");
        fflush(stdout);
        return;
    }
    if(strncmp(line, "settick ", 8) == 0) {
        host_tick_ms = (uint32_t)strtoul(line + 8, NULL, 10);
        puts("ok");
        fflush(stdout);
        return;
    }
    NfcEvent event = {.type = NfcEventTypeFieldOff};
    BitBuffer request = {0};
    if(strncmp(line, "off", 3) != 0) {
        event = (NfcEvent){.type = NfcEventTypeRxEnd, .data.buffer = &request};
        char* space = strchr(line, ' ');
        const char* hex = space ? space + 1 : line;
        size_t length = 0;
        for(unsigned octet; sscanf(hex, "%2x", &octet) == 1; hex += 2)
            request.data[length++] = (uint8_t)octet;
        request.bits = space ? strtoul(line, NULL, 10) : length * 8;
    }
    nfc->sent = 0;
    const NfcCommand command = nfc->callback(event, nfc->context);
    if(!nfc->sent) printf("-");
    // Silence needs the receiver restarted, or the card never hears another frame.
    assert(nfc->sent || command != NfcCommandContinue);
    puts(command == NfcCommandSleep ? " sleep" : "");
    fflush(stdout);
}

static void notify(void* context, DfcCardEvent event) {
    UNUSED(context);
    fprintf(stderr, "event %u\n", (unsigned)event);
}

int main(int argc, char** argv) {
    if(argc < 2) return 2;
    const DfcCardCodec* codec = dfc_card_codec_ep()->entry_point;
    const DfcCardEngine* engine = dfc_card_plugin_ep()->entry_point;
    DfcCardStatus status;
    void* card = read_card(codec, argv[1], &status);
    if(!card) {
        fprintf(stderr, "status %u\n", (unsigned)status);
        return 1;
    }
    DfcCardDescription description;
    codec->describe(card, &description);
    fprintf(
        stderr, "%s\n%s\n%s\n", description.uid, description.summary[0], description.summary[1]);

    Nfc nfc = {0};
    // A card of another build is not looked at.
    assert(!engine->start(card, codec->layout + 1, &nfc, notify, NULL, &status));
    assert(status == DfcCardUnsupported);
    DfcRunningCard* running = engine->start(card, codec->layout, &nfc, notify, NULL, &status);
    if(!running) return 1;
    char line[1200];
    while(fgets(line, sizeof(line), stdin))
        exchange(&nfc, line);
    fprintf(stderr, "changed %d\n", engine->stop(running));

    if(argc > 2 && !write_card(codec, card, argv[2])) return 1;
    free(card);
    return 0;
}
