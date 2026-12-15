-keep class com.ponyemu.j2me.plugin.PluginEntry {
    public <init>();
    public *;
}

# The host supplies these interfaces at runtime. Keep callback and session method names.
-keep class * implements com.ponyemu.j2me.api.J2mePlugin$Session { public *; }

-keep class javax.microedition.shell.VmLcdUi { *; }

# MIDlets link against the original names of vendor APIs at runtime.
-keep class javax.bluetooth.** { *; }
-keep class javax.obex.** { *; }
-keep class javax.wireless.** { *; }
-keep class com.kddi.** { *; }
-keep class com.samsung.util.** { *; }
-keep class com.sonyericsson.accelerometer.** { *; }
-keep class com.sprintpcs.media.** { *; }
-keep class com.mascotcapsule.micro3d.v3.** { *; }
-keep class com.jblend.** { *; }
-keep class com.mexa.** { *; }
-keep class com.mot.** { *; }
-keep class com.j_phone.** { *; }
-keep class com.sun.midp.midlet.** { *; }
-keep class com.vodafone.** { *; }
-keep class mmpp.media.** { *; }
-keep class org.microemu.** { *; }
