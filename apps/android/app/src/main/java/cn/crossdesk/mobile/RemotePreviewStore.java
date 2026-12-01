package cn.crossdesk.mobile;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.Handler;
import android.os.Looper;
import android.util.AtomicFile;
import org.json.JSONArray;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.*;
import java.util.concurrent.*;
import java.util.function.Consumer;

/** Process-wide, serialized preview I/O. Clears invalidate even captures not yet queued for saving. */
final class RemotePreviewStore {
    static final String OPTION="saveRemotePreviews";
    static final String WALLPAPER_OPTION="showDeviceWallpaper";
    private static final String SCREENSHOT_SUFFIX=".jpg", WALLPAPER_SUFFIX=".wallpaper.jpg";
    static final int WIDTH=640,HEIGHT=360;
    private static RemotePreviewStore instance;
    static synchronized RemotePreviewStore get(Context context){
        if(instance==null){
            Context app=context.getApplicationContext();
            instance=new RemotePreviewStore(new File(app.getNoBackupFilesDir(),"RecentConnectionThumbnails"),
                app.getSharedPreferences("settings",Context.MODE_PRIVATE),app.getSharedPreferences("remote-previews",Context.MODE_PRIVATE));
            instance.enforceConsent();
        }
        return instance;
    }
    static final class Capture {
        final String key;
        final long generation, version;
        final boolean wallpaper;
        private Capture(String key, long generation, long version, boolean wallpaper) {
            this.key = key;
            this.generation = generation;
            this.version = version;
            this.wallpaper = wallpaper;
        }
    }
    final File directory;
    final ExecutorService io=Executors.newSingleThreadExecutor(r->new Thread(r,"CrossDesk previews"));
    private final Handler main=new Handler(Looper.getMainLooper());
    private final SharedPreferences options,index;
    private static final class Cache {
        final String indexKey, suffix;
        final Set<String> files = new HashSet<>();
        final Map<String, Long> versions = new HashMap<>();
        long generation;
        boolean cleaning;
        Cache(String indexKey, String suffix) { this.indexKey = indexKey; this.suffix = suffix; }
    }
    private final Cache screenshots = new Cache("files", SCREENSHOT_SUFFIX);
    private final Cache wallpapers = new Cache("wallpapers", WALLPAPER_SUFFIX);
    private final Set<Runnable> listeners=new CopyOnWriteArraySet<>();
    volatile boolean cleaning;
    volatile String cleanupError="";
    RemotePreviewStore(File directory,SharedPreferences options,SharedPreferences index){
        this.directory=directory;this.options=options;this.index=index;
        for (Cache cache : Arrays.asList(screenshots, wallpapers)) {
            for (String key : index.getStringSet(cache.indexKey, Collections.emptySet()))
                if (key.matches("[a-f0-9]{64}")) cache.files.add(key);
        }
        // Older releases stored both kinds under the screenshot index.
        for (String key : screenshots.files)
            if (new File(directory, key + WALLPAPER_SUFFIX).isFile()) wallpapers.files.add(key);
    }
    boolean enabled(){return options.getBoolean("networkConsent",false)&&options.getBoolean(OPTION,false);}
    boolean wallpaperEnabled(){return options.getBoolean("networkConsent",false)&&options.getBoolean(WALLPAPER_OPTION,true);}
    boolean hasImagesEnabled(){return enabled() || wallpaperEnabled();}
    void addListener(Runnable listener){listeners.add(listener);}
    void removeListener(Runnable listener){listeners.remove(listener);}
    private void changed(){main.post(()->{for(Runnable listener:listeners)listener.run();});}
    synchronized void enforceConsent(){
        if (!options.getBoolean("networkConsent",false)) {
            options.edit().putBoolean(OPTION,false).apply();
            if (!screenshots.cleaning) clearCache(screenshots);
            if (!wallpapers.cleaning) clearCache(wallpapers);
            return;
        }
        if (!enabled() && !screenshots.cleaning) clearCache(screenshots);
        if (!wallpaperEnabled() && !wallpapers.cleaning) clearCache(wallpapers);
    }
    synchronized void setEnabled(boolean enabled){
        options.edit().putBoolean(OPTION,enabled&&options.getBoolean("networkConsent",false)).apply();
        if(!enabled()) clearCache(screenshots); else changed();
    }
    synchronized void setWallpaperEnabled(boolean enabled) {
        options.edit().putBoolean(WALLPAPER_OPTION,enabled).apply();
        if (!wallpaperEnabled()) clearCache(wallpapers); else changed();
    }
    synchronized Capture begin(String server,String id){return begin(server,id,false);}
    synchronized Capture beginWallpaper(String server,String id){return begin(server,id,true);}
    private Capture begin(String server, String id, boolean wallpaper) {
        Cache cache = wallpaper ? wallpapers : screenshots;
        if (!(wallpaper ? wallpaperEnabled() : enabled()) || cache.cleaning || id.isEmpty()) return null;
        String key = key(server,id);
        long version = cache.versions.getOrDefault(key,0L)+1;
        cache.versions.put(key,version);
        return new Capture(key,cache.generation,version,wallpaper);
    }
    synchronized boolean current(Capture capture){
        if (capture == null) return false;
        Cache cache = capture.wallpaper ? wallpapers : screenshots;
        return (capture.wallpaper ? wallpaperEnabled() : enabled()) && !cache.cleaning &&
            capture.generation==cache.generation && capture.version==cache.versions.getOrDefault(capture.key,0L);
    }
    private boolean persistIndex(Cache cache) {
        var edit = index.edit();
        if (cache.files.isEmpty()) edit.remove(cache.indexKey);
        else edit.putStringSet(cache.indexKey,new HashSet<>(cache.files));
        return edit.commit();
    }
    private void recordImage(Cache cache, String key) {
        if (!cache.files.add(key)) return;
        if (!persistIndex(cache)) cache.files.remove(key);
    }
    /** Takes ownership of the small bitmap; JPEG compression and writes never run on the UI thread. */
    void save(Capture capture,Bitmap bitmap){
        io.execute(()->{
            boolean saved=false;
            try{
                if(current(capture)&&!capture.wallpaper&&bitmap.getWidth()==WIDTH&&bitmap.getHeight()==HEIGHT){
                    ByteArrayOutputStream encoded=new ByteArrayOutputStream();
                    if(bitmap.compress(Bitmap.CompressFormat.JPEG,78,encoded))
                        saved=write(capture.key+".jpg",encoded.toByteArray());
                }
            }finally{bitmap.recycle();}
            synchronized(this){
                if(!saved||!current(capture))return;
                recordImage(screenshots,capture.key);
            }
            changed();
        });
    }
    void saveWallpaper(Capture capture, String encoded) {
        io.execute(() -> {
            if (!current(capture) || !capture.wallpaper || encoded.length() > 43692) return;
            final byte[] jpeg;
            try { jpeg = android.util.Base64.decode(encoded, android.util.Base64.NO_WRAP); }
            catch (IllegalArgumentException error) { return; }
            Bitmap decoded = decodeWallpaper(jpeg);
            if (decoded == null) return;
            decoded.recycle();
            synchronized (this) {
                if (!current(capture) || !write(capture.key+".wallpaper.jpg", jpeg)) return;
                recordImage(wallpapers,capture.key);
            }
            changed();
        });
    }
    private static Bitmap decodeWallpaper(byte[] jpeg) {
        if (jpeg.length < 4 || jpeg.length > 32*1024 || (jpeg[0]&255) != 255 ||
            (jpeg[1]&255) != 216 || (jpeg[jpeg.length-2]&255) != 255 || (jpeg[jpeg.length-1]&255) != 217)
            return null;
        BitmapFactory.Options bounds = new BitmapFactory.Options();
        bounds.inJustDecodeBounds = true;
        BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length, bounds);
        if (!"image/jpeg".equals(bounds.outMimeType) || bounds.outWidth <= 0 || bounds.outWidth > 960 ||
            bounds.outHeight <= 0 || bounds.outHeight > 960) return null;
        return BitmapFactory.decodeByteArray(jpeg, 0, jpeg.length);
    }
    private boolean write(String name,byte[] bytes){
        AtomicFile file=new AtomicFile(new File(directory,name));FileOutputStream output=null;
        try{
            if(!directory.isDirectory()&&!directory.mkdirs())return false;
            output=file.startWrite();output.write(bytes);
            output.getFD().sync();file.finishWrite(output);output=null;
            return Arrays.equals(bytes,file.readFully());
        }catch(IOException|RuntimeException error){if(output!=null)file.failWrite(output);return false;}
    }
    private Capture readToken(Cache cache, String key, boolean wallpaper) {
        if (!cache.files.contains(key)) return null;
        Capture read = new Capture(key,cache.generation,cache.versions.getOrDefault(key,0L),wallpaper);
        return current(read) ? read : null;
    }
    void load(String server,String id,Consumer<Bitmap> receive){
        final Capture wallpaper, screenshot;
        synchronized (this) {
            String key = key(server,id);
            wallpaper = readToken(wallpapers,key,true);
            screenshot = readToken(screenshots,key,false);
        }
        if (wallpaper == null && screenshot == null) {main.post(()->receive.accept(null));return;}
        io.execute(() -> {
            Bitmap bitmap = current(wallpaper) ? readWallpaper(wallpaper.key) : null;
            final Capture source = bitmap != null ? wallpaper : screenshot;
            if (bitmap == null && current(screenshot)) bitmap = readScreenshot(screenshot.key);
            final Bitmap image = bitmap;
            main.post(() -> {
                if (image != null && current(source)) receive.accept(image);
                else {
                    if (image != null) image.recycle();
                    receive.accept(null);
                }
            });
        });
    }
    private Bitmap readWallpaper(String key) {
        File file = new File(directory,key+WALLPAPER_SUFFIX);
        try {
            return file.isFile() && file.length() <= 32*1024
                    ? decodeWallpaper(new AtomicFile(file).readFully()) : null;
        } catch (IOException ignored) { return null; }
    }
    private Bitmap readScreenshot(String key) {
        File file = new File(directory,key+SCREENSHOT_SUFFIX);
        if (!file.isFile() || file.length() > 2*1024*1024) return null;
        BitmapFactory.Options bounds = new BitmapFactory.Options();
        bounds.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(file.getAbsolutePath(),bounds);
        return bounds.outWidth == WIDTH && bounds.outHeight == HEIGHT
                ? BitmapFactory.decodeFile(file.getAbsolutePath()) : null;
    }
    synchronized void remove(String server,String id){
        String key=key(server,id);
        for (Cache cache : Arrays.asList(screenshots, wallpapers)) {
            cache.versions.put(key,cache.versions.getOrDefault(key,0L)+1);
            cache.files.remove(key);
        }
        io.execute(()->{
            boolean removed = true;
            for (Cache cache : Arrays.asList(screenshots, wallpapers)) {
                File file = new File(directory,key+cache.suffix);
                new AtomicFile(file).delete();
                synchronized (this) { removed &= persistIndex(cache) && !file.exists(); }
            }
            if (!removed) cleanupError=L10n.tr("部分预览图未能清除，请重试。");
            changed();
        });
        changed();
    }
    synchronized void clear(){
        clearCache(screenshots);
        clearCache(wallpapers);
        cleanupError="";
    }
    private void clearCache(Cache cache) {
        final long epoch = ++cache.generation;
        cache.files.clear();
        cache.cleaning = true;
        cleaning = true;
        cleanupError = "";
        changed();
        io.execute(() -> {
            boolean success;
            synchronized (this) {
                // Save migrated wallpaper entries before removing the legacy screenshot index.
                success = cache != screenshots || persistIndex(wallpapers);
                if (success) success = persistIndex(cache);
            }
            if (directory.isDirectory()) {
                File[] entries = directory.listFiles((dir, name) -> name.matches(
                        "[a-f0-9]{64}" + java.util.regex.Pattern.quote(cache.suffix) + "(\\.bak|\\.new)?"));
                if (entries == null) success = false;
                else for (File entry : entries) success &= entry.delete() || !entry.exists();
                String[] remaining = directory.list();
                if (remaining != null && remaining.length == 0) directory.delete();
            }
            synchronized (this) {
                if (epoch != cache.generation) return;
                cache.cleaning = false;
                cleaning = screenshots.cleaning || wallpapers.cleaning;
                if (!success) cleanupError=L10n.tr("部分预览图未能清除，请重试。");
            }
            changed();
        });
    }
    private static String key(String server,String id){
        try{
            byte[] bytes=new JSONArray().put(server).put(id).toString().getBytes(StandardCharsets.UTF_8);
            byte[] hash=MessageDigest.getInstance("SHA-256").digest(bytes);StringBuilder key=new StringBuilder();
            for(byte b:hash)key.append(String.format(Locale.ROOT,"%02x",b&255));return key.toString();
        }catch(Exception error){throw new IllegalStateException(error);}
    }
}
