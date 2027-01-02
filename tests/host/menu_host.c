/* The real menu scenes, chosen from as a user would. */
#include "../../dfc_i.h"

typedef struct {
    const char* label;
    uint32_t index;
    SubmenuItemCallback callback;
    void* context;
} Item;

static struct {
    Item items[32];
    size_t count;
    const char* header;
    uint32_t chosen;
    DfcScene next;
    char loaded[128];
    bool load_fails;
    unsigned closed;
    unsigned errors;
    uint32_t state[DfcSceneNum];
} ui;

static FuriString* path;

// ---------------------------------------------------------------- firmware ---

void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* context) {
    assert(ui.count < sizeof(ui.items) / sizeof(ui.items[0]));
    ui.items[ui.count++] = (Item){label, index, callback, context};
}
void submenu_reset(Submenu* submenu) {
    ui.count = 0;
    ui.header = NULL;
}
void submenu_set_header(Submenu* submenu, const char* header) {
    ui.header = header;
}
void submenu_set_selected_item(Submenu* submenu, uint32_t index) {
}
void view_dispatcher_send_custom_event(ViewDispatcher* dispatcher, uint32_t event) {
    ui.chosen = event;
}
void view_dispatcher_switch_to_view(ViewDispatcher* dispatcher, uint32_t view) {
    assert(view == DfcViewMenu || view == DfcViewPopup);
}
void popup_reset(Popup* popup) {
    (void)popup;
}
void popup_set_header(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    (void)popup;
    (void)text;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
}
void scene_manager_next_scene(SceneManager* manager, uint32_t scene) {
    ui.next = (DfcScene)scene;
}
bool scene_manager_previous_scene(SceneManager* manager) {
    return false;
}
void scene_manager_set_scene_state(SceneManager* manager, uint32_t scene, uint32_t state) {
    ui.state[scene] = state;
}
uint32_t scene_manager_get_scene_state(const SceneManager* manager, uint32_t scene) {
    return ui.state[scene];
}

// --------------------------------------------------------------------- app ---

Submenu* dfc_submenu_take(Dfc* dfc) {
    return dfc->submenu;
}
void dfc_submenu_leave(void* context) {
    Dfc* dfc = context;
    submenu_reset(dfc->submenu);
}
void dfc_scene_submenu_popup_on_exit(void* context) {
    Dfc* dfc = context;
    dfc_submenu_leave(dfc);
    popup_reset(dfc->popup);
}
void dfc_submenu_callback(void* context, uint32_t index) {
    Dfc* dfc = context;
    view_dispatcher_send_custom_event(dfc->view_dispatcher, index);
}
void dfc_show_status(Dfc* dfc, const char* title) {
    (void)dfc;
    (void)title;
}
FuriString* dfc_credential_storage_load_path(void) {
    return path;
}
void dfc_credential_storage_show_error(const char* message) {
    ui.errors++;
}
void dfc_card_host_close(DfcCardHost* host) {
    ui.closed++;
}
bool dfc_load_card(Dfc* dfc, const char* from, char* message, size_t message_size) {
    snprintf(ui.loaded, sizeof(ui.loaded), "%s", from);
    snprintf(message, message_size, "%s", ui.load_fails ? "refused" : "");
    return !ui.load_fails;
}

// ------------------------------------------------------------------- tests ---

typedef struct {
    void (*enter)(void*);
    bool (*event)(void*, SceneManagerEvent);
    void (*leave)(void*);
} Scene;
static const Scene main_menu = {
    dfc_scene_main_menu_on_enter,
    dfc_scene_main_menu_on_event,
    dfc_submenu_leave};
static const Scene types = {
    dfc_scene_blank_card_on_enter,
    dfc_scene_blank_card_on_event,
    dfc_scene_submenu_popup_on_exit};
static const Scene card = {
    dfc_scene_saved_menu_on_enter,
    dfc_scene_saved_menu_on_event,
    dfc_submenu_leave};

static bool offers(const char* label) {
    for(size_t i = 0; i < ui.count; i++)
        if(strcmp(ui.items[i].label, label) == 0) return true;
    return false;
}

// Opens the scene, chooses the item and returns the scene that follows.
static DfcScene choose(Dfc* dfc, const Scene* scene, const char* label) {
    ui.next = DfcSceneNum;
    scene->enter(dfc);
    assert(offers(label));
    for(size_t i = 0; i < ui.count; i++) {
        if(strcmp(ui.items[i].label, label) != 0) continue;
        ui.items[i].callback(ui.items[i].context, ui.items[i].index);
        break;
    }
    const SceneManagerEvent event = {SceneManagerEventTypeCustom, ui.chosen};
    assert(scene->event(dfc, event));
    scene->leave(dfc);
    assert(ui.count == 0);
    return ui.next;
}

int main(void) {
    static Dfc dfc;
    path = furi_string_alloc();

    assert(choose(&dfc, &main_menu, "Credential Type") == DfcSceneBlankCard);
    assert(choose(&dfc, &main_menu, "Load") == DfcSceneFileSelect);
    assert(choose(&dfc, &main_menu, "About") == DfcSceneAbout);

    // Every type opens its own blank card, without the file or name of the one before.
    for(size_t i = 0; i < dfc_blank_card_count; i++) {
        furi_string_set(path, "data/old.dfc");
        strcpy(dfc.credential_name, "old");
        ui.closed = 0;
        assert(choose(&dfc, &types, dfc_blank_cards[i].name) == DfcSceneSavedMenu);
        assert(ui.closed == 1);
        assert(strncmp(ui.loaded, "assets/", 7) == 0);
        assert(strcmp(ui.loaded + 7, dfc_blank_cards[i].file) == 0);
        assert(furi_string_empty(path) && dfc.credential_name[0] == '\0');
    }

    // A new card can be saved, but there is no file to delete or copy.
    card.enter(&dfc);
    assert(offers("Save") && !offers("Save Copy") && !offers("Delete"));
    card.leave(&dfc);
    assert(choose(&dfc, &card, "NFC Emulate") == DfcSceneEmulate);
    assert(choose(&dfc, &card, "Read Card") == DfcSceneRead);
    assert(choose(&dfc, &card, "Save") == DfcSceneSaveName);
    assert(choose(&dfc, &card, "Info") == DfcSceneInfo);

    furi_string_set(path, "data/card.dfc");
    card.enter(&dfc);
    assert(!offers("Save"));
    card.leave(&dfc);
    assert(choose(&dfc, &card, "Save Copy") == DfcSceneSaveName);
    assert(choose(&dfc, &card, "Delete") == DfcSceneDelete);

    // Going back closes the card and leaves the way back to the scene manager.
    ui.closed = 0;
    assert(!card.event(&dfc, (SceneManagerEvent){.type = SceneManagerEventTypeBack}));
    assert(ui.closed == 1);

    // A type that can not be opened says so and stays in the list.
    ui.load_fails = true;
    assert(choose(&dfc, &types, dfc_blank_cards[0].name) == DfcSceneNum);
    assert(ui.errors == 1);

    furi_string_free(path);
    return 0;
}
