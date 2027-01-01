package com.snurhythm.asobmashow;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.NotificationManager;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.media.MediaDescription;
import android.media.MediaMetadata;
import android.media.MediaPlayer;
import android.media.PlaybackParams;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.net.ConnectivityManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.os.Environment;
import android.os.Handler;
import android.os.SystemClock;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.util.Log;
import android.view.View;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLSurface;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;
import java.util.function.BiPredicate;
import java.util.function.BooleanSupplier;

public class AsoBMaShowActivity extends SDLActivity {
    // deviceId comes from the active AAudio stream, not the connected-device list.
    public int audioOutputBluetoothType(int deviceId) {
        AudioManager manager = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
        if (manager == null) return -1;
        for (android.media.AudioDeviceInfo device : manager.getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            if (device.getId() != deviceId) continue;
            int type = device.getType();
            return type == android.media.AudioDeviceInfo.TYPE_BLUETOOTH_A2DP
                    || type == android.media.AudioDeviceInfo.TYPE_BLUETOOTH_SCO
                    || type == android.media.AudioDeviceInfo.TYPE_HEARING_AID
                    || type == android.media.AudioDeviceInfo.TYPE_BLE_HEADSET
                    || type == android.media.AudioDeviceInfo.TYPE_BLE_SPEAKER
                    || type == android.media.AudioDeviceInfo.TYPE_BLE_BROADCAST ? 1 : 0;
        }
        return -1;
    }

    // UI-thread fields; each JNI-owned document gates its own queued work.
    NativeDocumentView nativeDocumentView;
    boolean nativeDocumentDestroyed;
    private boolean nativeDocumentBackKey;

    public String shareResultImage(String path, String text) {
        java.util.concurrent.FutureTask<String> present = new java.util.concurrent.FutureTask<>(() -> {
            try {
                android.net.Uri uri = androidx.core.content.FileProvider.getUriForFile(
                        this, getPackageName() + ".resultshare", new java.io.File(path));
                Intent share = new Intent(Intent.ACTION_SEND);
                share.setType("image/png");
                share.putExtra(Intent.EXTRA_TEXT, text);
                share.putExtra(Intent.EXTRA_STREAM, uri);
                share.setClipData(android.content.ClipData.newRawUri("Result", uri));
                share.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                startActivity(Intent.createChooser(share, null));
                return "";
            } catch (RuntimeException error) {
                return "Could not open result sharing: " + error.getMessage();
            }
        });
        runOnUiThread(present);
        try {
            return present.get();
        } catch (Exception error) {
            return "Could not open result sharing";
        }
    }

    public NativeDocumentView openNativeDocument(long id, byte[] text,
            float x, float y, float width, float height,
            int foreground, int background, int highlight, float fontSize) {
        NativeDocumentView document = new NativeDocumentView(this, id);
        document.open(text, x, y, width, height, foreground, background, highlight, fontSize);
        return document;
    }

    View nativeDocumentSurface() { return mSurface; }

    @Override public void onBackPressed() {
        if (nativeDocumentView != null && nativeDocumentView.handleBack()) return;
        super.onBackPressed();
    }

    @Override public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        int key = event.getKeyCode();
        if ((key == android.view.KeyEvent.KEYCODE_BACK || key == android.view.KeyEvent.KEYCODE_ESCAPE)
                && (nativeDocumentView != null || nativeDocumentBackKey)) {
            if (event.getAction() == android.view.KeyEvent.ACTION_DOWN) nativeDocumentBackKey = true;
            if (event.getAction() == android.view.KeyEvent.ACTION_UP) {
                nativeDocumentBackKey = false;
                if (!event.isCanceled() && nativeDocumentView != null) nativeDocumentView.handleBack();
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    private ReadmeTranslator readmeTranslator;
    public void translateReadme(long id, byte[] data, String target) {
        runOnUiThread(() -> {
            if (isDestroyed()) return;
            if (readmeTranslator == null) readmeTranslator = new ReadmeTranslator(this);
            readmeTranslator.start(id, data, target);
        });
    }
    public void cancelReadmeTranslation(long id) {
        runOnUiThread(() -> { if (readmeTranslator != null) readmeTranslator.cancel(id); });
    }

    @Override
    protected SDLSurface createSDLSurface(Context context) {
        return new AsoBMaShowSurface(context);
    }

    @Override
    protected void messageboxCreateAndShow(Bundle args) {
        int[] buttonIds = args.getIntArray("buttonIds");
        String[] buttonTexts = args.getStringArray("buttonTexts");
        // SDL's custom message layout does not scroll long help text. The
        // platform message area scrolls while keeping its action buttons visible.
        if ((args.getInt("flags") & 0x40 /* SDL_MESSAGEBOX_INFORMATION */) == 0
                || buttonIds == null || buttonIds.length < 1 || buttonIds.length > 2
                || buttonTexts == null || buttonTexts.length != buttonIds.length) {
            super.messageboxCreateAndShow(args);
            return;
        }
        try {
            int primaryButton = buttonIds.length - 1;
            AlertDialog.Builder builder = new AlertDialog.Builder(this)
                    .setTitle(args.getString("title"))
                    .setMessage(args.getString("message"))
                    .setPositiveButton(buttonTexts[primaryButton],
                            (dialog, which) -> messageboxSelection[0] = buttonIds[primaryButton])
                    .setOnDismissListener(dialog -> {
                        synchronized (messageboxSelection) { messageboxSelection.notifyAll(); }
                    });
            if (buttonIds.length == 2) {
                builder.setNegativeButton(buttonTexts[0],
                        (dialog, which) -> messageboxSelection[0] = buttonIds[0]);
            }
            builder.show();
        } catch (RuntimeException error) {
            Log.w("AsoBMaShow", "Could not show information dialog", error);
            synchronized (messageboxSelection) { messageboxSelection.notifyAll(); }
        }
    }

    private static final int REQUEST_OPEN_ARCHIVE = 0x41534f44;
    private static final int REQUEST_OPEN_IMPORT_FOLDER = 0x41534f46;
    private static final int REQUEST_POST_NOTIFICATIONS = 0x41534f47;
    private static final int FIRST_DOCUMENT_HANDOFF_REQUEST = 0x5300;
    private static final int LAST_DOCUMENT_HANDOFF_REQUEST = 0xffff;
    private static final DocumentHandoffRequestCodeAllocator
            DOCUMENT_HANDOFF_REQUEST_CODES =
            new DocumentHandoffRequestCodeAllocator(
                    FIRST_DOCUMENT_HANDOFF_REQUEST,
                    LAST_DOCUMENT_HANDOFF_REQUEST);
    private static final String ERROR_PREFIX = "__ERROR__:";
    private static final String CANCELLED_RESULT = "__CANCELLED__";
    private static final String SUCCESS_RESULT = "__OK__";
    private static final String PENDING_IMPORT_RESULT = "__PENDING_ARCHIVE_IMPORT__";
    private static final int MAX_TEXT_DOWNLOAD_BYTES = 16 * 1024 * 1024;
    private static final long NATIVE_MUSIC_UNKNOWN_QUEUE_ID = -1L;
    private boolean notificationPermissionRequestStarted;
    private boolean nativeReady;
    private final Handler documentsRefreshHandler = new Handler(Looper.getMainLooper());
    private long documentsRefreshTask;
    private long documentsRefreshRevision;
    private boolean requireDocumentsStorage() {
        if (AsoBMaShowDocumentsProvider.storageAvailable(this)) return true;
        android.widget.Toast.makeText(this, R.string.documents_disconnected, android.widget.Toast.LENGTH_LONG).show();
        // Go through SDL shutdown so existing DBs and background jobs close
        // against their original storage. Only a fresh process can choose a root.
        finish();
        return false;
    }

    private final Runnable documentsRefreshPoll = new Runnable() {
        @Override public void run() {
            if (!requireDocumentsStorage()) return;
            long delay = 1000;
            DocumentsLibraryChanges changes = AsoBMaShowDocumentsProvider.changes(AsoBMaShowActivity.this);
            try {
                if (documentsRefreshTask != 0) {
                    int status = nativeDocumentsRefreshStatus(documentsRefreshTask);
                    if (status != 0) {
                        if (status > 0) changes.acknowledge(documentsRefreshRevision);
                        else delay = 30000;
                        documentsRefreshTask = 0;
                    }
                } else {
                    long revision = changes.readyRevision(SystemClock.elapsedRealtime());
                    if (revision != 0) {
                        documentsRefreshTask = nativeRefreshDocumentsLibrary();
                        if (documentsRefreshTask != 0) documentsRefreshRevision = revision;
                    }
                }
            } catch (UnsatisfiedLinkError ignored) {
                // The provider can run before SDL has loaded the native library.
            }
            documentsRefreshHandler.postDelayed(this, delay);
        }
    };

    private void startDocumentsLibraryRefresh() {
        documentsRefreshHandler.removeCallbacks(documentsRefreshPoll);
        documentsRefreshHandler.postDelayed(documentsRefreshPoll, 1000);
    }

    private void stopDocumentsLibraryRefresh() {
        documentsRefreshHandler.removeCallbacks(documentsRefreshPoll);
    }


    private final NativeFolderPickerRequests folderPickerRequests =
            new NativeFolderPickerRequests();
    private final Object archivePickerLock = new Object();
    private CountDownLatch archivePickerLatch;
    private final AtomicReference<Uri> archivePickerUri = new AtomicReference<>(null);
    private final AtomicReference<String> archivePickerName = new AtomicReference<>("");
    private final AtomicReference<Boolean> archivePickerTree = new AtomicReference<>(false);
    private final AtomicInteger archivePickerGrantFlags = new AtomicInteger();
    private final AtomicReference<String> archivePickerError = new AtomicReference<>("");
    private final Object documentHandoffLock = new Object();
    private DocumentHandoffOperation documentHandoffOperation;
    private static final DocumentHandoffTokenRegistry DOCUMENT_HANDOFF_TOKENS =
            new DocumentHandoffTokenRegistry();
    private static final String TAG = "AsoBMaShow";
    private static final DocumentHandoffRollbackCoordinator
            DOCUMENT_HANDOFF_ROLLBACKS =
            DocumentHandoffRollbackCoordinator.createDefault(
                    ignored -> Log.e(
                            TAG,
                            "Could not restore an empty export destination."));
    private boolean documentHandoffDestroyed = false;
    private final Object pendingArchiveImportLock = new Object();
    private final ArrayDeque<PendingImportRequest> pendingArchiveImportRequests =
            new ArrayDeque<>();
    private boolean pendingArchiveImportCopyRunning = false;
    private volatile boolean pendingArchiveImportsDestroyed = false;
    private Thread pendingArchiveImportWorker;
    private PendingImportRequest activePendingImportRequest;
    // Guarded by resourceDirectoryCache, including lookups on parser workers.
    private final Map<String, Map<String, String>> chartIdsByTree = new HashMap<>();
    private final ConcurrentHashMap<String, String> transientDocumentIdCache = new ConcurrentHashMap<>();
    private final ResourceDirectoryCache resourceDirectoryCache = new ResourceDirectoryCache();
    private final Object nativeMusicLock = new Object();
    private final Object midiInputLock = new Object();
    private final Object gyroscopeTurntableLock = new Object();
    private AsoBMaShowMidiManager midiInputManager;
    private AsoBMaShowGyroscopeTurntableManager gyroscopeTurntableManager;
    private boolean gyroscopeActivityResumed;
    private MediaPlayer nativeMusicPlayer;
    private NativePcmMusicPlayer nativeMusicStream;
    private AudioFocusRequest nativeMusicFocusRequest;
    private boolean nativeMusicResumeAfterFocus;
    private boolean nativeMusicHasFocus;
    // Keep the foreground/audio-focus lease while native queue logic prepares
    // the next backend. Explicit pause/stop or a failed handoff releases it.
    private boolean nativeMusicHandoff;
    private long nativeMusicTransportGeneration;
    private boolean nativeMusicTransportPending;
    private long nativeMusicFocusGeneration;
    private MediaSession nativeMusicSession;
    private String nativeMusicTitle = "AsoBMaShow";
    private String nativeMusicArtist = "AsoBMaShow";
    private String nativeMusicAlbum = "";
    private String nativeMusicArtworkPath = "";
    private Bitmap nativeMusicArtwork;
    private long nativeMusicDurationMicros = 0;
    private float nativeMusicPlaybackRate = 1.0f;
    private boolean nativeMusicTimeStretch = false;
    private String nativeMusicQueueTitle = "";
    private final ArrayList<MediaSession.QueueItem> nativeMusicQueue = new ArrayList<>();
    private long nativeMusicActiveQueueItemId = NATIVE_MUSIC_UNKNOWN_QUEUE_ID;

    private static class PendingImportRequest {
        final String token = UUID.randomUUID().toString();
        final Uri uri;
        final String displayName;
        final boolean isTree;
        final boolean moveSource;
        final String error;
        final int grantFlags;

        PendingImportRequest(Uri uri, String displayName, boolean isTree, String error, boolean moveSource) {
            this(uri, displayName, isTree, error, moveSource, 0);
        }

        PendingImportRequest(Uri uri, String displayName, boolean isTree, String error, boolean moveSource, int grantFlags) {
            this.grantFlags = grantFlags;
            this.uri = uri;
            this.displayName = displayName;
            this.isTree = isTree;
            this.moveSource = isTree && moveSource;
            this.error = error;
        }
    }

    private enum DocumentHandoffKind {
        IMPORT,
        EXPORT
    }

    private static class DocumentHandoffOperation {
        final DocumentHandoffKind kind;
        final String operationToken;
        final int requestCode;
        final CountDownLatch selectionLatch = new CountDownLatch(1);
        volatile boolean cancelled = false;
        volatile CancellationSignal providerCancellation;
        volatile ParcelFileDescriptor providerDescriptor;
        boolean pickerLaunched = false;
        boolean selectionCompleted = false;
        String originalSourceName = "";
        Uri uri;
        String result = "";

        DocumentHandoffOperation(DocumentHandoffKind kind, String operationToken,
                                 int requestCode) {
            this.kind = kind;
            this.operationToken = operationToken;
            this.requestCode = requestCode;
        }
    }

    private static class DocumentSelection {
        final DocumentHandoffOperation operation;
        final Uri uri;
        final String result;

        DocumentSelection(DocumentHandoffOperation operation, Uri uri, String result) {
            this.operation = operation;
            this.uri = uri;
            this.result = result;
        }
    }

    private static class DocumentHandoffCancelledException extends IOException {
        DocumentHandoffCancelledException() {
            super("Document handoff was cancelled.");
        }
    }

    public String komboNotifications(String operation, String argument) {
        if (operation.equals("permission")) return KomboNotifications.permission(this);
        if (operation.equals("tap")) return KomboNotifications.takeTap();
        runOnUiThread(() -> {
            if (operation.equals("replace")) KomboNotifications.replace(this, argument);
            else if (operation.equals("request")) KomboNotifications.request(this);
            else if (operation.equals("settings")) KomboNotifications.settings(this);
        });
        return "";
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // SDL returns after showing its loader error dialog. This Activity must
        // still forward lifecycle events to SDL without calling into main.
        nativeReady = !mBrokenLibraries && requireDocumentsStorage();
        if (!nativeReady) return;
        // SDL queues a windowed-style command during onCreate. Restore immersive
        // mode after that command, without its blocking native resize handshake.
        getWindow().getDecorView().post(this::restoreImmersiveMode);
        AndroidDisplayRefreshRate.requestHighestRefreshRate(getWindow());
        if (mSurface != null) {
            mSurface.getHolder().addCallback(new SurfaceHolder.Callback() {
                @Override public void surfaceCreated(SurfaceHolder holder) {
                    AndroidDisplayRefreshRate.requestHighestRefreshRate(
                            getWindow(), holder.getSurface());
                }

                @Override public void surfaceChanged(SurfaceHolder holder, int format,
                                                     int width, int height) {
                    AndroidDisplayRefreshRate.requestHighestRefreshRate(
                            getWindow(), holder.getSurface());
                }

                @Override public void surfaceDestroyed(SurfaceHolder holder) {}
            });
        }
        KomboNotifications.acceptTap(getIntent());
        BmsDownloads.acceptTap(getIntent());
        handleArchiveImportIntent(getIntent());
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (nativeReady && hasFocus) {
            restoreImmersiveMode();
            AndroidDisplayRefreshRate.requestHighestRefreshRate(getWindow(), getNativeSurface());
        }
    }

    @Override
    public void onConfigurationChanged(Configuration configuration) {
        super.onConfigurationChanged(configuration);
        if (!nativeReady) return;
        AndroidDisplayRefreshRate.requestHighestRefreshRate(getWindow(), getNativeSurface());
    }

    private void restoreImmersiveMode() {
        Window window = getWindow();
        window.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        window.clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN);
        window.getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        mFullscreenModeActive = true;
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
            WindowInsetsController insets = window.getInsetsController();
            if (insets != null) {
                insets.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                insets.hide(WindowInsets.Type.systemBars());
            }
        }
    }

    @Override
    protected void onResume() {
        if (nativeReady) KomboNotifications.returned(this, getIntent());
        super.onResume();
        if (!nativeReady) return;
        synchronized (gyroscopeTurntableLock) {
            gyroscopeActivityResumed = true;
            if (gyroscopeTurntableManager != null) {
                gyroscopeTurntableManager.setActivityResumed(true);
            }
        }
        nativeGyroscopeActivityResumed();
        folderPickerRequests.onResume(this::hasManageExternalStorageAccess);
        startDocumentsLibraryRefresh();
    }

    @Override
    protected void onPause() {
        if (!nativeReady) {
            super.onPause();
            return;
        }
        KomboNotifications.paused();
        stopDocumentsLibraryRefresh();
        folderPickerRequests.onPause();
        synchronized (gyroscopeTurntableLock) {
            gyroscopeActivityResumed = false;
            if (gyroscopeTurntableManager != null) {
                gyroscopeTurntableManager.setActivityResumed(false);
            }
        }
        nativeGyroscopeActivityPaused();
        super.onPause();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (!nativeReady) return;
        setIntent(intent);
        KomboNotifications.acceptTap(intent);
        BmsDownloads.acceptTap(intent);
        handleArchiveImportIntent(intent);
    }

