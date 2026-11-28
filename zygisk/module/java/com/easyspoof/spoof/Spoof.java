package com.easyspoof.spoof;

import java.lang.reflect.Method;

public class Spoof {
    // Returns the spoofed value for the hooked method identified by id.
    // backup is the original method (used for passthrough where needed).
    public static native Object value(int id, Method backup, Object[] args);
}
