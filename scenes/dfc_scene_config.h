ADD_SCENE(dfc, main_menu, MainMenu, dfc_scene_main_menu_on_event, dfc_submenu_leave)
ADD_SCENE(dfc, blank_card, BlankCard, dfc_scene_blank_card_on_event, dfc_scene_submenu_popup_on_exit)
ADD_SCENE(dfc, emulate, Emulate, dfc_scene_emulate_on_event, dfc_scene_emulate_on_exit)
ADD_SCENE(dfc, read, Read, dfc_scene_read_on_event, dfc_scene_read_on_exit)
ADD_SCENE(
    dfc,
    file_select,
    FileSelect,
    dfc_scene_file_select_on_event,
    dfc_scene_file_select_on_exit)
ADD_SCENE(dfc, saved_menu, SavedMenu, dfc_scene_saved_menu_on_event, dfc_submenu_leave)
ADD_SCENE(dfc, read_success, ReadSuccess, dfc_scene_read_success_on_event, dfc_widget_leave)
ADD_SCENE(dfc, save_name, SaveName, dfc_scene_save_name_on_event, dfc_scene_save_name_on_exit)
ADD_SCENE(
    dfc,
    mutation_save,
    MutationSave,
    dfc_scene_mutation_save_on_event,
    dfc_scene_submenu_popup_on_exit)
ADD_SCENE(dfc, save_success, SaveSuccess, dfc_scene_timed_popup_on_event, dfc_scene_popup_on_exit)
ADD_SCENE(dfc, about, About, dfc_scene_about_on_event, dfc_scene_about_on_exit)
ADD_SCENE(dfc, delete, Delete, dfc_scene_delete_on_event, dfc_widget_leave)
ADD_SCENE(
    dfc,
    delete_success,
    DeleteSuccess,
    dfc_scene_timed_popup_on_event,
    dfc_scene_popup_on_exit)
ADD_SCENE(dfc, read_error, ReadError, dfc_scene_read_error_on_event, dfc_widget_leave)
ADD_SCENE(dfc, info, Info, dfc_scene_info_on_event, dfc_widget_leave)
