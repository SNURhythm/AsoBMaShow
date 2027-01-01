package com.snurhythm.asobmashow;

import java.util.HashMap;
import java.util.HashSet;
import java.util.UUID;

/** Exercise the activity's real notification lifecycle methods without an Android service. */
public class AndroidKomboNotificationFixture {
    static class Build { static class VERSION { static int SDK_INT = 33; } }
    static class Manifest { static class permission { static String POST_NOTIFICATIONS = "post"; } }
    static class PackageManager { static int PERMISSION_GRANTED = 0; }
    static class Context {
        static final int MODE_PRIVATE = 0, NOTIFICATION_SERVICE = 1, ALARM_SERVICE = 2;
        final NotificationManager notices = new NotificationManager();
        final AlarmManager alarms = new AlarmManager();
        final SharedPreferences store = new SharedPreferences();
        int permission;
        Object getSystemService(int service) { return service == ALARM_SERVICE ? alarms : notices; }
        SharedPreferences getSharedPreferences(String name, int mode) { return store; }
        int checkSelfPermission(String name) { return permission; }
    }
    static class SharedPreferences {
        final HashMap<String, String> values = new HashMap<>();
        int commits;
        String getString(String key, String fallback) { return values.getOrDefault(key, fallback); }
        boolean getBoolean(String key, boolean fallback) { return fallback; }
        SharedPreferences edit() { return this; }
        SharedPreferences remove(String key) { values.remove(key); return this; }
        SharedPreferences putString(String key, String value) { values.put(key, value); return this; }
        boolean commit() { ++commits; return true; }
    }
    static class Intent {
        String action;
        String profile;
        Intent(Context context, Class<?> target) {}
        Intent setAction(String value) { action = value; return this; }
        String getAction() { return action; }
        Intent putExtra(String key, Object value) { return this; }
        String getStringExtra(String key) { return profile; }
        void removeExtra(String key) { profile = null; }
    }
    static class PendingIntent {
        static final int FLAG_UPDATE_CURRENT = 1, FLAG_IMMUTABLE = 2, FLAG_NO_CREATE = 4;
        static int lookups, created;
        static PendingIntent getBroadcast(Context context, int id, Intent intent, int flags) {
            ++lookups;
            if ((flags & FLAG_NO_CREATE) == 0) ++created;
            else if (!context.alarms.live.contains(id)) return null;
            return new PendingIntent();
        }
    }
    static class NotificationChannel {
        int importance;
        NotificationChannel(String id, String name, int level) { importance = level; }
        int getImportance() { return importance; }
    }
    static class NotificationManager {
        static final int IMPORTANCE_DEFAULT = 3, IMPORTANCE_NONE = 0;
        NotificationChannel channel;
        int created;
        boolean enabled = true;
        final HashSet<Integer> removed = new HashSet<>();
        void createNotificationChannel(NotificationChannel value) {
            ++created;
            if (channel == null) channel = value;
        }
        NotificationChannel getNotificationChannel(String id) { return channel; }
        boolean areNotificationsEnabled() { return enabled; }
        void cancel(String channel, int id) { removed.add(id); }
    }
    static class AlarmManager {
        final HashSet<Integer> live = new HashSet<>();
        int cancelled;
        void cancel(PendingIntent intent) { ++cancelled; }
    }
    static class JSONArray {
        int size;
        JSONArray(String encoded) {
            if (!encoded.startsWith("[") || !encoded.endsWith("]")) throw new IllegalArgumentException();
            size = encoded.equals("[]") ? 0 : encoded.split(",").length;
        }
        int length() { return size; }
    }
    static class KomboNotifications {
        NOTIFICATION_METHODS
        static int schedules;
        static void reschedule(Context context) { ++schedules; }
    }
    public static void main(String[] args) {
        Context context = new Context();
        for (int i = 0; i < 60; ++i) {
            KomboNotifications.returned(context, null);
            KomboNotifications.replace(context, "[]");
            assert KomboNotifications.permission(context).equals("granted");
        }
        assert context.store.commits == 0 && KomboNotifications.schedules == 0;
        assert PendingIntent.lookups == 0 && context.notices.removed.isEmpty();
        assert context.notices.created == 1;
        context.notices.channel.importance = 0;
        assert KomboNotifications.permission(context).equals("denied");
        context.notices.channel.importance = 3;
        context.notices.enabled = false;
        assert KomboNotifications.permission(context).equals("denied");
        context.notices.enabled = true;
        context.permission = -1;
        assert KomboNotifications.permission(context).equals("ask");
        context.permission = 0;
        assert KomboNotifications.permission(context).equals("granted");
        assert context.notices.created == 1;

        // The null slot already fired and may still be visible in the tray.
        int base = KomboNotifications.BASE;
        context.alarms.live.add(base);
        context.store.putString("plan", "[{},null]").putString("generation", "old");
        Intent tap = new Intent(context, null).setAction(KomboNotifications.TAP);
        tap.profile = "player";
        KomboNotifications.returned(context, tap);
        assert KomboNotifications.takeTap().equals("player") && tap.profile == null;
        assert PendingIntent.lookups == 2 && context.alarms.cancelled == 1;
        assert context.notices.removed.equals(java.util.Set.of(base, base + 1));
        assert context.store.values.isEmpty() && context.store.commits == 1;
        KomboNotifications.returned(context, null);
        assert context.store.commits == 1 && PendingIntent.lookups == 2;

        KomboNotifications.replace(context, "[{}]");
        assert KomboNotifications.schedules == 1 && context.store.commits == 2;
        KomboNotifications.replace(context, "[]");
        assert context.store.values.isEmpty() && PendingIntent.lookups == 3;
        context.store.putString("plan", "[{}]");
        KomboNotifications.returned(context, null);
        assert PendingIntent.lookups == 4;
        context.store.putString("generation", "incomplete");
        KomboNotifications.returned(context, null);
        assert PendingIntent.lookups == 60 && context.notices.removed.size() == 56;
        assert PendingIntent.created == 0;
    }
}