    @Override
    protected void onDestroy() {
        if (!nativeReady) {
            super.onDestroy();
            return;
        }
        nativeReady = false;
        nativeDocumentDestroyed = true;
        if (nativeDocumentView != null) nativeDocumentView.activityDestroyed();
        if (readmeTranslator != null) readmeTranslator.cancel(0);
        stopDocumentsLibraryRefresh();
        folderPickerRequests.destroy();
        cancelPendingChartImports();
        synchronized (gyroscopeTurntableLock) {
            gyroscopeActivityResumed = false;
            if (gyroscopeTurntableManager != null) {
                gyroscopeTurntableManager.destroy();
                gyroscopeTurntableManager = null;
            }
        }
        nativeGyroscopeActivityDestroyed();
        DocumentHandoffOperation operation;
        synchronized (documentHandoffLock) {
            documentHandoffDestroyed = true;
            operation = documentHandoffOperation;
            if (operation != null) {
                DOCUMENT_HANDOFF_TOKENS.cancel(operation.operationToken);
            }
            cancelDocumentHandoffLocked(operation);
        }
        interruptDocumentHandoffIo(operation);
        dismissDocumentHandoffPicker(operation);
        stopMidiInput();
        synchronized (nativeMusicLock) {
            releaseNativeMusicPlayerLocked();
        }
        super.onDestroy();
    }

    @Override
    public void setOrientationBis(int width, int height, boolean resizable, String hint) {
        // Orientation belongs to the app setting and gameplay lifetime, not
        // SDL's initial window dimensions or surface recreation.
    }

    private boolean gameplayOrientationLocked;

    private int captureScreenOrientation() {
        int rotation = getWindowManager().getDefaultDisplay().getRotation();
        boolean portrait = getResources().getConfiguration().orientation
                == Configuration.ORIENTATION_PORTRAIT;
        boolean quarterTurn = rotation == Surface.ROTATION_90
                || rotation == Surface.ROTATION_270;
        boolean naturalPortrait = portrait != quarterTurn;
        boolean reversed = naturalPortrait
                ? rotation == Surface.ROTATION_180 || rotation == Surface.ROTATION_270
                : rotation == Surface.ROTATION_90 || rotation == Surface.ROTATION_180;
        return portrait
                ? (reversed ? ActivityInfo.SCREEN_ORIENTATION_REVERSE_PORTRAIT
                            : ActivityInfo.SCREEN_ORIENTATION_PORTRAIT)
                : (reversed ? ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE
                            : ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
    }

    public void setScreenOrientation(int mode, boolean lockCurrent) {
        CountDownLatch applied = new CountDownLatch(1);
        runOnUiThread(() -> {
            try {
                if (lockCurrent) {
                    if (!gameplayOrientationLocked) {
                        // LOCKED follows the display's last rotation when the
                        // launcher rotated it during Home/app switching.
                        setRequestedOrientation(captureScreenOrientation());
                    }
                } else {
                    setRequestedOrientation(mode == 1
                            ? ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE
                            : mode == 2 ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                                        : ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
                }
                gameplayOrientationLocked = lockCurrent;
            } finally {
                applied.countDown();
            }
        });
        // Gameplay must not start until the interface's current orientation
        // has been captured. SDL's native thread is separate from the UI thread.
        try {
            applied.await();
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
        }
    }

    @Override
    public void loadLibraries() {
        super.loadLibraries();
        RetiredBmsDownloads.cancel(this);
        BmsDownloads.initialize(this);
        if (!AndroidTextRasterizer.initializeNative()) {
            throw new IllegalStateException("Could not initialize Android text rendering");
        }
        // SDL invokes this before starting its native application thread. Use
        // application context because c-ares retains the manager process-wide.
        ConnectivityManager connectivityManager = (ConnectivityManager)
                getApplicationContext().getSystemService(Context.CONNECTIVITY_SERVICE);
        int status = nativeInitializeDns(connectivityManager);
        if (status != 0) {
            throw new IllegalStateException("Could not initialize Android DNS (" + status + ")");
        }
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {
                "SDL3",
                "SDL3_ttf",
                "main"
        };
    }

    private static native int nativeInitializeDns(ConnectivityManager connectivityManager);
    private static native void nativeDownloadUrlToFileResponse(long progressToken, int statusCode);
    private static native void nativeDownloadUrlToFileProgress(long progressToken,
                                                               long downloadedBytes,
                                                               long totalBytes);
    private static native boolean nativeDownloadUrlToFileCancelled(long progressToken);
    private static native boolean nativeChartFolderPickerCancelled(String cancellationToken);
    private static native boolean nativeChartScanCancelled();
    private static native boolean nativeVisitChartFile(String relativePath, boolean hasDocument);
    private static native boolean nativeDownloadUrlTextCheckpoint(long checkpointToken);
    private static native boolean nativeDownloadUrlTextPauseRequested(long checkpointToken);
    private static native long nativeRefreshDocumentsLibrary();
    private static native int nativeDocumentsRefreshStatus(long task);
    private static native int nativeBeginChartImport(String token, boolean isTree, boolean moveSource);
    private static native int nativeChartImportCopyState(String token);
    private static native void nativeChartImportProgress(String token, int files, int totalFiles,
            long bytes, long totalBytes, String name, int phase);
    private static native boolean nativeFinishChartImport(
            String token, boolean isTree, String path, String error, String retainedError,
            String archiveUri, boolean newGrant);
    private static native String nativeInspectArchiveImport(String token, String path, String uri);
    private static native void nativeDiscardArchiveImport(String path, String newlyGrantedUri);
    private static native String nativeArchiveImportText(String key);
    private static native void nativeDocumentPickerReturned(String token);
    private static native void nativeSkinDirectoryImportProgress(String token, long bytes, long files);
    private static native boolean nativePrepareDocumentExport(int descriptor);
    private static native boolean nativeCommitDocumentHandoff(String operationToken);
    static native void nativeMusicControlEvent(String eventName);
    private static native void nativeGyroscopeActivityPaused();
    private static native void nativeGyroscopeActivityResumed();
    private static native void nativeGyroscopeActivityDestroyed();

    public String startMidiInput() {
        synchronized (midiInputLock) {
            if (midiInputManager == null) {
                midiInputManager = new AsoBMaShowMidiManager(this);
            }
            return midiInputManager.start();
        }
    }

    public void stopMidiInput() {
        synchronized (midiInputLock) {
            if (midiInputManager != null) {
                midiInputManager.stop();
                midiInputManager = null;
            }
        }
    }

    public boolean isGyroscopeTurntableSupported() {
        synchronized (gyroscopeTurntableLock) {
            return gyroscopeTurntableManagerLocked().isSupported();
        }
    }

    public void startGyroscopeTurntableSensors() {
        synchronized (gyroscopeTurntableLock) {
            gyroscopeTurntableManagerLocked().setNativeStarted(true);
        }
    }

    public void stopGyroscopeTurntableSensors() {
        synchronized (gyroscopeTurntableLock) {
            if (gyroscopeTurntableManager != null) {
                gyroscopeTurntableManager.setNativeStarted(false);
            }
        }
    }

    private AsoBMaShowGyroscopeTurntableManager gyroscopeTurntableManagerLocked() {
        if (gyroscopeTurntableManager == null) {
            gyroscopeTurntableManager =
                    new AsoBMaShowGyroscopeTurntableManager(this);
            if (gyroscopeActivityResumed) {
                gyroscopeTurntableManager.setActivityResumed(true);
            }
        }
        return gyroscopeTurntableManager;
    }

    public String getPreferredLanguageTags() {
        return getResources().getConfiguration().getLocales().toLanguageTags();
    }

    public String findReplayVideoEncoder(int width, int height, int fps, int bitrate) {
        return AndroidReplayCodec.findEncoder(width, height, fps, bitrate);
    }

    public String findStorageVideoEncoder(String mime, int width, int height, int fps, int bitrate) {
        return AndroidStorageCodec.findEncoder(mime, width, height, fps, bitrate);
    }

    public String getStorageVideoEncoderPixelFormat(String codecName, String mime) {
        return AndroidStorageCodec.getPixelFormat(codecName, mime);
    }

    public String getInternalFilesDirPath() {
        return getFilesDir().getAbsolutePath();
    }

    public String hasManageExternalStorageBuildVariant() {
        return BuildConfig.ASOBMSHOW_MANAGE_EXTERNAL_STORAGE ? "1" : "0";
    }

    public String ensureManageExternalStorageAccess(String cancellationToken) {
        if (folderPickerRequests.cancelled(
                () -> nativeChartFolderPickerCancelled(cancellationToken))) {
            return CANCELLED_RESULT;
        }
        if (!BuildConfig.ASOBMSHOW_MANAGE_EXTERNAL_STORAGE
                || Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            return "0";
        }
        if (hasManageExternalStorageAccess()) {
            return "1";
        }
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "All-files permission cannot block the UI thread.";
        }

        NativeFolderPickerRequests.Request request = folderPickerRequests.begin(
                true, () -> nativeChartFolderPickerCancelled(cancellationToken));
        if (request == null) return CANCELLED_RESULT;

        runOnUiThread(() -> folderPickerRequests.dispatch(request, () -> {
            Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
            intent.setData(Uri.parse("package:" + getPackageName()));
            try {
                startActivityForResult(intent, request.code);
            } catch (Exception e) {
                try {
                    startActivityForResult(
                            new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION),
                            request.code);
                } catch (Exception ignored) {
                    folderPickerRequests.complete(request.code, "0");
                }
            }
        }));
        return folderPickerRequests.await(request);
    }

