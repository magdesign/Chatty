/* chatty-dino-notifier.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

/**
 * Receives the notification requests of libdino.
 *
 * libdino decides what's worth a notification and waits for a provider to
 * show it. They are forwarded to the conversations so Chatty can show them
 * like the ones of the other protocols.
 */
internal class Notifier : Dino.NotificationProvider, Object {
    private weak Client client;

    public Notifier(Client client) {
        this.client = client;
    }

    public double get_priority() {
        return 1;
    }

    /* libdino asks before the message made it into the list of the conversation */
    private void notify_later(Dino.Entities.Conversation dino_conversation) {
        Idle.add(() => {
            if (client == null) return Source.REMOVE;

            Conversation? conversation = client.find_conversation(dino_conversation);
            if (conversation != null) conversation.message_notification();
            return Source.REMOVE;
        });
    }

    public async void notify_message(Dino.Entities.Message message, Dino.Entities.Conversation conversation, string conversation_display_name, string? participant_display_name) {
        notify_later(conversation);
    }

    public async void notify_file(Dino.Entities.FileTransfer file_transfer, Dino.Entities.Conversation conversation, bool is_image, string conversation_display_name, string? participant_display_name) {
        notify_later(conversation);
    }

    public async void retract_content_item_notifications() {
    }

    public async void retract_conversation_notifications(Dino.Entities.Conversation conversation) {
        if (client == null) return;

        Conversation? bridge_conversation = client.find_conversation(conversation);
        if (bridge_conversation != null) bridge_conversation.withdraw_notification();
    }

    /* Calls aren't supported */
    public async void notify_call(Dino.Entities.Call call, Dino.Entities.Conversation conversation, bool video, bool multiparty, string conversation_display_name) {
    }

    public async void retract_call_notification(Dino.Entities.Call call, Dino.Entities.Conversation conversation) {
    }

    /* The state of the account tells about connection errors */
    public async void notify_connection_error(Dino.Entities.Account account, Dino.ConnectionManager.ConnectionError error) {
    }

    public async void notify_subscription_request(Dino.Entities.Conversation conversation) {
    }

    public async void notify_muc_invite(Dino.Entities.Account account, Xmpp.Jid room_jid, Xmpp.Jid from_jid, string inviter_display_name) {
    }

    public async void notify_voice_request(Dino.Entities.Conversation conversation, Xmpp.Jid from_jid) {
    }
}

}
