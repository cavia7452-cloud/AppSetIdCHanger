package com.easyspoof.spoof;

import java.lang.reflect.Member;
import java.lang.reflect.Method;

// Per-hook callback object for LSPlant. Carries an integer id identifying which
// identifier to spoof; callback() defers entirely to native code.
public class Hooker {
    public Method backup;
    public int id;
    private Member target;

    private Hooker() {}

    private native Method doHook(Member original, Method callback);

    public Object callback(Object[] args) {
        return Spoof.value(id, backup, args);
    }

    public static Hooker hook(Member target, int id) {
        Hooker h = new Hooker();
        h.id = id;
        try {
            Method cb = Hooker.class.getDeclaredMethod("callback", Object[].class);
            Method r = h.doHook(target, cb);
            if (r == null) return null;
            h.backup = r;
            h.target = target;
        } catch (NoSuchMethodException e) {
            return null;
        }
        return h;
    }
}