    public String pickChartFolder(String cancellationToken) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Folder picker cannot block the UI thread.";
        }

        NativeFolderPickerRequests.Request request = folderPickerRequests.begin(
                false, () -> nativeChartFolderPickerCancelled(cancellationToken));
        if (request == null) return CANCELLED_RESULT;

        runOnUiThread(() -> folderPickerRequests.dispatch(request, () -> {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
            try {
                startActivityForResult(intent, request.code);
            } catch (Exception e) {
                folderPickerRequests.complete(request.code, ERROR_PREFIX + e.getMessage());
            }
        }));
        String result = folderPickerRequests.await(request);
        if (result.equals(CANCELLED_RESULT) || result.startsWith(ERROR_PREFIX)) return result;
        Uri treeUri = Uri.parse(result);
        String directPath = directPathForTree(treeUri);
        if (directPath.isEmpty()) {
            int requiredFlags = Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION
                    | Intent.FLAG_GRANT_READ_URI_PERMISSION;
            boolean durable = false;
            try {
                durable = hasPersistedReadPermission(treeUri);
                if (!durable && (request.grantFlags & requiredFlags) == requiredFlags) {
                    if (folderPickerRequests.cancelled(request.cancelled)) return CANCELLED_RESULT;
                    getContentResolver().takePersistableUriPermission(
                            treeUri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    durable = hasPersistedReadPermission(treeUri);
                }
            } catch (RuntimeException ignored) {
                // Never persist a registration or a sound-set path on a temporary grant.
            }
            if (!durable) {
                if (folderPickerRequests.cancelled(request.cancelled)) return CANCELLED_RESULT;
                showFolderPermissionNotice();
                return ERROR_PREFIX + "This provider did not grant persistent folder access.";
            }
        }
        String displayName = displayNameForTree(treeUri).replace('\n', '_');
        return result + "\n" + displayName + "\n" + directPath;
    }

    private void showFolderPermissionNotice() {
        runOnUiThread(() -> android.widget.Toast.makeText(this, R.string.folder_permission_required,
                android.widget.Toast.LENGTH_LONG).show());
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (!nativeReady) {
            super.onActivityResult(requestCode, resultCode, data);
            return;
        }
        synchronized (documentHandoffLock) {
            if (DOCUMENT_HANDOFF_REQUEST_CODES.wasIssued(requestCode)) {
                DocumentHandoffOperation operation = documentHandoffOperation;
                if (operation != null && operation.requestCode == requestCode) {
                    if (resultCode == Activity.RESULT_OK && data != null &&
                            data.getData() != null) {
                        completeDocumentSelectionLocked(operation, data.getData(), "");
                    } else {
                        completeDocumentSelectionLocked(
                                operation, null, CANCELLED_RESULT);
                    }
                }
                // Request codes are unique for this Activity lifetime. A callback for a
                // completed operation must never be forwarded into, or complete, a later one.
                return;
            }
        }
        if (folderPickerRequests.handles(requestCode)) {
            if (!folderPickerRequests.pending(requestCode)) return;
            if (folderPickerRequests.permission(requestCode)) {
                folderPickerRequests.complete(requestCode,
                        hasManageExternalStorageAccess() ? "1" : "0");
                return;
            }
            if (resultCode == Activity.RESULT_OK && data != null && data.getData() != null) {
                Uri treeUri = data.getData();
                // The native picker reads the URI and label as two lines. Only
                // the final, permission-checked direct path can span lines.
                if (!DocumentsContract.isTreeUri(treeUri) || treeUri.toString().indexOf('\n') >= 0
                        || treeUri.toString().indexOf('\0') >= 0) {
                    folderPickerRequests.complete(requestCode, ERROR_PREFIX + "Invalid folder URI.");
                    return;
                }
                folderPickerRequests.complete(requestCode, treeUri.toString(), data.getFlags());
            } else {
                folderPickerRequests.complete(requestCode, CANCELLED_RESULT);
            }
            return;
        }
        if (requestCode == REQUEST_OPEN_ARCHIVE ||
                requestCode == REQUEST_OPEN_IMPORT_FOLDER) {
            if (resultCode == Activity.RESULT_OK && data != null && data.getData() != null) {
                Uri importUri = data.getData();
                boolean isTree = DocumentsContract.isTreeUri(importUri);
                boolean wantsTree = requestCode == REQUEST_OPEN_IMPORT_FOLDER;
                if (isTree != wantsTree) {
                    archivePickerUri.set(null);
                    archivePickerName.set("");
                    archivePickerTree.set(false);
                    archivePickerError.set(wantsTree
                            ? "Selected item is not a folder."
                            : "Selected item is not an archive file.");
                    finishArchivePicker();
                    return;
                }
                String displayName = isTree ? displayNameForTree(importUri)
                        : displayNameForUri(importUri);
                if (!isTree && !isSupportedArchiveUri(importUri, displayName)) {
                    archivePickerUri.set(null);
                    archivePickerName.set("");
                    archivePickerTree.set(false);
                    archivePickerError.set("Selected file is not a supported archive.");
                    finishArchivePicker();
                    return;
                }
                // Retain the grant only if the user chooses to use the archive directly.
                archivePickerGrantFlags.set(data.getFlags());
                archivePickerUri.set(importUri);
                archivePickerName.set(displayName);
                archivePickerTree.set(isTree);
                archivePickerError.set("");
            } else {
                archivePickerUri.set(null);
                archivePickerName.set("");
                archivePickerTree.set(false);
                archivePickerError.set("");
            }
            finishArchivePicker();
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    public String visitChartFiles(String treeUriText) {
        return visitChartTree(treeUriText, AsoBMaShowActivity::nativeVisitChartFile,
                AsoBMaShowActivity::nativeChartScanCancelled);
    }

    public String existsTreeFile(String treeUriText, String relativePath) {
        try {
            Uri treeUri = Uri.parse(treeUriText);
            String documentId = resolveDocumentId(treeUri, relativePath);
            return documentId == null ? "0" : "1";
        } catch (Exception e) {
            return ERROR_PREFIX + e.getMessage();
        }
    }

    public String clearTransientTreeFileCache() {
        synchronized (resourceDirectoryCache) {
            transientDocumentIdCache.clear();
            resourceDirectoryCache.clear();
        }
        return "OK";
    }

    public String listTreeTextFiles(String treeUriText, String relativeDir) {
        synchronized (resourceDirectoryCache) {
            try {
                Uri treeUri = Uri.parse(treeUriText);
                String directory = normalizeRelativePath(relativeDir);
                String parentId = resolveDocumentId(treeUri, directory);
                if (parentId == null) return ERROR_PREFIX + "Directory is unavailable.";
                Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentId);
                String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE};
                org.json.JSONArray names = new org.json.JSONArray();
                try (Cursor cursor = getContentResolver().query(children, columns, null, null, null)) {
                    requireChartFilesCursor(cursor);
                    while (cursor.moveToNext()) {
                        String name = cursor.getString(1);
                        if (Document.MIME_TYPE_DIR.equals(cursor.getString(2)) || name == null
                                || !name.toLowerCase(Locale.ROOT).endsWith(".txt")) continue;
                        if (name.indexOf('/') >= 0 || name.indexOf('\\') >= 0) continue;
                        String relative = directory.isEmpty() ? name : directory + "/" + name;
                        transientDocumentIdCache.put(cacheKey(treeUri, relative), cursor.getString(0));
                        names.put(name);
                        // One overflow item lets the reader report its explicit file limit.
                        if (names.length() > 1024) break;
                    }
                }
                return names.toString();
            } catch (Exception e) {
                return ERROR_PREFIX + e.getMessage();
            }
        }
    }

    public String cacheTreeDirectory(String treeUriText, String relativeDir) {
        synchronized (resourceDirectoryCache) {
            try {
                Uri treeUri = Uri.parse(treeUriText);
                String normalizedDir = normalizeRelativePath(relativeDir);
                String parentDocumentId = resolveDocumentId(treeUri, normalizedDir);
                if (parentDocumentId == null) {
                    return ERROR_PREFIX + "Directory not found: " + normalizedDir;
                }
                return Integer.toString(cacheDirectChildren(treeUri, parentDocumentId,
                        normalizedDir, transientDocumentIdCache));
            } catch (Exception e) {
                return ERROR_PREFIX + e.getMessage();
            }
        }
    }

    public int openTreeFileDescriptor(String treeUriText, String relativePath) {
        try {
            Uri treeUri = Uri.parse(treeUriText);
            String documentId = resolveDocumentId(treeUri, relativePath);
            if (documentId == null) {
                return -1;
            }
            Uri documentUri = DocumentsContract.buildDocumentUriUsingTree(treeUri, documentId);
            ParcelFileDescriptor fd =
                    getContentResolver().openFileDescriptor(documentUri, "r");
            return fd == null ? -1 : fd.detachFd();
        } catch (Exception e) {
            return -1;
        }
    }

    public String pickArchiveForImport() {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Archive picker cannot block the UI thread.";
        }

        CountDownLatch latch;
        synchronized (archivePickerLock) {
            if (pendingArchiveImportsDestroyed) {
                return ERROR_PREFIX + "Chart import cancelled.";
            }
            if (archivePickerLatch != null) {
                return ERROR_PREFIX + "Archive picker is already open.";
            }
            archivePickerUri.set(null);
            archivePickerName.set("");
            archivePickerTree.set(false);
            archivePickerError.set("");
            latch = new CountDownLatch(1);
            archivePickerLatch = latch;
        }

        runOnUiThread(() -> {
            if (pendingArchiveImportsDestroyed) {
                finishArchivePicker();
                return;
            }
            Intent archiveIntent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            archiveIntent.addCategory(Intent.CATEGORY_OPENABLE);
            archiveIntent.setType("*/*");
            archiveIntent.putExtra(Intent.EXTRA_MIME_TYPES, archiveMimeTypes());
            archiveIntent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);

            try {
                startActivityForResult(archiveIntent, REQUEST_OPEN_ARCHIVE);
            } catch (Exception e) {
                archivePickerUri.set(null);
                archivePickerName.set("");
                archivePickerTree.set(false);
                archivePickerError.set("Could not open archive picker.");
                finishArchivePicker();
            }
        });

        try {
            latch.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return ERROR_PREFIX + "Archive picker was interrupted.";
        }

        synchronized (archivePickerLock) {
            archivePickerLatch = null;
        }

        Uri uri = archivePickerUri.get();
        if (uri == null) {
            String pickerError = archivePickerError.get();
            if (!pickerError.isEmpty()) {
                return ERROR_PREFIX + pickerError;
            }
            return ERROR_PREFIX + "Archive selection was cancelled.";
        }
        return startPendingImportCopy(uri, archivePickerName.get(), archivePickerTree.get(), "",
                false, archivePickerGrantFlags.get());
    }

    public String pickFolderForImport(String operation) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Folder import picker cannot block the UI thread.";
        }

        CountDownLatch latch;
        synchronized (archivePickerLock) {
            if (pendingArchiveImportsDestroyed) {
                return ERROR_PREFIX + "Chart import cancelled.";
            }
            if (archivePickerLatch != null) {
                return ERROR_PREFIX + "Import picker is already open.";
            }
            archivePickerUri.set(null);
            archivePickerName.set("");
            archivePickerTree.set(false);
            archivePickerError.set("");
            latch = new CountDownLatch(1);
            archivePickerLatch = latch;
        }

        runOnUiThread(() -> {
            if (pendingArchiveImportsDestroyed) {
                finishArchivePicker();
                return;
            }
            Intent folderIntent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
            folderIntent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
            if ("move".equals(operation)) folderIntent.addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            try {
                startActivityForResult(folderIntent, REQUEST_OPEN_IMPORT_FOLDER);
            } catch (Exception e) {
                archivePickerUri.set(null);
                archivePickerName.set("");
                archivePickerTree.set(false);
                archivePickerError.set("Could not open folder picker.");
                finishArchivePicker();
            }
        });

        try {
            latch.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return ERROR_PREFIX + "Folder import picker was interrupted.";
        }

        synchronized (archivePickerLock) {
            archivePickerLatch = null;
        }

        Uri uri = archivePickerUri.get();
        if (uri == null) {
            String pickerError = archivePickerError.get();
            if (!pickerError.isEmpty()) {
                return ERROR_PREFIX + pickerError;
            }
            return ERROR_PREFIX + "Folder selection was cancelled.";
        }
        return startPendingImportCopy(uri, archivePickerName.get(), true, "", "move".equals(operation));
    }

    public AutoCloseable reserveStorageSubtrees(String[] paths) throws IOException {
        return DocumentsMutationGuard.reserveExistingSubtrees(paths);
    }

    public Object getDocumentsMutationLock() {
        return AsoBMaShowDocumentsProvider.DOCUMENT_MUTATION_LOCK;
    }

    public String importDirectory(String operationToken, String limitsText) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Folder import cannot block the UI thread.";
        }
        SkinDirectoryImport.Limits limits;
        try {
            String[] values = limitsText.split(",");
            if (operationToken == null || operationToken.isEmpty() || values.length != 5)
                throw new IOException("Invalid folder import request.");
            limits = new SkinDirectoryImport.Limits(Long.parseLong(values[0]), Long.parseLong(values[1]),
                    Long.parseLong(values[2]), Long.parseLong(values[3]), Long.parseLong(values[4]));
            if (limits.bytes <= 0 || limits.entries <= 0 || limits.depth <= 0 ||
                    limits.pathBytes <= 0 || limits.fileBytes <= 0) throw new IOException("Invalid folder import limits.");
        } catch (Exception e) {
            return ERROR_PREFIX + "Invalid folder import limits.";
        }
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        DocumentSelection selection = awaitDocumentSelection(DocumentHandoffKind.IMPORT, operationToken, intent);
        if (!selection.result.isEmpty()) {
            return finishDocumentHandoffOperation(selection.operation) ? selection.result : CANCELLED_RESULT;
        }
        nativeSkinDirectoryImportProgress(operationToken, 0, 0);
        Path issued = null;
        CancellationSignal cancellation = new CancellationSignal();
        AtomicReference<ParcelFileDescriptor> descriptor = new AtomicReference<>();
        try {
            if (selection.uri == null || !ContentResolver.SCHEME_CONTENT.equals(selection.uri.getScheme()) ||
                    !DocumentsContract.isTreeUri(selection.uri)) throw new IOException("Select a DocumentsProvider folder.");
            if (!registerDocumentHandoffIo(selection.operation, cancellation, null))
                throw new DocumentHandoffCancelledException();
            issued = Files.createDirectory(createPrivateDocumentHandoffBase().toPath().resolve(UUID.randomUUID().toString()));
            Path output = issued.resolve("imported-directory");
            SafSkinDirectorySource source = new SafSkinDirectorySource(getContentResolver(), selection.uri, cancellation,
                    new SafSkinDirectorySource.IoControl() {
                        @Override public void checkpoint() throws IOException {
                            throwIfDocumentHandoffCancelled(selection.operation);
                        }
                        @Override public void descriptor(ParcelFileDescriptor value) throws IOException {
                            descriptor.set(value);
                            if (!registerDocumentHandoffIo(selection.operation, cancellation, value))
                                throw new DocumentHandoffCancelledException();
                        }
                    });
            long[] nextProgressAt = {0};
            long[] lastProgress = {0, 0};
            String name = SkinDirectoryImport.copy(source, output, limits, (bytes, files) -> {
                long now = System.nanoTime();
                lastProgress[0] = bytes;
                lastProgress[1] = files;
                if (now >= nextProgressAt[0]) {
                    nativeSkinDirectoryImportProgress(operationToken, bytes, files);
                    nextProgressAt[0] = now + 100_000_000L;

                }
            });
            nativeSkinDirectoryImportProgress(operationToken, lastProgress[0], lastProgress[1]);
            if (!finishDocumentHandoffOperation(selection.operation)) throw new DocumentHandoffCancelledException();
            // Names reject control characters; the newline separates path from suggested package name.
            String result = output.toString() + "\n" + name;
            issued = null;
            return result;
        } catch (Exception e) {
            if (!finishDocumentHandoffOperation(selection.operation) ||
                    e instanceof DocumentHandoffCancelledException || cancellation.isCanceled()) return CANCELLED_RESULT;
            return ERROR_PREFIX + messageForException(e, "Could not copy the selected folder.");
        } finally {
            clearDocumentHandoffIo(selection.operation, cancellation, descriptor.get());
            if (descriptor.get() != null) {
                try { descriptor.get().close(); } catch (IOException ignored) { }
            }
            if (issued != null) {
                try { SkinDirectoryImport.removeTree(issued); }
                catch (IOException e) { Log.w("AsoBMaShow", "Could not remove cancelled skin folder import", e); }
            }
        }
    }

    public String importDocument(String operationToken, String mimeType,
                                 long maxBytes) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Document import cannot block the UI thread.";
        }
        if (operationToken == null || operationToken.isEmpty() ||
                !isValidMimeType(mimeType) || maxBytes <= 0) {
            return ERROR_PREFIX + "Invalid document import request.";
        }

        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType(DocumentHandoffMimePolicy.importIntentType(mimeType));
        String[] extraMimeTypes =
                DocumentHandoffMimePolicy.importExtraMimeTypes(mimeType);
        if (extraMimeTypes != null) {
            intent.putExtra(Intent.EXTRA_MIME_TYPES, extraMimeTypes);
        }
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        DocumentSelection selection = awaitDocumentSelection(
                DocumentHandoffKind.IMPORT, operationToken, intent);
        if (!selection.result.isEmpty()) {
            return finishDocumentHandoffOperation(selection.operation)
                    ? selection.result
                    : CANCELLED_RESULT;
        }
        if (selection.uri == null) {
            if (!finishDocumentHandoffOperation(selection.operation)) {
                return CANCELLED_RESULT;
            }
            return ERROR_PREFIX + "Document import returned no content URI.";
        }
        if (!ContentResolver.SCHEME_CONTENT.equals(selection.uri.getScheme()) ||
                !DocumentsContract.isDocumentUri(this, selection.uri)) {
            finishDocumentHandoffOperation(selection.operation);
            return ERROR_PREFIX +
                    "Import source is not a DocumentsProvider document.";
        }
        String importedPath;
        try {
            importedPath = copyDocumentUriToPrivateTemp(
                    selection.uri, maxBytes, selection.operation);
        } catch (DocumentHandoffCancelledException e) {
            finishDocumentHandoffOperation(selection.operation);
            return CANCELLED_RESULT;
        } catch (Exception e) {
            if (!finishDocumentHandoffOperation(selection.operation)) {
                return CANCELLED_RESULT;
            }
            return ERROR_PREFIX + messageForException(
                    e, "Could not copy the selected document.");
        }
        if (!finishDocumentHandoffOperation(selection.operation)) {
            deleteRecursively(new File(importedPath).getParentFile());
            return CANCELLED_RESULT;
        }
        return importedPath + "\n" + selection.operation.originalSourceName;
    }

    public String exportDocument(String operationToken, String localPath,
                                 String mimeType, String suggestedName,
                                 long maxBytes) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Document export cannot block the UI thread.";
        }
        if (operationToken == null || operationToken.isEmpty() ||
                !isValidMimeType(mimeType) ||
                !isValidSuggestedFileName(suggestedName) || maxBytes <= 0) {
            return ERROR_PREFIX + "Invalid document export request.";
        }
        File source = new File(localPath);
        long sourceSize = source.length();
        if (!source.isAbsolute() || !source.isFile() || sourceSize > maxBytes) {
            return ERROR_PREFIX + "Export source is unavailable or exceeds the maximum size.";
        }

        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType(mimeType);
        intent.putExtra(Intent.EXTRA_TITLE, suggestedName);
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        DocumentSelection selection = awaitDocumentSelection(
                DocumentHandoffKind.EXPORT, operationToken, intent);
        if (!selection.result.isEmpty()) {
            return finishDocumentHandoffOperation(selection.operation)
                    ? selection.result
                    : CANCELLED_RESULT;
        }
        if (selection.uri == null) {
            if (!finishDocumentHandoffOperation(selection.operation)) {
                return CANCELLED_RESULT;
            }
            return ERROR_PREFIX + "Document export returned no content URI.";
        }
        if (!ContentResolver.SCHEME_CONTENT.equals(selection.uri.getScheme()) ||
                !DocumentsContract.isDocumentUri(this, selection.uri)) {
            finishDocumentHandoffOperation(selection.operation);
            return ERROR_PREFIX +
                    "Export destination is not a DocumentsProvider document.";
        }
        final String destinationKey;
        try {
            destinationKey = DocumentHandoffUriKeyPolicy.key(
                    selection.uri.getAuthority(),
                    DocumentsContract.getDocumentId(selection.uri));
        } catch (Exception e) {
            finishDocumentHandoffOperation(selection.operation);
            return ERROR_PREFIX + "Export destination identity is invalid.";
        }

        CancellationSignal cancellation = new CancellationSignal();
        ParcelFileDescriptor descriptor = null;
        DocumentHandoffRollbackCoordinator.Lease uriWriteLease = null;
        String operationResult = SUCCESS_RESULT;
        try {
            if (!registerDocumentHandoffIo(
                    selection.operation, cancellation, null)) {
                throw new DocumentHandoffCancelledException();
            }
            uriWriteLease = DOCUMENT_HANDOFF_ROLLBACKS.acquire(
                    destinationKey,
                    () -> selection.operation.cancelled);
            if (uriWriteLease == null) {
                throw new DocumentHandoffCancelledException();
            }
            throwIfDocumentHandoffCancelled(selection.operation);
            long existingSize = queryDocumentSize(selection.uri, cancellation, null);
            throwIfDocumentHandoffCancelled(selection.operation);
            DocumentHandoffExportPolicy.Decision destinationDecision = DocumentHandoffExportPolicy.decide(existingSize);
            if (destinationDecision ==
                    DocumentHandoffExportPolicy.Decision.REFUSE_UNKNOWN) {
                throw new IOException(
                        "Export destination size could not be verified.");
            }
            if (destinationDecision ==
                    DocumentHandoffExportPolicy.Decision.REFUSE_NONEMPTY) {
                throw new IOException(
                        "Refusing to overwrite a non-empty export destination.");
            }
            descriptor = getContentResolver().openFileDescriptor(selection.uri, "rw", cancellation);
            try (ParcelFileDescriptor opened = descriptor) {
                throwIfDocumentHandoffCancelled(selection.operation);
                if (opened == null) throw new IOException("Could not open the export destination.");
                // Prepare the descriptor before publishing it to the cancellation thread.
                // Once published it may be closed and its integer reused at any time.
                if (!nativePrepareDocumentExport(opened.getFd())) {
                    throw new IOException("Cannot safely write this destination. Choose a new file in local storage.");
                }
                if (!registerDocumentHandoffIo(selection.operation, cancellation, opened)) {
                    throw new DocumentHandoffCancelledException();
                }
                try (InputStream input = new FileInputStream(source);
                     FileOutputStream output = new FileOutputStream(opened.getFileDescriptor())) {
                    if (output.getChannel().size() != 0) throw new IOException("Export destination changed.");
                    long copied = copyStreamBounded(input, output, maxBytes, selection.operation);
                    output.flush();
                    if (!DocumentHandoffExportPolicy.complete(copied, sourceSize, output.getChannel().size())) {
                        throw new IOException("Export source or destination changed during the transfer.");
                    }
                    if (opened.canDetectErrors()) opened.checkError();
                    throwIfDocumentHandoffCancelled(selection.operation);
                }
            }
            throwIfDocumentHandoffCancelled(selection.operation);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            operationResult = CANCELLED_RESULT;
        } catch (DocumentHandoffCancelledException e) {
            operationResult = CANCELLED_RESULT;
        } catch (Exception e) {
            operationResult = ERROR_PREFIX + messageForException(e, "Could not write the exported document.");
        } finally {
            clearDocumentHandoffIo(selection.operation, cancellation, descriptor);
            // Never reopen the URI to truncate a failed export. It may now belong
            // to another writer, even if our original descriptor was empty.
            DOCUMENT_HANDOFF_ROLLBACKS.finish(uriWriteLease);
        }

        if (SUCCESS_RESULT.equals(operationResult)) {
            if (!selection.operation.cancelled && nativeCommitDocumentHandoff(operationToken) &&
                    commitDocumentHandoffOperation(selection.operation)) {
                return SUCCESS_RESULT;
            }
            operationResult = CANCELLED_RESULT;
        }
        if (!finishDocumentHandoffOperation(selection.operation)) {
            return CANCELLED_RESULT;
        }
        return operationResult;
    }

    public String registerDocumentHandoff(String operationToken) {
        synchronized (documentHandoffLock) {
            if (documentHandoffDestroyed) {
                return CANCELLED_RESULT;
            }
            return DOCUMENT_HANDOFF_TOKENS.register(operationToken)
                    ? SUCCESS_RESULT
                    : ERROR_PREFIX + "Document handoff token is invalid or duplicated.";
        }
    }

    public String retireDocumentHandoff(String operationToken) {
        synchronized (documentHandoffLock) {
            DOCUMENT_HANDOFF_TOKENS.retire(operationToken);
        }
        return SUCCESS_RESULT;
    }

    public String cancelDocumentHandoff(String operationToken) {
        if (operationToken == null || operationToken.isEmpty()) {
            return ERROR_PREFIX + "Document handoff token is invalid.";
        }
        DocumentHandoffOperation operation;
        synchronized (documentHandoffLock) {
            operation = documentHandoffOperation;
            if (!DOCUMENT_HANDOFF_TOKENS.cancel(operationToken) ||
                    operation == null ||
                    !operation.operationToken.equals(operationToken)) {
                operation = null;
            } else {
                cancelDocumentHandoffLocked(operation);
            }
        }
        interruptDocumentHandoffIo(operation);
        dismissDocumentHandoffPicker(operation);
        return SUCCESS_RESULT;
    }

    public String validateDocumentHandoffImport(String localPath) {
        try {
            validatedDocumentHandoffImport(localPath, false, false);
            return SUCCESS_RESULT;
        } catch (Exception e) {
            return ERROR_PREFIX + messageForException(
                    e, "Temporary document ownership could not be verified.");
        }
    }

    public String cleanupDocumentHandoffImport(String localPath) {
        try {
            File owned = validatedDocumentHandoffImport(localPath, true, true);
            Files.deleteIfExists(owned.toPath());

            File base = new File(getCacheDir(), "document-handoff")
                    .getCanonicalFile();
            File parent = owned.getParentFile();
            if (parent != null && parent.getCanonicalFile().getParentFile() != null &&
                    parent.getCanonicalFile().getParentFile().equals(base)) {
                try {
                    Files.deleteIfExists(parent.toPath());
                } catch (IOException ignored) {
                    // The owned file is gone; a non-empty staging directory is harmless.
                }
            }
            return SUCCESS_RESULT;
        } catch (Exception e) {
            return ERROR_PREFIX + messageForException(
                    e, "Temporary document cleanup failed.");
        }
    }

    public String validateDirectoryHandoffImport(String localPath) {
        try {
            validatedDocumentHandoffImport(localPath, false, false, true);
            return SUCCESS_RESULT;
        } catch (Exception e) {
            return ERROR_PREFIX + messageForException(e, "Temporary folder ownership could not be verified.");
        }
    }

    public String cleanupDirectoryHandoffImport(String localPath) {
        try {
            File owned = validatedDocumentHandoffImport(localPath, true, true, true);
            SkinDirectoryImport.removeTree(owned.toPath());
            try { Files.deleteIfExists(owned.toPath().getParent()); } catch (IOException ignored) { }
            return SUCCESS_RESULT;
        } catch (Exception e) {
            return ERROR_PREFIX + messageForException(e, "Temporary folder cleanup failed.");
        }
    }

    public String openDocumentsFolder() {
        try {
            AsoBMaShowDocumentsProvider.initializeDocuments(this);
            File bms = documentsBmsDirectory();
            if (!bms.isDirectory() && !bms.mkdirs()) {
                throw new IOException("Could not create BMS folder.");
            }
            Intent rootIntent = new Intent(Intent.ACTION_VIEW).setDataAndType(
                    DocumentsContract.buildRootUri(AsoBMaShowDocumentsProvider.AUTHORITY,
                            DocumentsPathPolicy.ROOT_ID), DocumentsContract.Root.MIME_TYPE_ITEM);
            android.content.pm.PackageManager manager = getPackageManager();
            int flags = android.content.pm.PackageManager.MATCH_DEFAULT_ONLY
                    | android.content.pm.PackageManager.MATCH_SYSTEM_ONLY;
            List<android.content.pm.ResolveInfo> browsers = manager.queryIntentActivities(rootIntent, flags);
            if (browsers.isEmpty()) throw new IOException("System Files browser is unavailable.");
            android.content.pm.ResolveInfo chosen = browsers.get(0);
            android.content.pm.ResolveInfo preferred = manager.resolveActivity(rootIntent, flags);
            if (preferred != null) {
                for (android.content.pm.ResolveInfo browser : browsers) {
                    if (browser.activityInfo.packageName.equals(preferred.activityInfo.packageName)
                            && browser.activityInfo.name.equals(preferred.activityInfo.name)) chosen = browser;
                }
            }
            // Use the root entry point that this system browser advertises. Some
            // DocumentsUI versions crash when explicitly opened on a document URI.
            Intent intent = rootIntent.setComponent(new android.content.ComponentName(
                    chosen.activityInfo.packageName, chosen.activityInfo.name));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(intent);
            return SUCCESS_RESULT;
        } catch (Exception error) {
            return ERROR_PREFIX + messageForException(error, "Could not open the Files app.");
        }
    }

    public String openExternalUrl(String url) {
        try {
            Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(intent);
            return "OK";
        } catch (Exception e) {
            return ERROR_PREFIX + e.getMessage();
        }
    }

    public String downloadUrlText(String urlText, long checkpointToken) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Network download cannot block the UI thread.";
        }

        while (true) {
            AtomicReference<HttpURLConnection> activeConnection = new AtomicReference<>();
            AtomicBoolean monitorFinished = new AtomicBoolean(false);
            AtomicBoolean pauseObserved = new AtomicBoolean(false);
            Thread pauseMonitor = null;
            if (checkpointToken != 0) {
                pauseMonitor = new Thread(() -> {
                    while (!monitorFinished.get()) {
                        if (pauseObserved.get() ||
                                nativeDownloadUrlTextPauseRequested(checkpointToken)) {
                            pauseObserved.set(true);
                            HttpURLConnection connection = activeConnection.get();
                            if (connection != null) {
                                connection.disconnect();
                                return;
                            }
                        }
                        try {
                            Thread.sleep(50);
                        } catch (InterruptedException ignored) {
                            return;
                        }
                    }
                }, "DifficultyTablePauseMonitor");
                pauseMonitor.setDaemon(true);
                pauseMonitor.start();
            }

            try {
                HttpURLConnection connection = openHttpConnection(
                        urlText, "GET", 8, activeConnection, pauseObserved);

                int statusCode = connection.getResponseCode();
                if (statusCode >= 400) {
                    return ERROR_PREFIX + "HTTP " + statusCode +
                            " while downloading " + urlText;
                }

                try (InputStream input = connection.getInputStream()) {
                    return readTextResponse(input, checkpointToken);
                }
            } catch (Exception e) {
                if (pauseObserved.get()) {
                    if (nativeDownloadUrlTextCheckpoint(checkpointToken)) {
                        continue;
                    }
                    return ERROR_PREFIX + "Download interrupted.";
                }
                String message = e.getMessage();
                return ERROR_PREFIX + (message == null || message.isEmpty()
                        ? e.getClass().getSimpleName()
                        : message);
            } finally {
                monitorFinished.set(true);
                HttpURLConnection connection = activeConnection.getAndSet(null);
                if (connection != null) {
                    connection.disconnect();
                }
                if (pauseMonitor != null) {
                    pauseMonitor.interrupt();
                    boolean interrupted = false;
                    while (pauseMonitor.isAlive()) {
                        try {
                            pauseMonitor.join();
                        } catch (InterruptedException ignored) {
                            interrupted = true;
                        }
                    }
                    if (interrupted) {
                        Thread.currentThread().interrupt();
                    }
                }
            }
        }
    }

    public String postUrlText(String urlText, long checkpointToken) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Network request cannot block the UI thread.";
        }

        AtomicReference<HttpURLConnection> activeConnection = new AtomicReference<>();
        AtomicBoolean monitorFinished = new AtomicBoolean(false);
        AtomicBoolean cancellationObserved = new AtomicBoolean(false);
        Thread cancellationMonitor = null;
        if (checkpointToken != 0) {
            cancellationMonitor = new Thread(() -> {
                while (!monitorFinished.get()) {
                    if (!nativeDownloadUrlTextCheckpoint(checkpointToken)) {
                        cancellationObserved.set(true);
                        HttpURLConnection connection = activeConnection.get();
                        if (connection != null) {
                            connection.disconnect();
                        }
                    }
                    try {
                        Thread.sleep(50);
                    } catch (InterruptedException ignored) {
                        return;
                    }
                }
            }, "MetadataPostCancellationMonitor");
            cancellationMonitor.setDaemon(true);
            cancellationMonitor.start();
        }

        try {
            if (checkpointToken != 0 &&
                    !nativeDownloadUrlTextCheckpoint(checkpointToken)) {
                return ERROR_PREFIX + "Lookup cancelled.";
            }
            HttpURLConnection connection = openHttpConnection(
                    urlText, "POST", 8, activeConnection, cancellationObserved);

            int statusCode = connection.getResponseCode();
            if (statusCode >= 400) {
                return ERROR_PREFIX + "HTTP " + statusCode + " while posting " + urlText;
            }

            try (InputStream input = connection.getInputStream()) {
                String response = readTextResponse(input, checkpointToken);
                if (checkpointToken != 0 &&
                        !nativeDownloadUrlTextCheckpoint(checkpointToken)) {
                    return ERROR_PREFIX + "Lookup cancelled.";
                }
                return response;
            }
        } catch (Exception e) {
            if (cancellationObserved.get() || (checkpointToken != 0 &&
                    !nativeDownloadUrlTextCheckpoint(checkpointToken))) {
                return ERROR_PREFIX + "Lookup cancelled.";
            }
            String message = e.getMessage();
            return ERROR_PREFIX + (message == null || message.isEmpty()
                    ? e.getClass().getSimpleName()
                    : message);
        } finally {
            monitorFinished.set(true);
            HttpURLConnection connection = activeConnection.getAndSet(null);
            if (connection != null) {
                connection.disconnect();
            }
            if (cancellationMonitor != null) {
                cancellationMonitor.interrupt();
                boolean interrupted = false;
                while (cancellationMonitor.isAlive()) {
                    try {
                        cancellationMonitor.join();
                    } catch (InterruptedException ignored) {
                        interrupted = true;
                    }
                }
                if (interrupted) {
                    Thread.currentThread().interrupt();
                }
            }
        }
    }

    public String downloadUrlToFile(String urlText, String pathText, long progressToken) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            return ERROR_PREFIX + "Network download cannot block the UI thread.";
        }

        File target = new File(pathText);
        File parent = target.getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
            return ERROR_PREFIX + "Could not create download directory.";
        }

        HttpURLConnection connection = null;
        try {
            connection = openHttpConnection(urlText, "GET", 8);

            int statusCode = connection.getResponseCode();
            nativeDownloadUrlToFileResponse(progressToken, statusCode);
            if (statusCode >= 400) {
                return ERROR_PREFIX + "HTTP " + statusCode + " while downloading " + urlText;
            }

            long contentLength = Math.max(0, connection.getContentLengthLong());
            nativeDownloadUrlToFileProgress(progressToken, 0, contentLength);

            try (InputStream input = connection.getInputStream();
                 FileOutputStream output = new FileOutputStream(target, false)) {
                copyBinaryResponse(input, output, progressToken, contentLength);
            } catch (Exception e) {
                target.delete();
                throw e;
            }
            return "OK";
        } catch (Exception e) {
            String message = e.getMessage();
            return ERROR_PREFIX + (message == null || message.isEmpty()
                    ? e.getClass().getSimpleName()
                    : message);
        } finally {
            if (connection != null) {
                connection.disconnect();
            }
        }
    }

    private boolean hasNativeMusicLocked() {
        return nativeMusicStream != null || nativeMusicPlayer != null;
    }

    private boolean isNativeMusicPlayingLocked() {
        return nativeMusicStream != null ? nativeMusicStream.isPlaying()
                : nativeMusicPlayer != null && nativeMusicPlayer.isPlaying();
    }

    private boolean requestNativeMusicFocusLocked() {
        if (nativeMusicHasFocus) return true;
        AudioManager manager = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
        if (manager == null) return false;
        if (nativeMusicFocusRequest == null) {
            final long focusGeneration = nativeMusicFocusGeneration;
            nativeMusicFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                    .setWillPauseWhenDucked(true)
                    .setOnAudioFocusChangeListener(change -> {
                        synchronized (nativeMusicLock) {
                            if (focusGeneration != nativeMusicFocusGeneration) return;
                            if (change == AudioManager.AUDIOFOCUS_GAIN) {
                                nativeMusicHasFocus = true;
                                if (nativeMusicResumeAfterFocus) {
                                    nativeMusicResumeAfterFocus = false;
                                    playNativeMusic();
                                }
                            } else {
                                nativeMusicHasFocus = false;
                                boolean resume = change != AudioManager.AUDIOFOCUS_LOSS
                                        && (nativeMusicResumeAfterFocus || isNativeMusicPlayingLocked());
                                if (hasNativeMusicLocked())
                                    pauseNativeMusicLocked(change != AudioManager.AUDIOFOCUS_LOSS);
                                nativeMusicResumeAfterFocus = resume;
                            }
                        }
                    }, new Handler(Looper.getMainLooper())).build();
        }
        nativeMusicHasFocus = manager.requestAudioFocus(nativeMusicFocusRequest)
                == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        return nativeMusicHasFocus;
    }

    private void abandonNativeMusicFocusLocked() {
        nativeMusicFocusGeneration++;
        nativeMusicResumeAfterFocus = false;
        nativeMusicHasFocus = false;
        AudioManager manager = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
        if (manager != null && nativeMusicFocusRequest != null)
            manager.abandonAudioFocusRequest(nativeMusicFocusRequest);
        nativeMusicFocusRequest = null;
    }

    public String loadNativeMusicStream(String handleText, String metadataText, long durationMicros) {
        synchronized (nativeMusicLock) {
            nativeMusicHandoff |= isNativeMusicPlayingLocked();
            releaseNativeMusicPlayerLocked(true);
            try {
                long handle = Long.parseLong(handleText);
                if (handle <= 0) return ERROR_PREFIX + "Invalid music stream handle.";
                final NativePcmMusicPlayer[] owner = new NativePcmMusicPlayer[1];
                NativePcmMusicPlayer stream = AndroidMusicStream.create(handle, new NativePcmMusicPlayer.Listener() {
                    private void publish(long generation, String error, boolean finished) {
                        runOnUiThread(() -> {
                            synchronized (nativeMusicLock) {
                                if (nativeMusicStream != owner[0] || !owner[0].acceptsEvent(generation)) return;
                                if (error == null && !finished) {
                                    long durationMicros = owner[0].durationFrames() * 1000000L / AndroidMusicStream.SAMPLE_RATE;
                                    if (durationMicros != nativeMusicDurationMicros) {
                                        nativeMusicDurationMicros = durationMicros;
                                        updateNativeMusicSessionLocked(isNativeMusicPlayingLocked(), false);
                                    } else {
                                        updateNativeMusicPlaybackStateLocked(isNativeMusicPlayingLocked(),
                                                owner[0].positionFrames() * 1000L / AndroidMusicStream.SAMPLE_RATE);
                                    }
                                    return;
                                }
                                if (error != null) {
                                    releaseNativeMusicPlayerLocked();
                                    AndroidMusicStream.reportError(error);
                                    return;
                                }
                                nativeMusicHandoff = finished;
                                updateNativeMusicSessionLocked(isNativeMusicPlayingLocked());
                                if (finished) nativeMusicControlEvent("finished");
                            }
                        });
                    }
                    public void changed(long generation) { publish(generation, null, false); }
                    public void finished(long generation) { publish(generation, null, true); }
                    public void error(long generation, String message) { publish(generation, message, false); }
                });
                owner[0] = stream;
                nativeMusicStream = stream;
                stream.rate(nativeMusicPlaybackRate, nativeMusicTimeStretch);
                String[] lines = metadataText == null ? new String[0] : metadataText.split("\\n", -1);
                nativeMusicTitle = metadataLine(lines, 0, "AsoBMaShow");
                nativeMusicArtist = metadataLine(lines, 1, "AsoBMaShow");
                nativeMusicAlbum = metadataLine(lines, 2, "");
                nativeMusicArtworkPath = metadataLine(lines, 3, "");
                nativeMusicArtwork = decodeNativeMusicArtwork(nativeMusicArtworkPath);
                nativeMusicDurationMicros = durationMicros;
                ensureNativeMusicSessionLocked();
                updateNativeMusicSessionLocked(false, false);
                return "OK";
            } catch (Exception e) {
                releaseNativeMusicPlayerLocked();
                return ERROR_PREFIX + messageForException(e, "Could not load music stream.");
            }
        }
    }

    public String loadNativeMusic(String pathText, String metadataText, long durationMicros) {
        synchronized (nativeMusicLock) {
            nativeMusicHandoff |= isNativeMusicPlayingLocked();
            releaseNativeMusicPlayerLocked(true);
            try {
                MediaPlayer player = new MediaPlayer();
                player.setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build());
                player.setDataSource(pathText);
                player.prepare();
                applyNativeMusicPlaybackRateLocked(player);
                String[] metadataLines = metadataText == null
                        ? new String[0]
                        : metadataText.split("\\n", -1);
                nativeMusicTitle = metadataLine(metadataLines, 0, new File(pathText).getName());
                nativeMusicArtist = metadataLine(metadataLines, 1, "AsoBMaShow");
                nativeMusicAlbum = metadataLine(metadataLines, 2, "");
                nativeMusicArtworkPath = metadataLine(metadataLines, 3, "");
                nativeMusicArtwork = decodeNativeMusicArtwork(nativeMusicArtworkPath);
                player.setOnCompletionListener(ignored -> {
                    synchronized (nativeMusicLock) {
                        if (nativeMusicPlayer != player) return;
                        nativeMusicHandoff = true;
                        updateNativeMusicSessionLocked(false);
                        nativeMusicControlEvent("finished");
                    }
                });
                nativeMusicPlayer = player;
                nativeMusicDurationMicros = durationMicros > 0
                        ? durationMicros
                        : Math.max(0L, player.getDuration()) * 1000L;
                ensureNativeMusicSessionLocked();
                updateNativeMusicSessionLocked(false, false);
                return "OK";
            } catch (Exception e) {
                releaseNativeMusicPlayerLocked();
                return ERROR_PREFIX + messageForException(e, "Could not load music.");
            }
        }
    }

    public String updateNativeMusicMetadata(String metadataText, long durationMicros) {
        synchronized (nativeMusicLock) {
            if (!hasNativeMusicLocked()) {
                return "OK";
            }
            try {
                String[] metadataLines = metadataText == null
                        ? new String[0]
                        : metadataText.split("\\n", -1);
                nativeMusicTitle = metadataLine(metadataLines, 0, "AsoBMaShow");
                nativeMusicArtist = metadataLine(metadataLines, 1, "AsoBMaShow");
                nativeMusicAlbum = metadataLine(metadataLines, 2, "");
                nativeMusicArtworkPath = metadataLine(metadataLines, 3, "");
                nativeMusicArtwork = decodeNativeMusicArtwork(nativeMusicArtworkPath);
                if (durationMicros > 0) {
                    nativeMusicDurationMicros = durationMicros;
                }
                updateNativeMusicSessionLocked(isNativeMusicPlayingLocked());
                return "OK";
            } catch (Exception e) {
                return ERROR_PREFIX + messageForException(
                        e, "Could not update music metadata.");
            }
        }
    }

    public String updateNativeMusicQueue(String queueTitle, String queueText, long currentIndex) {
        synchronized (nativeMusicLock) {
            try {
                ArrayList<MediaSession.QueueItem> nextQueue = new ArrayList<>();
                String[] lines = queueText == null || queueText.isEmpty()
                        ? new String[0]
                        : queueText.split("\\n", -1);
                for (String line : lines) {
                    if (line == null || line.trim().isEmpty()) {
                        continue;
                    }
                    String[] fields = line.split("\\t", -1);
                    long itemId = parseLongOrDefault(
                            metadataField(fields, 0, ""),
                            nextQueue.size() + 1L);
                    String title = metadataField(fields, 1, "AsoBMaShow");
                    String artist = metadataField(fields, 2, "AsoBMaShow");
                    String album = metadataField(fields, 3, "");
                    String artworkPath = metadataField(fields, 4, "");
                    MediaDescription.Builder description = new MediaDescription.Builder()
                            .setMediaId(Long.toString(itemId))
                            .setTitle(title)
                            .setSubtitle(artist)
                            .setDescription(album);
                    if (!artworkPath.isEmpty()) {
                        File artworkFile = new File(artworkPath);
                        if (artworkFile.exists()) {
                            description.setIconUri(Uri.fromFile(artworkFile));
                        }
                    }
                    nextQueue.add(new MediaSession.QueueItem(
                            description.build(), itemId));
                }

                nativeMusicQueueTitle =
                        queueTitle == null || queueTitle.trim().isEmpty()
                                ? "Now Playing"
                                : queueTitle.trim();
                nativeMusicQueue.clear();
                nativeMusicQueue.addAll(nextQueue);
                nativeMusicActiveQueueItemId = NATIVE_MUSIC_UNKNOWN_QUEUE_ID;
                if (currentIndex >= 0 && currentIndex < nativeMusicQueue.size()) {
                    nativeMusicActiveQueueItemId =
                            nativeMusicQueue.get((int) currentIndex).getQueueId();
                }
                if (nativeMusicSession != null) {
                    boolean playing = isNativeMusicPlayingLocked();
                    updateNativeMusicSessionLocked(playing);
                }
                return "OK";
            } catch (Exception e) {
                return ERROR_PREFIX + messageForException(
                        e, "Could not update music queue.");
            }
        }
    }

    public String playNativeMusic() {
        synchronized (nativeMusicLock) {
            if (!hasNativeMusicLocked()) {
                return ERROR_PREFIX + "No music is loaded.";
            }
            boolean started = false;
            try {
                if (!requestNativeMusicFocusLocked()) {
                    nativeMusicHandoff = false;
                    updateNativeMusicSessionLocked(false);
                    return ERROR_PREFIX + "Music audio focus was denied.";
                }
                nativeMusicResumeAfterFocus = false;
                if (nativeMusicStream != null) nativeMusicStream.play();
                else nativeMusicPlayer.start();
                started = true;
                nativeMusicHandoff = false;
                updateNativeMusicSessionLocked(true);
                return "OK";
            } catch (Exception e) {
                nativeMusicHandoff = false;
                // Metadata/service failures after start must not give away
                // focus while the backend is still producing audio.
                if (!started) abandonNativeMusicFocusLocked();
                try {
                    updateNativeMusicSessionLocked(started);
                } catch (Exception ignored) {
                }
                return ERROR_PREFIX + messageForException(e, "Could not play music.");
            }
        }
    }

    public String pauseNativeMusic() {
        synchronized (nativeMusicLock) {
            return pauseNativeMusicLocked(false);
        }
    }

    private String pauseNativeMusicLocked(boolean preserveFocus) {
        ++nativeMusicTransportGeneration;
        nativeMusicTransportPending = false;
        if (!hasNativeMusicLocked()) {
            return ERROR_PREFIX + "No music is loaded.";
        }
        try {
            nativeMusicHandoff = false;
            nativeMusicResumeAfterFocus = false;
            if (nativeMusicStream != null) nativeMusicStream.pause();
            else if (nativeMusicPlayer.isPlaying()) nativeMusicPlayer.pause();
            if (!preserveFocus) abandonNativeMusicFocusLocked();
            updateNativeMusicSessionLocked(false);
            return "OK";
        } catch (Exception e) {
            return ERROR_PREFIX + messageForException(e, "Could not pause music.");
        }
    }

    public String unloadNativeMusic() {
        synchronized (nativeMusicLock) {
            releaseNativeMusicPlayerLocked();
            return "OK";
        }
    }

    public String stopNativeMusic() {
        synchronized (nativeMusicLock) {
            ++nativeMusicTransportGeneration;
            nativeMusicTransportPending = false;
            nativeMusicHandoff = false;
            nativeMusicResumeAfterFocus = false;
            try {
                if (nativeMusicStream != null) {
                    nativeMusicStream.pause();
                    nativeMusicStream.stop();
                } else if (nativeMusicPlayer != null) {
                    if (nativeMusicPlayer.isPlaying()) nativeMusicPlayer.pause();
                    nativeMusicPlayer.seekTo(0, MediaPlayer.SEEK_CLOSEST);
                }
                return "OK";
            } catch (Exception e) {
                return ERROR_PREFIX + messageForException(e, "Could not stop music.");
            } finally {
                try {
                    abandonNativeMusicFocusLocked();
                } catch (Exception ignored) {
                }
                try {
                    updateNativeMusicSessionLocked(false, false);
                } catch (Exception ignored) {
                }
                stopNativeMusicForegroundServiceLocked();
            }
        }
    }

    public String seekNativeMusic(String positionMicrosText) {
        synchronized (nativeMusicLock) {
            if (!hasNativeMusicLocked()) {
                return ERROR_PREFIX + "No music is loaded.";
            }
            try {
                long positionMicros = Math.max(0L, Long.parseLong(positionMicrosText));
                if (nativeMusicStream != null) nativeMusicStream.seek(
                        (positionMicros / 1000000L) * AndroidMusicStream.SAMPLE_RATE
                        + (positionMicros % 1000000L) * AndroidMusicStream.SAMPLE_RATE / 1000000L);
                else nativeMusicPlayer.seekTo(positionMicros / 1000L, MediaPlayer.SEEK_CLOSEST);
                updateNativeMusicSessionLocked(isNativeMusicPlayingLocked());
                return "OK";
            } catch (Exception e) {
                return ERROR_PREFIX + messageForException(e, "Could not seek music.");
            }
        }
    }

    public String setNativeMusicPlaybackRate(String rateText) {
        synchronized (nativeMusicLock) {
            try {
                String[] fields = rateText == null
                        ? new String[0]
                        : rateText.split("\\n", -1);
                if (fields.length != 2) {
                    return ERROR_PREFIX + "Invalid music playback mode.";
                }
                int percent = Integer.parseInt(fields[0]);
                if (percent < 50 || percent > 200 || percent % 5 != 0) {
                    return ERROR_PREFIX + "Music playback rate must be 50-200% in 5% steps.";
                }
                if (!fields[1].equals("pitch-shift") && !fields[1].equals("time-stretch")) {
                    return ERROR_PREFIX + "Invalid music playback mode.";
                }
                nativeMusicPlaybackRate = percent / 100.0f;
                nativeMusicTimeStretch = fields[1].equals("time-stretch");
                if (hasNativeMusicLocked()) {
                    if (nativeMusicStream != null) nativeMusicStream.rate(nativeMusicPlaybackRate, nativeMusicTimeStretch);
                    else applyNativeMusicPlaybackRateLocked(nativeMusicPlayer);
                    updateNativeMusicSessionLocked(isNativeMusicPlayingLocked());
                }
                return "OK";
            } catch (Exception e) {
                return ERROR_PREFIX + messageForException(
                        e, "Could not change music playback rate.");
            }
        }
    }

    private void applyNativeMusicPlaybackRateLocked(MediaPlayer player) {
        boolean wasPlaying = player.isPlaying();
        PlaybackParams params = player.getPlaybackParams();
        params.setSpeed(nativeMusicPlaybackRate);
        params.setPitch(nativeMusicTimeStretch ? 1.0f : nativeMusicPlaybackRate);
        player.setPlaybackParams(params);
        if (!wasPlaying && player.isPlaying()) {
            player.pause();
        }
    }

    public String nativeMusicState() {
        synchronized (nativeMusicLock) {
            if (!hasNativeMusicLocked()) {
                return "0\n0\n0\n0";
            }
            try {
                if (nativeMusicStream != null) {
                    return "1\n" + (nativeMusicStream.isPlaying() ? "1" : "0")
                            + "\n" + nativeMusicStream.positionFrames() * 1000000L / AndroidMusicStream.SAMPLE_RATE
                            + "\n" + nativeMusicStream.durationFrames() * 1000000L / AndroidMusicStream.SAMPLE_RATE;
                }
                long positionMicros = Math.max(0L, nativeMusicPlayer.getCurrentPosition()) * 1000L;
                long durationMicros = nativeMusicDurationMicros > 0
                        ? nativeMusicDurationMicros
                        : Math.max(0L, nativeMusicPlayer.getDuration()) * 1000L;
                return "1\n" + (nativeMusicPlayer.isPlaying() ? "1" : "0") +
                        "\n" + positionMicros + "\n" + durationMicros;
            } catch (Exception e) {
                return "0\n0\n0\n0";
            }
        }
    }

    private HttpURLConnection openHttpConnection(String urlText, String method,
                                                 int maxRedirects) throws IOException {
        return openHttpConnection(urlText, method, maxRedirects, null, null);
    }

    private HttpURLConnection openHttpConnection(
            String urlText, String method, int maxRedirects,
            AtomicReference<HttpURLConnection> activeConnection,
            AtomicBoolean pauseObserved) throws IOException {
        String currentUrl = urlText;
        String currentMethod = method;
        URL initialUrl = new URL(urlText);
        String initialProtocol = initialUrl.getProtocol();
        if (!"http".equalsIgnoreCase(initialProtocol) &&
                !"https".equalsIgnoreCase(initialProtocol)) {
            throw new IOException("Network URL must use HTTP or HTTPS.");
        }
        boolean requireHttps = "https".equalsIgnoreCase(initialProtocol);
        for (int i = 0; i <= maxRedirects; i++) {
            if (pauseObserved != null && pauseObserved.get()) {
                throw new IOException("Download paused.");
            }
            URL url = new URL(currentUrl);
            HttpURLConnection connection = (HttpURLConnection) url.openConnection();
            if (activeConnection != null) {
                activeConnection.set(connection);
            }
            if (pauseObserved != null && pauseObserved.get()) {
                connection.disconnect();
                throw new IOException("Download paused.");
            }
            connection.setInstanceFollowRedirects(false);
            connection.setRequestMethod(currentMethod);
            connection.setRequestProperty("User-Agent", "AsoBMaShow");
            connection.setConnectTimeout(10_000);
            connection.setReadTimeout(180_000);
            if ("POST".equals(currentMethod)) {
                connection.setDoOutput(true);
                connection.setFixedLengthStreamingMode(0);
                try (OutputStream ignored = connection.getOutputStream()) {
                    // Send an explicit empty POST body.
                }
            }

            int statusCode = connection.getResponseCode();
            if (!isRedirectStatus(statusCode)) {
                return connection;
            }

            String location = connection.getHeaderField("Location");
            if (activeConnection != null) {
                activeConnection.compareAndSet(connection, null);
            }
            connection.disconnect();
            if (location == null || location.isEmpty()) {
                throw new IOException("Redirect did not include a Location header.");
            }
            URL redirectUrl = new URL(url, location);
            String redirectProtocol = redirectUrl.getProtocol();
            if (!"http".equalsIgnoreCase(redirectProtocol) &&
                    !"https".equalsIgnoreCase(redirectProtocol)) {
                throw new IOException("Redirect URL must use HTTP or HTTPS.");
            }
            if (requireHttps && !"https".equalsIgnoreCase(redirectUrl.getProtocol())) {
                throw new IOException("HTTPS download redirected to insecure HTTP.");
            }
            currentUrl = redirectUrl.toString();
            if (statusCode != 307 && statusCode != 308) {
                currentMethod = "GET";
            }
        }
        throw new IOException("Too many redirects.");
    }

    private boolean isRedirectStatus(int statusCode) {
        return statusCode == HttpURLConnection.HTTP_MOVED_PERM ||
                statusCode == HttpURLConnection.HTTP_MOVED_TEMP ||
                statusCode == HttpURLConnection.HTTP_SEE_OTHER ||
                statusCode == 307 ||
                statusCode == 308;
    }

    private String readTextResponse(InputStream input, long checkpointToken) throws IOException {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        byte[] buffer = new byte[16 * 1024];
        int total = 0;
        while (true) {
            if (checkpointToken != 0 &&
                    !nativeDownloadUrlTextCheckpoint(checkpointToken)) {
                throw new IOException("Download interrupted.");
            }
            int read = input.read(buffer);
            if (read < 0) {
                break;
            }
            total += read;
            if (total > MAX_TEXT_DOWNLOAD_BYTES) {
                throw new IOException("Downloaded text response is too large.");
            }
            output.write(buffer, 0, read);
        }
        return output.toString(StandardCharsets.UTF_8.name());
    }

    private void copyBinaryResponse(InputStream input, FileOutputStream output,
                                    long progressToken, long totalBytes) throws IOException {
        byte[] buffer = new byte[64 * 1024];
        long total = 0;
        long nextProgressAt = 0;
        while (true) {
            if (nativeDownloadUrlToFileCancelled(progressToken)) {
                throw new IOException("Download cancelled.");
            }
            int read = input.read(buffer);
            if (read < 0) {
                break;
            }
            output.write(buffer, 0, read);
            total += read;
            long now = System.nanoTime();
            if (now >= nextProgressAt) {
                nativeDownloadUrlToFileProgress(progressToken, total, totalBytes);
                nextProgressAt = now + 100_000_000L;
            }
        }
        nativeDownloadUrlToFileProgress(progressToken, total, totalBytes > 0 ? totalBytes : total);
    }

    private String metadataLine(String[] lines, int index, String fallback) {
        return metadataField(lines, index, fallback);
    }

    private String metadataField(String[] fields, int index, String fallback) {
        if (fields == null || index < 0 || index >= fields.length) {
            return fallback;
        }
        return fields[index] == null ? "" : fields[index].trim();
    }

    private long parseLongOrDefault(String value, long fallback) {
        try {
            return Long.parseLong(value);
        } catch (Exception ignored) {
            return fallback;
        }
    }

    private void ensureNativeMusicSessionLocked() {
        if (nativeMusicSession != null) {
            return;
        }
        nativeMusicSession = new MediaSession(this, "AsoBMaShowMusic");
        nativeMusicSession.setFlags(MediaSession.FLAG_HANDLES_MEDIA_BUTTONS
                | MediaSession.FLAG_HANDLES_TRANSPORT_CONTROLS);
        nativeMusicSession.setCallback(new MediaSession.Callback() {
            @Override
            public void onPlay() {
                startNativeMusicTransport(AsoBMaShowMusicService.ACTION_PLAY);
            }

            @Override
            public void onPause() {
                pauseNativeMusic();
            }

            @Override
            public void onStop() {
                stopNativeMusic();
            }

            @Override
            public void onSeekTo(long positionMs) {
                seekNativeMusic(Long.toString(Math.max(0L, positionMs) * 1000L));
            }

            @Override
            public void onSkipToPrevious() {
                startNativeMusicTransport(AsoBMaShowMusicService.ACTION_PREVIOUS);
            }

            @Override
            public void onSkipToNext() {
                startNativeMusicTransport(AsoBMaShowMusicService.ACTION_NEXT);
            }

            @Override
            public void onCustomAction(String action, Bundle extras) {
                if (!AsoBMaShowMusicService.ACTION_PLAY.equals(action)
                        && !AsoBMaShowMusicService.ACTION_PREVIOUS.equals(action)
                        && !AsoBMaShowMusicService.ACTION_NEXT.equals(action)) return;
                synchronized (nativeMusicLock) {
                    // Service startup and session callbacks are asynchronous.
                    // A newer pause/stop/load must cancel an older remote request.
                    if (extras != null && extras.containsKey(
                            AsoBMaShowMusicService.EXTRA_TRANSPORT_GENERATION)
                            && extras.getLong(AsoBMaShowMusicService.EXTRA_TRANSPORT_GENERATION)
                                    != nativeMusicTransportGeneration) {
                        if (!nativeMusicTransportPending) {
                            updateNativeMusicForegroundServiceLocked(isNativeMusicPlayingLocked());
                        }
                        return;
                    }
                    if (!hasNativeMusicLocked()) {
                        stopNativeMusicForegroundServiceLocked();
                        return;
                    }
                    nativeMusicTransportPending = false;
                    // Only the service dispatches this after startForeground.
                    if (AsoBMaShowMusicService.ACTION_PLAY.equals(action)) {
                        playNativeMusic();
                    } else {
                        nativeMusicHandoff = true;
                        nativeMusicControlEvent(AsoBMaShowMusicService.ACTION_PREVIOUS.equals(action)
                                ? "previous" : "next");
                    }
                }
            }
        }, new Handler(Looper.getMainLooper()));
    }

    private void startNativeMusicTransport(String action) {
        synchronized (nativeMusicLock) {
            if (!hasNativeMusicLocked() || nativeMusicSession == null) return;
            Intent intent = new Intent(this, AsoBMaShowMusicService.class)
                    .setAction(action)
                    .putExtra(AsoBMaShowMusicService.EXTRA_TITLE, nativeMusicTitle)
                    .putExtra(AsoBMaShowMusicService.EXTRA_ARTIST, nativeMusicArtist)
                    .putExtra(AsoBMaShowMusicService.EXTRA_ALBUM, nativeMusicAlbum)
                    .putExtra(AsoBMaShowMusicService.EXTRA_ARTWORK_PATH, nativeMusicArtworkPath)
                    .putExtra(AsoBMaShowMusicService.EXTRA_SESSION_TOKEN,
                            nativeMusicSession.getSessionToken())
                    .putExtra(AsoBMaShowMusicService.EXTRA_TRANSPORT_GENERATION,
                            ++nativeMusicTransportGeneration);
            nativeMusicTransportPending = true;
            try {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                    startForegroundService(intent);
                } else {
                    startService(intent);
                }
            } catch (Exception ignored) {
                nativeMusicTransportPending = false;
            }
        }
    }

    private void updateNativeMusicSessionLocked(boolean playing) {
        updateNativeMusicSessionLocked(playing, true);
    }

    private void updateNativeMusicSessionLocked(boolean playing, boolean updateService) {
        ensureNativeMusicSessionLocked();
        long durationMs = Math.max(0L, nativeMusicDurationMicros / 1000L);
        long positionMs = 0L;
        if (nativeMusicStream != null) {
            positionMs = nativeMusicStream.positionFrames() * 1000L / AndroidMusicStream.SAMPLE_RATE;
            durationMs = nativeMusicStream.durationFrames() * 1000L / AndroidMusicStream.SAMPLE_RATE;
        } else if (nativeMusicPlayer != null) {
            try {
                positionMs = Math.max(0L, nativeMusicPlayer.getCurrentPosition());
            } catch (Exception ignored) {
            }
        }

        MediaMetadata.Builder metadata = new MediaMetadata.Builder()
                .putString(MediaMetadata.METADATA_KEY_TITLE, nativeMusicTitle)
                .putString(MediaMetadata.METADATA_KEY_ARTIST, nativeMusicArtist)
                .putString(MediaMetadata.METADATA_KEY_ALBUM, nativeMusicAlbum)
                .putLong(MediaMetadata.METADATA_KEY_DURATION, durationMs);
        if (nativeMusicArtwork != null) {
            metadata.putBitmap(MediaMetadata.METADATA_KEY_ART, nativeMusicArtwork);
            metadata.putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, nativeMusicArtwork);
        }
        nativeMusicSession.setMetadata(metadata.build());
        if (nativeMusicQueue.isEmpty()) {
            nativeMusicSession.setQueue(null);
            nativeMusicSession.setQueueTitle(null);
        } else {
            nativeMusicSession.setQueue(new ArrayList<>(nativeMusicQueue));
            nativeMusicSession.setQueueTitle(nativeMusicQueueTitle);
        }

        updateNativeMusicPlaybackStateLocked(playing, positionMs);
        nativeMusicSession.setActive(hasNativeMusicLocked());
        if (updateService) {
            updateNativeMusicForegroundServiceLocked(playing);
        }
    }

    private void updateNativeMusicPlaybackStateLocked(boolean playing, long positionMs) {
        long actions = PlaybackState.ACTION_PLAY
                | PlaybackState.ACTION_PAUSE
                | PlaybackState.ACTION_PLAY_PAUSE
                | PlaybackState.ACTION_STOP
                | PlaybackState.ACTION_SEEK_TO
                | PlaybackState.ACTION_SKIP_TO_PREVIOUS
                | PlaybackState.ACTION_SKIP_TO_NEXT;
        int state = !hasNativeMusicLocked()
                ? PlaybackState.STATE_STOPPED
                : (playing ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED);
        // PCM position comes from consumed hardware frames. Disable framework
        // extrapolation so a producer underrun never advances the lock-screen clock.
        PlaybackState.Builder playbackState = new PlaybackState.Builder()
                .setActions(actions)
                .setState(state, positionMs,
                        playing && nativeMusicStream == null ? nativeMusicPlaybackRate : 0.0f);
        if (nativeMusicActiveQueueItemId != NATIVE_MUSIC_UNKNOWN_QUEUE_ID) {
            playbackState.setActiveQueueItemId(nativeMusicActiveQueueItemId);
        }
        nativeMusicSession.setPlaybackState(playbackState.build());
    }

    private void updateNativeMusicForegroundServiceLocked(boolean playing) {
        if (nativeMusicHandoff && !playing) return;
        if (!hasNativeMusicLocked() || nativeMusicSession == null) {
            stopNativeMusicForegroundServiceLocked();
            return;
        }
        Intent intent = new Intent(this, AsoBMaShowMusicService.class)
                .setAction(AsoBMaShowMusicService.ACTION_UPDATE)
                .putExtra(AsoBMaShowMusicService.EXTRA_TITLE, nativeMusicTitle)
                .putExtra(AsoBMaShowMusicService.EXTRA_ARTIST, nativeMusicArtist)
                .putExtra(AsoBMaShowMusicService.EXTRA_ALBUM, nativeMusicAlbum)
                .putExtra(AsoBMaShowMusicService.EXTRA_ARTWORK_PATH, nativeMusicArtworkPath)
                .putExtra(AsoBMaShowMusicService.EXTRA_PLAYING, playing)
                .putExtra(AsoBMaShowMusicService.EXTRA_TRANSPORT_GENERATION,
                        nativeMusicTransportGeneration)
                .putExtra(AsoBMaShowMusicService.EXTRA_SESSION_TOKEN,
                        nativeMusicSession.getSessionToken());
        if (playing) {
            requestMusicNotificationPermissionIfNeeded();
        }
        try {
            if (playing && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                startForegroundService(intent);
            } else {
                startService(intent);
            }
        } catch (Exception ignored) {
        }
    }

    private void requestMusicNotificationPermissionIfNeeded() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU ||
                checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                        == PackageManager.PERMISSION_GRANTED ||
                notificationPermissionRequestStarted) {
            return;
        }
        notificationPermissionRequestStarted = true;
        runOnUiThread(() -> requestPermissions(
                new String[]{Manifest.permission.POST_NOTIFICATIONS},
                REQUEST_POST_NOTIFICATIONS));
    }

    private void stopNativeMusicForegroundServiceLocked() {
        try {
            stopService(new Intent(this, AsoBMaShowMusicService.class));
        } catch (Exception ignored) {
        }
        try {
            NotificationManager manager =
                    (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (manager != null) {
                manager.cancel(AsoBMaShowMusicService.NOTIFICATION_ID);
            }
        } catch (Exception ignored) {
        }
    }

    private void releaseNativeMusicPlayerLocked() {
        releaseNativeMusicPlayerLocked(false);
    }

    private void releaseNativeMusicPlayerLocked(boolean preserveSession) {
        ++nativeMusicTransportGeneration;
        nativeMusicTransportPending = false;
        if (nativeMusicStream != null) {
            nativeMusicStream.close();
            nativeMusicStream = null;
        }
        if (!preserveSession) {
            nativeMusicHandoff = false;
            abandonNativeMusicFocusLocked();
        }
        if (nativeMusicPlayer != null) {
            try {
                nativeMusicPlayer.release();
            } catch (Exception ignored) {
            }
        }
        nativeMusicPlayer = null;
        nativeMusicDurationMicros = 0;
        nativeMusicTitle = "AsoBMaShow";
        nativeMusicArtist = "AsoBMaShow";
        nativeMusicAlbum = "";
        nativeMusicArtworkPath = "";
        nativeMusicArtwork = null;
        if (preserveSession) return;
        nativeMusicQueueTitle = "";
        nativeMusicQueue.clear();
        nativeMusicActiveQueueItemId = NATIVE_MUSIC_UNKNOWN_QUEUE_ID;
        if (nativeMusicSession != null) {
            try {
                updateNativeMusicSessionLocked(false, false);
                nativeMusicSession.setActive(false);
                nativeMusicSession.release();
            } catch (Exception ignored) {
            }
        }
        nativeMusicSession = null;
        stopNativeMusicForegroundServiceLocked();
    }

    private Bitmap decodeNativeMusicArtwork(String pathText) {
        if (pathText == null || pathText.trim().isEmpty()) {
            return null;
        }
        try {
            return BitmapFactory.decodeFile(pathText);
        } catch (Exception ignored) {
            return null;
        }
    }

    private String messageForException(Exception e, String fallback) {
        String message = e.getMessage();
        return message == null || message.isEmpty()
                ? fallback
                : message;
    }

    private DocumentSelection awaitDocumentSelection(DocumentHandoffKind kind,
                                                      String operationToken,
                                                      Intent intent) {
        DocumentHandoffOperation operation;
        synchronized (documentHandoffLock) {
            if (documentHandoffDestroyed) {
                return new DocumentSelection(null, null, CANCELLED_RESULT);
            }
            DocumentHandoffTokenRegistry.Activation activation =
                    DOCUMENT_HANDOFF_TOKENS.activate(operationToken);
            if (activation == DocumentHandoffTokenRegistry.Activation.CANCELLED) {
                return new DocumentSelection(null, null, CANCELLED_RESULT);
            }
            if (activation != DocumentHandoffTokenRegistry.Activation.ACTIVE) {
                return new DocumentSelection(
                        null, null,
                        ERROR_PREFIX + "Document handoff token was not registered.");
            }
            if (documentHandoffOperation != null) {
                return new DocumentSelection(
                        null, null,
                        ERROR_PREFIX + "Another document picker is already open.");
            }
            int requestCode = DOCUMENT_HANDOFF_REQUEST_CODES.allocate();
            if (requestCode < 0) {
                return new DocumentSelection(
                        null, null,
                        ERROR_PREFIX + "No document picker request codes remain.");
            }
            operation = new DocumentHandoffOperation(
                    kind, operationToken, requestCode);
            documentHandoffOperation = operation;
        }

        runOnUiThread(() -> {
            synchronized (documentHandoffLock) {
                if (documentHandoffDestroyed ||
                        documentHandoffOperation != operation || operation.cancelled) {
                    cancelDocumentHandoffLocked(operation);
                    return;
                }
                operation.pickerLaunched = true;
            }
            try {
                startActivityForResult(intent, operation.requestCode);
            } catch (Exception e) {
                synchronized (documentHandoffLock) {
                    completeDocumentSelectionLocked(
                            operation, null, ERROR_PREFIX + messageForException(
                                    e, "Could not open the document picker."));
                }
            }
        });

        try {
            operation.selectionLatch.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            synchronized (documentHandoffLock) {
                cancelDocumentHandoffLocked(operation);
            }
            interruptDocumentHandoffIo(operation);
            dismissDocumentHandoffPicker(operation);
        }

        // The worker can now copy while SDL renders. Only the picker owns this pause.
        nativeDocumentPickerReturned(operationToken);
        synchronized (documentHandoffLock) {
            if (documentHandoffOperation != operation) {
                return new DocumentSelection(
                        operation, null,
                        ERROR_PREFIX + "Document picker state was replaced.");
            }
            return new DocumentSelection(operation, operation.uri, operation.result);
        }
    }

    private void completeDocumentSelectionLocked(DocumentHandoffOperation operation,
                                                 Uri uri, String result) {
        if (operation == null || documentHandoffOperation != operation ||
                operation.selectionCompleted) {
            return;
        }
        operation.uri = uri;
        operation.result = result == null ? "" : result;
        operation.selectionCompleted = true;
        operation.selectionLatch.countDown();
    }

    private void cancelDocumentHandoffLocked(DocumentHandoffOperation operation) {
        if (operation == null || documentHandoffOperation != operation) {
            return;
        }
        operation.cancelled = true;
        operation.uri = null;
        operation.result = CANCELLED_RESULT;
        if (!operation.selectionCompleted) {
            operation.selectionCompleted = true;
            operation.selectionLatch.countDown();
        }
    }

    private boolean registerDocumentHandoffIo(DocumentHandoffOperation operation,
                                              CancellationSignal cancellation,
                                              ParcelFileDescriptor descriptor) {
        synchronized (documentHandoffLock) {
            if (operation == null || documentHandoffOperation != operation ||
                    operation.cancelled) {
                return false;
            }
            operation.providerCancellation = cancellation;
            operation.providerDescriptor = descriptor;
            return true;
        }
    }

    private void clearDocumentHandoffIo(DocumentHandoffOperation operation,
                                        CancellationSignal cancellation,
                                        ParcelFileDescriptor descriptor) {
        synchronized (documentHandoffLock) {
            if (operation == null) {
                return;
            }
            if (operation.providerCancellation == cancellation) {
                operation.providerCancellation = null;
            }
            if (operation.providerDescriptor == descriptor) {
                operation.providerDescriptor = null;
            }
        }
    }

    private void interruptDocumentHandoffIo(DocumentHandoffOperation operation) {
        if (operation == null) {
            return;
        }
        CancellationSignal cancellation = operation.providerCancellation;
        ParcelFileDescriptor descriptor = operation.providerDescriptor;
        if (cancellation == null && descriptor == null) {
            return;
        }
        Thread closer = new Thread(() -> {
            if (cancellation != null) {
                try {
                    cancellation.cancel();
                } catch (Exception ignored) {
                }
            }
            if (descriptor != null) {
                try {
                    descriptor.close();
                } catch (Exception ignored) {
                }
            }
        }, "AsoBMaShow-document-cancel");
        closer.setDaemon(true);
        closer.start();
    }

    private void dismissDocumentHandoffPicker(DocumentHandoffOperation operation) {
        if (operation == null || !operation.pickerLaunched) {
            return;
        }
        runOnUiThread(() -> {
            try {
                finishActivity(operation.requestCode);
            } catch (Exception ignored) {
                // Some document providers do not expose a finishable child Activity.
            }
        });
    }

    private boolean finishDocumentHandoffOperation(DocumentHandoffOperation operation) {
        if (operation == null) {
            return true;
        }
        synchronized (documentHandoffLock) {
            if (documentHandoffOperation != operation) {
                return false;
            }
            boolean completed = !operation.cancelled;
            documentHandoffOperation = null;
            DOCUMENT_HANDOFF_TOKENS.finish(operation.operationToken);
            return completed;
        }
    }

    private boolean commitDocumentHandoffOperation(
            DocumentHandoffOperation operation) {
        if (operation == null) {
            return true;
        }
        synchronized (documentHandoffLock) {
            if (documentHandoffOperation != operation || operation.cancelled) {
                return false;
            }
            documentHandoffOperation = null;
            DOCUMENT_HANDOFF_TOKENS.finish(operation.operationToken);
            return true;
        }
    }

    private void throwIfDocumentHandoffCancelled(DocumentHandoffOperation operation)
            throws DocumentHandoffCancelledException {
        if (operation != null && operation.cancelled) {
            throw new DocumentHandoffCancelledException();
        }
    }

    private boolean isValidMimeType(String mimeType) {
        if (mimeType == null || mimeType.isEmpty() || !mimeType.contains("/")) {
            return false;
        }
        for (int i = 0; i < mimeType.length(); i++) {
            if (Character.isWhitespace(mimeType.charAt(i)) ||
                    Character.isISOControl(mimeType.charAt(i))) {
                return false;
            }
        }
        return true;
    }

    private boolean isValidSuggestedFileName(String name) {
        if (name == null || name.isEmpty() || ".".equals(name) || "..".equals(name)
                || name.indexOf('/') >= 0 || name.indexOf('\\') >= 0) {
            return false;
        }
        for (int i = 0; i < name.length(); i++) {
            if (Character.isISOControl(name.charAt(i))) {
                return false;
            }
        }
        return true;
    }

    private String copyDocumentUriToPrivateTemp(Uri uri, long maxBytes,
                                                 DocumentHandoffOperation operation)
            throws Exception {
        throwIfDocumentHandoffCancelled(operation);
        CancellationSignal cancellation = new CancellationSignal();
        ParcelFileDescriptor descriptor = null;
        File base = createPrivateDocumentHandoffBase();
        File directory = new File(base, UUID.randomUUID().toString());
        if (!directory.mkdir()) {
            throw new IOException("Could not create private document storage.");
        }
        File output = new File(directory, "imported-document.zip");
        boolean copied = false;
        try {
            if (!registerDocumentHandoffIo(operation, cancellation, null)) {
                throw new DocumentHandoffCancelledException();
            }
            long declaredSize = queryDocumentSize(uri, cancellation, operation);
            throwIfDocumentHandoffCancelled(operation);
            if (declaredSize > maxBytes) {
                throw new IOException(
                        "The selected document exceeds the maximum size.");
            }
            descriptor = getContentResolver().openFileDescriptor(uri, "r", cancellation);
            try (ParcelFileDescriptor opened = descriptor) {
                if (opened == null) throw new IOException("Could not open the selected document.");
                if (!registerDocumentHandoffIo(operation, cancellation, opened)) {
                    throw new DocumentHandoffCancelledException();
                }
                try (InputStream input = new FileInputStream(opened.getFileDescriptor());
                     FileOutputStream outputStream = new FileOutputStream(output)) {
                    long received = copyStreamBounded(input, outputStream, maxBytes, operation);
                    if (opened.canDetectErrors()) opened.checkError();
                    if (declaredSize >= 0 && received != declaredSize) {
                        throw new IOException("The selected document changed or was not fully received.");
                    }
                    outputStream.flush();
                    outputStream.getFD().sync();
                    throwIfDocumentHandoffCancelled(operation);
                }
            }
            copied = true;
        } catch (Exception e) {
            if (operation != null && operation.cancelled &&
                    !(e instanceof DocumentHandoffCancelledException)) {
                throw new DocumentHandoffCancelledException();
            }
            throw e;
        } finally {
            clearDocumentHandoffIo(operation, cancellation, descriptor);
            if (!copied) {
                deleteRecursively(directory);
            }
        }
        output.setReadable(false, false);
        output.setWritable(false, false);
        output.setReadable(true, true);
        output.setWritable(true, true);
        return output.getAbsolutePath();
    }

    private File createPrivateDocumentHandoffBase() throws IOException {
        File cache = getCacheDir().getCanonicalFile();
        File base = new File(cache, "document-handoff");
        Path basePath = base.toPath();
        if (Files.isSymbolicLink(basePath)) {
            throw new IOException(
                    "Private document storage cannot be a symbolic link.");
        }
        if (!Files.exists(basePath, LinkOption.NOFOLLOW_LINKS)) {
            Files.createDirectory(basePath);
        }
        if (Files.isSymbolicLink(basePath) || !Files.isDirectory(
                basePath, LinkOption.NOFOLLOW_LINKS) ||
                !base.getCanonicalFile().getParentFile().equals(cache)) {
            throw new IOException("Private document storage is not trustworthy.");
        }
        return base;
    }

    private File validatedDocumentHandoffImport(String localPath,
                                                boolean allowMissing,
                                                boolean allowFinalSymlink)
            throws IOException {
        return validatedDocumentHandoffImport(localPath, allowMissing, allowFinalSymlink, false);
    }

    private File validatedDocumentHandoffImport(String localPath, boolean allowMissing,
                                                boolean allowFinalSymlink, boolean directory)
            throws IOException {
        if (localPath == null || localPath.isEmpty()) {
            throw new IOException("Temporary document path is empty.");
        }
        File candidate = new File(localPath);
        if (!candidate.isAbsolute() || candidate.getParentFile() == null) {
            throw new IOException("Temporary document path is invalid.");
        }

        // Match createPrivateDocumentHandoffBase: Android may expose /data/user/0
        // while its canonical app-private cache is under /data/data.
        File baseFile = new File(getCacheDir().getCanonicalFile(), "document-handoff");
        Path basePath = baseFile.toPath().toAbsolutePath().normalize();
        Path candidatePath = candidate.toPath().toAbsolutePath().normalize();
        Path parentPath = candidatePath.getParent();
        if (parentPath == null ||
                !(directory ? DocumentHandoffImportPathPolicy.isIssuedDirectoryPath(basePath, candidatePath)
                        : DocumentHandoffImportPathPolicy.isIssuedPath(basePath, candidatePath))) {
            throw new IOException("Temporary document is outside private storage.");
        }
        if (Files.isSymbolicLink(basePath)) {
            throw new IOException("Private document storage cannot be a symbolic link.");
        }
        for (Path ancestor = parentPath; !ancestor.equals(basePath);
             ancestor = ancestor.getParent()) {
            if (ancestor == null || Files.isSymbolicLink(ancestor)) {
                throw new IOException(
                        "Temporary document has an unsafe symbolic-link ancestor.");
            }
        }

        Path canonicalBase = baseFile.getCanonicalFile().toPath();
        Path canonicalParent = candidate.getParentFile().getCanonicalFile().toPath();
        if (!canonicalParent.startsWith(canonicalBase) ||
                canonicalParent.equals(canonicalBase)) {
            throw new IOException("Temporary document escaped private storage.");
        }

        boolean existsWithoutFollowing = Files.exists(
                candidatePath, LinkOption.NOFOLLOW_LINKS);
        boolean finalSymlink = Files.isSymbolicLink(candidatePath);
        if (!existsWithoutFollowing && !finalSymlink) {
            if (allowMissing) {
                return candidatePath.toFile();
            }
            throw new IOException("Temporary document no longer exists.");
        }
        if ((!allowFinalSymlink && finalSymlink) ||
                (!finalSymlink && !(directory ? Files.isDirectory(candidatePath, LinkOption.NOFOLLOW_LINKS)
                        : Files.isRegularFile(candidatePath, LinkOption.NOFOLLOW_LINKS)))) {
            throw new IOException("Temporary document is not a regular file.");
        }
        return candidatePath.toFile();
    }

    private long queryDocumentSize(Uri uri, CancellationSignal cancellation,
                                   DocumentHandoffOperation receiving) {
        String[] columns = receiving == null ? new String[] { OpenableColumns.SIZE }
                : new String[] { OpenableColumns.SIZE, OpenableColumns.DISPLAY_NAME };
        try (Cursor cursor = getContentResolver().query(
                uri, columns, null, null, null,
                cancellation)) {
            if (cursor != null && cursor.moveToFirst()) {
                if (receiving != null) {
                    int nameColumn = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                    String name = nameColumn < 0 ? null : cursor.getString(nameColumn);
                    if (isValidSuggestedFileName(name)) receiving.originalSourceName = name;
                }
                int column = cursor.getColumnIndex(OpenableColumns.SIZE);
                if (column >= 0 && !cursor.isNull(column)) {
                    return cursor.getLong(column);
                }
            }
        } catch (Exception e) {
            // Some providers accept only a size projection.
            if (receiving != null && !cancellation.isCanceled()) {
                return queryDocumentSize(uri, cancellation, null);
            }
        }
        return -1;
    }

    private long copyStreamBounded(InputStream input, OutputStream output,
                                   long maxBytes,
                                   DocumentHandoffOperation operation)
            throws IOException {
        byte[] buffer = new byte[64 * 1024];
        long copied = 0;
        while (true) {
            throwIfDocumentHandoffCancelled(operation);
            int read = input.read(buffer);
            throwIfDocumentHandoffCancelled(operation);
            if (read < 0) {
                return copied;
            }
            if (read == 0) {
                int oneByte = input.read();
                throwIfDocumentHandoffCancelled(operation);
                if (oneByte < 0) {
                    return copied;
                }
                if (copied >= maxBytes) {
                    throw new IOException("The document exceeds the maximum size.");
                }
                output.write(oneByte);
                copied++;
                throwIfDocumentHandoffCancelled(operation);
                continue;
            }
            if (read > maxBytes - copied) {
                throw new IOException("The document exceeds the maximum size.");
            }
            output.write(buffer, 0, read);
            copied += read;
            throwIfDocumentHandoffCancelled(operation);
        }
    }

    private void finishArchivePicker() {
        synchronized (archivePickerLock) {
            if (archivePickerLatch != null) {
                archivePickerLatch.countDown();
            }
        }
    }

    private String displayNameForTree(Uri treeUri) {
        String treeDocumentId = DocumentsContract.getTreeDocumentId(treeUri);
        int separator = treeDocumentId.lastIndexOf(':');
        String name = separator >= 0 ? treeDocumentId.substring(separator + 1) : treeDocumentId;
        if (name.isEmpty() || name.equals(".") || name.equals("..")) {
            return "Library";
        }
        return name.replace('/', '_').replace('\\', '_');
    }

    private static final class ChartTreeEntry {
        final String id, path;
        final boolean directory;
        final ChartTreeEntry parent;

        ChartTreeEntry(String id, String path, boolean directory, ChartTreeEntry parent) {
            this.id = id;
            this.path = path;
            this.directory = directory;
            this.parent = parent;
        }
    }

    // Deliver one directory at a time. Provider cursors and cache locks must
    // be released before a callback can wait for a native parser worker.
    String visitChartTree(String treeUriText, BiPredicate<String, Boolean> visit,
                          BooleanSupplier cancelled) {
        try {
            Uri treeUri = Uri.parse(treeUriText);
            ArrayDeque<ChartTreeEntry> folders = new ArrayDeque<>();
            folders.push(new ChartTreeEntry(DocumentsContract.getTreeDocumentId(treeUri), "", true, null));
            Map<String, String> chartIds = new HashMap<>();
            String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
                    Document.COLUMN_MIME_TYPE};
            while (!folders.isEmpty()) {
                if (cancelled.getAsBoolean()) return ERROR_PREFIX + "Scan cancelled.";
                ChartTreeEntry folder = folders.pop();
                Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, folder.id);
                LinkedHashMap<String, ChartTreeEntry> entries = new LinkedHashMap<>();
                boolean hasTextDocument = false;
                try (Cursor cursor = getContentResolver().query(children, columns, null, null, null)) {
                    requireChartFilesCursor(cursor);
                    int idColumn = cursor.getColumnIndexOrThrow(Document.COLUMN_DOCUMENT_ID);
                    int nameColumn = cursor.getColumnIndexOrThrow(Document.COLUMN_DISPLAY_NAME);
                    int mimeColumn = cursor.getColumnIndexOrThrow(Document.COLUMN_MIME_TYPE);
                    int rows = 0;
                    while (cursor.moveToNext()) {
                        if ((rows++ & 63) == 0 && cancelled.getAsBoolean()) {
                            return ERROR_PREFIX + "Scan cancelled.";
                        }
                        String id = cursor.getString(idColumn);
                        String name = cursor.getString(nameColumn);
                        String mime = cursor.getString(mimeColumn);
                        // A successful visit authorizes deletion of unseen charts.
                        // Missing metadata can hide a whole subtree.
                        if (id == null || id.isEmpty() || name == null || name.isEmpty()
                                || mime == null || mime.isEmpty()) {
                            return ERROR_PREFIX + "Android chart folder listing is incomplete.";
                        }
                        // A provider name must be a single synthetic path component.
                        if (name.equals(".") || name.equals("..") || name.indexOf('/') >= 0
                                || name.indexOf('\\') >= 0 || name.indexOf('\0') >= 0 || name.indexOf('\n') >= 0) {
                            continue;
                        }
                        boolean directory = Document.MIME_TYPE_DIR.equals(mime);
                        if (directory) {
                            for (ChartTreeEntry ancestor = folder; ancestor != null; ancestor = ancestor.parent) {
                                if (ancestor.id.equals(id)) return ERROR_PREFIX + "Cyclic chart directory.";
                            }
                        } else if (!isChartFile(name)) {
                            if (name.toLowerCase(Locale.ROOT).endsWith(".txt")) hasTextDocument = true;
                            continue;
                        }
                        String path = folder.path.isEmpty() ? name : folder.path + "/" + name;
                        if (entries.put(name, new ChartTreeEntry(id, path, directory, folder)) != null) {
                            return ERROR_PREFIX + "Duplicate chart path: " + path;
                        }
                    }
                    requireChartFilesCursor(cursor);
                }
                if (folder.parent == null) {
                    // Only replace the cache after a complete root query. A
                    // miss during discovery falls back to the live provider.
                    String prefix = cacheKey(treeUri, "");
                    synchronized (resourceDirectoryCache) {
                        chartIdsByTree.put(treeUriText, chartIds);
                        transientDocumentIdCache.keySet().removeIf(key -> key.startsWith(prefix));
                        resourceDirectoryCache.clear();
                    }
                }
                for (ChartTreeEntry entry : entries.values()) {
                    if (cancelled.getAsBoolean()) return ERROR_PREFIX + "Scan cancelled.";
                    synchronized (resourceDirectoryCache) {
                        transientDocumentIdCache.remove(cacheKey(treeUri, entry.path));
                        chartIds.put(entry.path, entry.id);
                    }
                    if (entry.directory) {
                        folders.push(entry);
                    } else if (!visit.test(entry.path, hasTextDocument)) {
                        return ERROR_PREFIX + "Scan cancelled.";
                    }
                }
            }
            return SUCCESS_RESULT;
        } catch (Exception e) {
            return ERROR_PREFIX + e.getMessage();
        }
    }

    static void requireChartFilesCursor(Cursor cursor) {
        if (cursor == null) {
            throw new IllegalStateException(
                    "Android chart folder query returned no cursor.");
        }
        Bundle extras = cursor.getExtras();
        if (extras != null && (extras.getBoolean(DocumentsContract.EXTRA_LOADING, false)
                || extras.containsKey(DocumentsContract.EXTRA_ERROR))) {
            throw new IllegalStateException("Android chart folder listing is incomplete.");
        }
    }

    private boolean isChartFile(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.endsWith(".bmson") || lower.endsWith(".bms") || lower.endsWith(".bme")
                || lower.endsWith(".bml") || lower.endsWith(".pms");
    }

    private boolean hasManageExternalStorageAccess() {
        return BuildConfig.ASOBMSHOW_MANAGE_EXTERNAL_STORAGE
                && Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                && Environment.isExternalStorageManager();
    }

    private String directPathForTree(Uri treeUri) {
        return hasManageExternalStorageAccess() ? storagePathForTree(treeUri) : "";
    }

    // Identifies local paths for containment checks; it does not grant access to them.
    private String storagePathForTree(Uri treeUri) {
        if (!"com.android.externalstorage.documents".equals(treeUri.getAuthority())) {
            return "";
        }
        try {
            String treeDocumentId = DocumentsContract.getTreeDocumentId(treeUri);
            int separator = treeDocumentId.indexOf(':');
            if (separator < 0) {
                return "";
            }
            String volume = treeDocumentId.substring(0, separator);
            String relative = normalizeRelativePath(treeDocumentId.substring(separator + 1));
            File volumeRoot;
            if ("primary".equalsIgnoreCase(volume)) {
                volumeRoot = Environment.getExternalStorageDirectory();
            } else {
                volumeRoot = new File("/storage", volume);
            }
            return relative.isEmpty()
                    ? volumeRoot.getAbsolutePath()
                    : new File(volumeRoot, relative).getAbsolutePath();
        } catch (Exception e) {
            return "";
        }
    }

    private String resolveDocumentId(Uri treeUri, String relativePath) {
        synchronized (resourceDirectoryCache) {
            relativePath = normalizeRelativePath(relativePath);
            if (relativePath == null || relativePath.isEmpty()) {
                return DocumentsContract.getTreeDocumentId(treeUri);
            }
            String cached = transientDocumentIdCache.get(cacheKey(treeUri, relativePath));
            if (cached != null) {
                return cached;
            }
            Map<String, String> chartIds = chartIdsByTree.get(treeUri.toString());
            if (chartIds != null) {
                cached = chartIds.get(relativePath);
                if (cached != null) return cached;
            }

            String currentDocumentId = DocumentsContract.getTreeDocumentId(treeUri);
            StringBuilder currentPath = new StringBuilder();
            String[] parts = relativePath.split("/");
            for (String part : parts) {
                if (part.isEmpty()) {
                    continue;
                }
                String nextDocumentId = findChildDocumentId(treeUri, currentDocumentId, part);
                if (nextDocumentId == null) {
                    return null;
                }
                if (currentPath.length() > 0) {
                    currentPath.append('/');
                }
                currentPath.append(part);
                transientDocumentIdCache.put(cacheKey(treeUri, currentPath.toString()), nextDocumentId);
                currentDocumentId = nextDocumentId;
            }
            return currentDocumentId;
        }
    }

    private int cacheDirectChildren(Uri treeUri, String parentDocumentId,
                                    String relativeDir,
                                    ConcurrentHashMap<String, String> targetCache) {
        synchronized (resourceDirectoryCache) {
            Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocumentId);
            String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME};
            ResourceDirectoryCache.Directory directory = new ResourceDirectoryCache.Directory(null);
            int count = 0;
            try (Cursor cursor = getContentResolver().query(childrenUri, columns, null, null, null)) {
                if (cursor == null) return 0;
                int idColumn = cursor.getColumnIndexOrThrow(Document.COLUMN_DOCUMENT_ID);
                int nameColumn = cursor.getColumnIndexOrThrow(Document.COLUMN_DISPLAY_NAME);
                while (cursor.moveToNext()) {
                    String documentId = cursor.getString(idColumn);
                    String name = cursor.getString(nameColumn);
                    if (name == null || name.isEmpty()) continue;
                    String relativePath = relativeDir.isEmpty() ? name : relativeDir + "/" + name;
                    targetCache.put(cacheKey(treeUri, relativePath), documentId);
                    directory.add(name, documentId);
                    count++;
                }
            }
            resourceDirectoryCache.remember(childrenUri.toString(), directory);
            return count;
        }
    }

    private ResourceDirectoryCache.Directory readResourceDirectory(
            Uri treeUri, String parentDocumentId, String requested) {
        Uri childrenUri = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocumentId);
        String[] columns = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME};
        ResourceDirectoryCache.Directory directory = new ResourceDirectoryCache.Directory(requested);
        try (Cursor cursor = getContentResolver().query(childrenUri, columns, null, null, null)) {
            if (cursor == null) return null;
            int idColumn = cursor.getColumnIndexOrThrow(Document.COLUMN_DOCUMENT_ID);
            int nameColumn = cursor.getColumnIndexOrThrow(Document.COLUMN_DISPLAY_NAME);
            while (cursor.moveToNext()) directory.add(cursor.getString(nameColumn), cursor.getString(idColumn));
        }
        return directory;
    }

    private String findChildDocumentId(Uri treeUri, String parentDocumentId, String childName) {
        synchronized (resourceDirectoryCache) {
            String key = DocumentsContract.buildChildDocumentsUriUsingTree(treeUri, parentDocumentId).toString();
            ResourceDirectoryCache.Directory directory = resourceDirectoryCache.get(key);
            if (directory == null) {
                directory = readResourceDirectory(treeUri, parentDocumentId, childName);
                if (directory == null) return null;
                resourceDirectoryCache.remember(key, directory);
            }
            return directory.find(childName);
        }
    }

    private String normalizeRelativePath(String relativePath) {
        if (relativePath == null) {
            return "";
        }
        String normalized = relativePath.replace('\\', '/');
        while (normalized.startsWith("/")) {
            normalized = normalized.substring(1);
        }
        return normalized;
    }

    private String cacheKey(Uri treeUri, String relativePath) {
        return treeUri.toString() + "\n" + relativePath;
    }

    private String[] archiveMimeTypes() {
        return new String[] {
                "application/zip",
                "application/x-zip-compressed",
                "application/x-7z-compressed",
                "application/vnd.rar",
                "application/x-rar-compressed",
                "application/x-lha",
                "application/x-lzh-compressed",
                "application/x-lzh",
                "application/x-tar",
                "application/gzip",
                "application/x-gzip",
                "application/x-bzip2",
                "application/x-xz",
                "application/zstd",
                "application/x-zstd"
        };
    }

    private boolean isSupportedArchiveMimeType(String mimeType) {
        if (mimeType == null) {
            return false;
        }
        String lower = mimeType.toLowerCase(Locale.US);
        for (String archiveMimeType : archiveMimeTypes()) {
            if (lower.equals(archiveMimeType)) {
                return true;
            }
        }
        return false;
    }

    private boolean isSupportedArchiveFileName(String displayName) {
        if (displayName == null) {
            return false;
        }
        String lower = displayName.toLowerCase(Locale.US);
        String[] archiveExtensions = new String[] {
                ".tar.bz2", ".tar.gz", ".tar.xz", ".tar.zst", ".tbz2",
                ".tgz", ".txz", ".tzst", ".zip", ".zipx", ".cbz", ".7z",
                ".cb7", ".rar", ".cbr", ".lzh", ".lha", ".tar", ".gz",
                ".bz2", ".xz", ".zst"
        };
        for (String extension : archiveExtensions) {
            if (lower.endsWith(extension)) {
                return true;
            }
        }
        return false;
    }

    private boolean isSupportedArchiveUri(Uri uri, String displayName) {
        if (isSupportedArchiveFileName(displayName)) {
            return true;
        }
        try {
            return isSupportedArchiveMimeType(getContentResolver().getType(uri));
        } catch (Exception ignored) {
            return false;
        }
    }

    private void handleArchiveImportIntent(Intent intent) {
        Uri archiveUri = archiveUriFromIntent(intent);
        if (archiveUri == null) {
            return;
        }
        String displayName = displayNameForUri(archiveUri);
        if (!isSupportedArchiveUri(archiveUri, displayName)) {
            startPendingImportCopy(archiveUri, displayName, false,
                    "Selected file is not a supported archive.");
            return;
        }
        startPendingImportCopy(archiveUri, displayName, false, "", false, intent.getFlags());
    }

    private String startPendingImportCopy(Uri importUri, String displayName,
                                          boolean isTree, String error) {
        return startPendingImportCopy(importUri, displayName, isTree, error, false);
    }

    private String startPendingImportCopy(Uri importUri, String displayName,
                                          boolean isTree, String error, boolean moveSource) {
        return startPendingImportCopy(importUri, displayName, isTree, error, moveSource, 0);
    }

    private String startPendingImportCopy(Uri importUri, String displayName,
                                          boolean isTree, String error, boolean moveSource, int grantFlags) {
        synchronized (pendingArchiveImportLock) {
            if (pendingArchiveImportsDestroyed) {
                return ERROR_PREFIX + "Chart import cancelled.";
            }
            pendingArchiveImportRequests.addLast(
                    new PendingImportRequest(importUri, displayName, isTree, error, moveSource, grantFlags));
            startNextPendingImportCopyLocked();
        }
        return PENDING_IMPORT_RESULT;
    }

    private void startNextPendingImportCopyLocked() {
        if (pendingArchiveImportsDestroyed || pendingArchiveImportCopyRunning ||
                pendingArchiveImportRequests.isEmpty()) {
            return;
        }
        PendingImportRequest request = pendingArchiveImportRequests.removeFirst();
        pendingArchiveImportCopyRunning = true;
        activePendingImportRequest = request;
        pendingArchiveImportWorker = new Thread(() -> {
            String path = "";
            String error = "";
            String retainedError = "";
            String archiveUri = "";
            boolean newGrant = false;
            try {
                while (true) {
                    int started;
                    synchronized (pendingArchiveImportLock) {
                        if (pendingArchiveImportsDestroyed) {
                            throw new IOException("Chart import cancelled.");
                        }
                        started = nativeBeginChartImport(request.token, request.isTree, request.moveSource);
                    }
                    if (started < 0) {
                        throw new IOException("Chart import cancelled.");
                    }
                    if (started > 0) {
                        break;
                    }
                    Thread.sleep(20);
                }
                if (!request.error.isEmpty()) {
                    throw new IOException(request.error);
                }
                ChartImportCopyControl control = new ChartImportCopyControl(
                        () -> nativeChartImportCopyState(request.token),
                        () -> pendingArchiveImportsDestroyed);
                control.checkpoint();
                if (request.isTree) {
                    File output = uniqueDirectory(documentsBmsDirectory(), sanitizeFileName(request.displayName));
                    ChartFolderImport.Result copied = copyTreeUriToBmsFolder(request.uri, output,
                            request.moveSource, control, importProgress(request.token));
                    if (copied.retainedOutput) {
                        path = output.getAbsolutePath();
                        if (!copied.complete) retainedError = copied.error;
                    } else if (!copied.complete) {
                        throw new IOException(copied.error);
                    }
                } else {
                    ChartArchiveImport.Result archive = prepareArchiveImport(request, control);
                    path = archive.path;
                    archiveUri = archive.uri;
                    newGrant = archive.newGrant;
                }
            } catch (Exception e) {
                error = e.getMessage() == null ? "Could not import charts." : e.getMessage();
            }
            boolean accepted;
            synchronized (pendingArchiveImportLock) {
                if (pendingArchiveImportsDestroyed && !(request.moveSource && !path.isEmpty())) {
                    error = "Chart import cancelled.";
                }
                accepted = nativeFinishChartImport(request.token, request.isTree, path, error, retainedError,
                        archiveUri, newGrant);
            }
            if ((!accepted || !error.isEmpty()) && !path.isEmpty() && !request.moveSource) {
                discardArchiveImport(path, newGrant ? archiveUri : "");
            }
            synchronized (pendingArchiveImportLock) {
                pendingArchiveImportCopyRunning = false;
                pendingArchiveImportWorker = null;
                activePendingImportRequest = null;
                startNextPendingImportCopyLocked();
            }
        }, request.isTree ? "AsoBMaShowFolderImport"
                : "AsoBMaShowArchiveImport");
        pendingArchiveImportWorker.start();
    }

    private File directArchiveFile(Uri uri) {
        try {
            if (ContentResolver.SCHEME_FILE.equals(uri.getScheme())) {
                File file = new File(uri.getPath()).getCanonicalFile();
                return file.isFile() && file.canRead() ? file : null;
            }
            if (AsoBMaShowDocumentsProvider.AUTHORITY.equals(uri.getAuthority())) {
                File file = AsoBMaShowDocumentsProvider.initializeDocuments(this)
                        .resolve(DocumentsContract.getDocumentId(uri));
                return file.isFile() && file.canRead() ? file : null;
            }
            if (!"com.android.externalstorage.documents".equals(uri.getAuthority())) return null;
            String id = DocumentsContract.getDocumentId(uri);
            int separator = id.indexOf(':');
            if (separator < 1) return null;
            String volumeId = id.substring(0, separator);
            File root = null;
            if ("primary".equalsIgnoreCase(volumeId)) {
                root = Environment.getExternalStorageDirectory();
            } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                android.os.storage.StorageManager storage = getSystemService(android.os.storage.StorageManager.class);
                if (storage != null) for (android.os.storage.StorageVolume volume : storage.getStorageVolumes()) {
                    if (volumeId.equalsIgnoreCase(volume.getUuid())) { root = volume.getDirectory(); break; }
                }
            }
            File file = ArchiveDirectPath.resolve(root, id.substring(separator + 1));
            if (file == null) return null;
            if (hasManageExternalStorageAccess()) return file;
            // Scoped app storage is also durable without acquiring a URI grant.
            for (File owned : getExternalFilesDirs(null)) if (ArchiveDirectPath.within(owned, file)) return file;
        } catch (Exception ignored) { }
        return null;
    }

    public int openArchiveFileDescriptor(String uri, String unused) {
        File direct = directArchiveFile(Uri.parse(uri));
        if (direct != null) {
            try (ParcelFileDescriptor descriptor = ParcelFileDescriptor.open(direct, ParcelFileDescriptor.MODE_READ_ONLY)) {
                return descriptor.detachFd();
            } catch (Exception ignored) {
                // Permissions or mounts may change between resolution and open.
            }
        }
        try (ParcelFileDescriptor descriptor = getContentResolver().openFileDescriptor(Uri.parse(uri), "r")) {
            return descriptor == null ? -1 : descriptor.detachFd();
        } catch (Exception error) {
            return -1;
        }
    }

    private ArchivePermissionOwnership.Store archivePermissionStore() {
        android.content.SharedPreferences preferences = getSharedPreferences("archive-permissions", MODE_PRIVATE);
        return new ArchivePermissionOwnership.Store() {
            public java.util.Set<String> read() {
                return preferences.getStringSet("owned", java.util.Collections.emptySet());
            }
            public boolean write(java.util.Set<String> uris) {
                return preferences.edit().putStringSet("owned", uris).commit();
            }
        };
    }

    public String releaseArchivePermission(String uri) {
        return ArchivePermissionOwnership.release(archivePermissionStore(), uri,
                () -> getContentResolver().releasePersistableUriPermission(Uri.parse(uri), Intent.FLAG_GRANT_READ_URI_PERMISSION))
                ? SUCCESS_RESULT : ERROR_PREFIX + "Could not release archive access.";
    }

    private boolean hasPersistedReadPermission(Uri uri) {
        for (android.content.UriPermission permission : getContentResolver().getPersistedUriPermissions()) {
            if (permission.isReadPermission() && uri.equals(permission.getUri())) return true;
        }
        return false;
    }

    private void discardArchiveImport(String path, String newlyGrantedUri) {
        if (path.startsWith("@androidarchive@/")) nativeDiscardArchiveImport(path, newlyGrantedUri);
        else deleteRecursively(new File(path));
    }

    private ChartArchiveImport.Result prepareArchiveImport(PendingImportRequest request,
                                                           ChartImportCopyControl control) throws Exception {
        return ChartArchiveImport.run(new ChartArchiveImport.Backend() {
            public String referencePath() {
                return "@androidarchive@/" + request.token + "/" + sanitizeFileName(request.displayName);
            }
            public String uri() { return request.uri.toString(); }
            public String inspect(String path, String uri) {
                return nativeInspectArchiveImport(request.token, path, uri);
            }
            public String stage() throws Exception {
                return copyArchiveUriToInternalStorage(request.uri, request.displayName, control);
            }
            public boolean hasPermission() {
                return directArchiveFile(request.uri) != null || hasPersistedReadPermission(request.uri);
            }
            public boolean canPersist() {
                int required = Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION;
                return (request.grantFlags & required) == required;
            }
            public boolean persist() {
                try {
                    getContentResolver().takePersistableUriPermission(request.uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    if (!hasPermission()) return false;
                    if (ArchivePermissionOwnership.record(archivePermissionStore(), uri())) return true;
                    getContentResolver().releasePersistableUriPermission(request.uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                    return false;
                } catch (Exception error) { return false; }
            }
            public int choose(String kind, boolean direct) throws Exception {
                return chooseArchiveImport(kind, direct, control);
            }
            public void checkpoint() throws Exception { control.checkpoint(); }
            public void discard(String path, String newlyGrantedUri) { discardArchiveImport(path, newlyGrantedUri); }
        });
    }

    private int chooseArchiveImport(String kind, boolean direct, ChartImportCopyControl control) throws Exception {
        CountDownLatch choiceReady = new CountDownLatch(1);
        AtomicInteger choice = new AtomicInteger(ChartArchiveImport.CANCEL);
        AtomicReference<AlertDialog> dialog = new AtomicReference<>();
        runOnUiThread(() -> {
            if (pendingArchiveImportsDestroyed || choiceReady.getCount() == 0) {
                choiceReady.countDown();
                return;
            }
            try {
                String message = kind.equals("solid") ? "import.archive.solid"
                        : direct ? "import.archive.non_solid" : "import.archive.extract_only";
                AlertDialog.Builder builder = new AlertDialog.Builder(this)
                        .setTitle(nativeArchiveImportText("import.archive.title"))
                        .setMessage(nativeArchiveImportText(message))
                        .setNegativeButton(nativeArchiveImportText("import.archive.cancel"), (d, which) -> choiceReady.countDown())
                        .setOnCancelListener(d -> choiceReady.countDown());
                if (direct) {
                    builder.setPositiveButton(nativeArchiveImportText("import.archive.use"), (d, which) -> {
                        choice.set(ChartArchiveImport.USE_ARCHIVE);
                        choiceReady.countDown();
                    });
                    builder.setNeutralButton(nativeArchiveImportText("import.archive.extract"), (d, which) -> {
                        choice.set(ChartArchiveImport.EXTRACT);
                        choiceReady.countDown();
                    });
                } else {
                    builder.setPositiveButton(nativeArchiveImportText("import.archive.extract"), (d, which) -> {
                        choice.set(ChartArchiveImport.EXTRACT);
                        choiceReady.countDown();
                    });
                }
                dialog.set(builder.show());
            } catch (Exception error) {
                choiceReady.countDown();
            }
        });
        try {
            while (!choiceReady.await(100, TimeUnit.MILLISECONDS)) control.checkpoint();
            control.checkpoint();
            return choice.get();
        } finally {
            choiceReady.countDown();
            runOnUiThread(() -> {
                AlertDialog active = dialog.get();
                if (active != null) active.dismiss();
            });
        }
    }

    private void cancelPendingChartImports() {
        synchronized (pendingArchiveImportLock) {
            pendingArchiveImportsDestroyed = true;
            pendingArchiveImportRequests.clear();
            if (activePendingImportRequest != null) {
                nativeFinishChartImport(activePendingImportRequest.token,
                        activePendingImportRequest.isTree, "", "Chart import cancelled.", "", "", false);
            }
            if (pendingArchiveImportWorker != null) {
                pendingArchiveImportWorker.interrupt();
            }
        }
        archivePickerUri.set(null);
        archivePickerError.set("Chart import cancelled.");
        finishArchivePicker();
    }

    private Uri archiveUriFromIntent(Intent intent) {
        if (intent == null) {
            return null;
        }
        String action = intent.getAction();
        if (Intent.ACTION_VIEW.equals(action)) {
            return intent.getData();
        }
        if (Intent.ACTION_SEND.equals(action)) {
            Object stream = intent.getParcelableExtra(Intent.EXTRA_STREAM);
            return stream instanceof Uri ? (Uri) stream : null;
        }
        return null;
    }

    private String displayNameForUri(Uri uri) {
        if (uri == null) {
            return "imported-archive";
        }
        if (ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())) {
            try (Cursor cursor = getContentResolver().query(
                    uri, new String[] { OpenableColumns.DISPLAY_NAME },
                    null, null, null)) {
                if (cursor != null && cursor.moveToFirst()) {
                    int column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                    if (column >= 0) {
                        String name = cursor.getString(column);
                        if (name != null && !name.isEmpty()) {
                            return name;
                        }
                    }
                }
            } catch (Exception ignored) {
            }
        }
        String last = uri.getLastPathSegment();
        return last == null || last.isEmpty() ? "imported-archive" : last;
    }

    private String copyArchiveUriToInternalStorage(Uri uri, String displayName,
                                                   ChartImportCopyControl control) throws Exception {
        control.checkpoint();
        File directory = new File(getFilesDir(), "archive_imports/inbox");
        if (!directory.isDirectory() && !directory.mkdirs()) {
            throw new Exception("Could not create archive import folder.");
        }
        String safeName = sanitizeFileName(displayName);
        File output = uniqueFile(directory, safeName);
        try (InputStream input = getContentResolver().openInputStream(uri);
             FileOutputStream outputStream = new FileOutputStream(output)) {
            if (input == null) {
                throw new Exception("Could not open archive import.");
            }
            control.copyArchive(input, outputStream, directory::getUsableSpace);
        } catch (Exception error) {
            deleteRecursively(output);
            throw error;
        }
        return output.getAbsolutePath();
    }

    private File documentsBmsDirectory() throws IOException {
        DocumentsPathPolicy policy = AsoBMaShowDocumentsProvider.initializeDocuments(this);
        return policy.child(policy.resolve(DocumentsPathPolicy.ROOT_DOCUMENT_ID), "BMS");
    }

    private ChartFolderImport.Progress importProgress(String token) {
        return new ChartFolderImport.Progress() {
            long lastPublished = -1;
            ChartFolderImport.Phase lastPhase;
            @Override public void update(int files, int totalFiles, long bytes, long totalBytes,
                                         String name, ChartFolderImport.Phase phase) {
                long now = SystemClock.elapsedRealtime();
                if (phase != lastPhase || lastPublished < 0 || now - lastPublished >= 100
                        || (phase == ChartFolderImport.Phase.COPYING && files == totalFiles)) {
                    nativeChartImportProgress(token, files, totalFiles, bytes, totalBytes, name, phase.ordinal());
                    lastPublished = now;
                    lastPhase = phase;
                }
            }
        };
    }

    private ChartFolderImport.Result copyTreeUriToBmsFolder(Uri treeUri, File output,
            boolean moveSource, ChartImportCopyControl control, ChartFolderImport.Progress progress) throws IOException {
        if (AsoBMaShowDocumentsProvider.AUTHORITY.equals(treeUri.getAuthority())) {
            throw new IOException("This folder is already in AsoBMaShow. Place charts in its BMS folder instead.");
        }
        control.checkpoint();
        DocumentsPathPolicy policy = AsoBMaShowDocumentsProvider.initializeDocuments(this);
        File documents = policy.resolve(DocumentsPathPolicy.ROOT_DOCUMENT_ID);
        File directory = policy.child(documents, "BMS");
        if (!directory.isDirectory() && !directory.mkdirs()) {
            throw new IOException("Could not create BMS import folder.");
        }
        if (moveSource) {
            // Persist newly initialized Documents/BMS ancestors before any
            // source can be removed. The transfer syncs its own output tree.
            ChartFolderImport.syncDirectory(documents);
            ChartFolderImport.syncDirectory(documents.getParentFile());
        }
        policy.documentId(output);
        // Older system pickers can expose an ancestor of the app's destination.
        String directSource = storagePathForTree(treeUri);
        if (!directSource.isEmpty() && output.getCanonicalFile().toPath()
                .startsWith(new File(directSource).getCanonicalFile().toPath())) {
            throw new IOException("The selected source contains the BMS import destination.");
        }
        // Reserve before creation so no Files client can hold a writable descriptor
        // to any destination inode. Keep the lease through cleanup and partial moves.
        try (DocumentsMutationGuard.Reservation reservation = DocumentsMutationGuard.reserveNewDestination(output)) {
            return ChartFolderImport.run(new SafChartFolderSource(getContentResolver(), treeUri, control),
                    reservation.canonicalOutput, moveSource, control, progress,
                    () -> AsoBMaShowDocumentsProvider.changes(this).changed(SystemClock.elapsedRealtime()),
                    AsoBMaShowDocumentsProvider.DOCUMENT_MUTATION_LOCK);
        }
    }

    private File uniqueFile(File directory, String fileName) {
        File candidate = new File(directory, fileName);
        if (!candidate.exists()) {
            return candidate;
        }
        String base = fileName;
        String extension = "";
        int dot = fileName.lastIndexOf('.');
        if (dot > 0) {
            base = fileName.substring(0, dot);
            extension = fileName.substring(dot);
        }
        for (int i = 2; i < 10000; i++) {
            candidate = new File(directory, base + " " + i + extension);
            if (!candidate.exists()) {
                return candidate;
            }
        }
        return new File(directory, base + " " + System.currentTimeMillis() + extension);
    }

    private File uniqueDirectory(File directory, String name) {
        File candidate = new File(directory, name);
        if (!candidate.exists()) {
            return candidate;
        }
        for (int i = 2; i < 10000; i++) {
            candidate = new File(directory, name + " " + i);
            if (!candidate.exists()) {
                return candidate;
            }
        }
        return new File(directory, name + " " + System.currentTimeMillis());
    }

    private void deleteRecursively(File file) {
        if (file == null || !file.exists()) {
            return;
        }
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children != null) {
                for (File child : children) {
                    deleteRecursively(child);
                }
            }
        }
        file.delete();
    }

    private String sanitizeFileName(String name) {
        if (name == null || name.isEmpty()) {
            name = "imported-archive";
        }
        String sanitized = name.replace('/', '_').replace('\\', '_').replace('\0', '_');
        while (sanitized.startsWith(".")) {
            sanitized = sanitized.substring(1);
        }
        return sanitized.isEmpty() ? "imported-archive" : sanitized;
    }
}
