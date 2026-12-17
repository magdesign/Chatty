/* chatty-dino-omemo.vala
 *
 * Copyright 2026 The Chatty Authors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace ChattyDino {

public enum OmemoTrust {
    /* The user compared the fingerprint */
    VERIFIED,
    TRUSTED,
    UNTRUSTED,
    /* A new device nobody decided about yet */
    UNKNOWN
}

/**
 * A device taking part in OMEMO encryption with its key.
 */
public class OmemoDevice : Object {
    /** The address of the owner */
    public string jid { get; private set; }
    public int device_id { get; private set; }
    /** The key as hex digits in groups of eight */
    public string fingerprint { get; private set; }
    public OmemoTrust trust { get; private set; }
    /** Whether the owner still announces the device */
    public bool active { get; private set; }

    internal OmemoDevice(string jid, int device_id, string key_base64, OmemoTrust trust, bool active) {
        this.jid = jid;
        this.device_id = device_id;
        this.fingerprint = format_fingerprint(key_base64);
        this.trust = trust;
        this.active = active;
    }

    /*
     * The fingerprint is the public key without its leading type byte,
     * the same every other OMEMO client shows.
     */
    private static string format_fingerprint(string key_base64) {
        uint8[] key = Base64.decode(key_base64);
        var builder = new StringBuilder();

        for (int i = 1; i < key.length; i++) {
            if (i > 1 && (i - 1) % 4 == 0) builder.append_c(' ');
            builder.append_printf("%02x", key[i]);
        }
        return builder.str;
    }
}

}
