#pragma once
#define RECORD_NOTIFICATION "notification"
typedef struct NotificationApp NotificationApp;
typedef struct {
    int type;
} NotificationMessage;
typedef const NotificationMessage* NotificationSequence[];
extern const NotificationMessage message_blink_start_10, message_blink_set_color_blue,
    message_do_not_reset, message_blink_stop;
extern const NotificationSequence sequence_blink_start_blue;
extern const NotificationSequence sequence_blink_stop;
extern const NotificationSequence sequence_success;
extern const NotificationSequence sequence_error;
void notification_message(NotificationApp* app, const NotificationSequence* sequence);
