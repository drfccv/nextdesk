package cn.crossdesk.mobile;

import android.content.*;
import android.graphics.*;
import androidx.test.platform.app.InstrumentationRegistry;
import org.junit.*;
import java.io.*;
import java.nio.file.Files;
import java.util.*;
import java.util.concurrent.*;
import static org.junit.Assert.*;

public class RemotePreviewStoreTest {
    private Context context;
    private File root;
    private SharedPreferences options,index;
    private String prefix;
    private RemotePreviewStore store;
    @Before public void setup()throws Exception{
        context=InstrumentationRegistry.getInstrumentation().getTargetContext();prefix="preview-test-"+UUID.randomUUID();
        options=context.getSharedPreferences(prefix,0);index=context.getSharedPreferences(prefix+"-index",0);
        root=Files.createTempDirectory(context.getCacheDir().toPath(),"previews-").toFile();
        store=new RemotePreviewStore(new File(root,"images"),options,index);
    }
    @After public void cleanup()throws Exception{
        store.clear();flush();store.io.shutdown();
        try(var paths=Files.walk(root.toPath())){for(var path:paths.sorted(Comparator.reverseOrder()).toList())Files.delete(path);}
        context.deleteSharedPreferences(prefix);context.deleteSharedPreferences(prefix+"-index");
    }
    private void flush()throws Exception{store.io.submit(()->{}).get(5,TimeUnit.SECONDS);InstrumentationRegistry.getInstrumentation().waitForIdleSync();}
    private void enable(){options.edit().putBoolean("networkConsent",true).commit();store.setEnabled(true);}
    private static Bitmap solid(int color){Bitmap image=Bitmap.createBitmap(640,360,Bitmap.Config.ARGB_8888);image.eraseColor(color);return image;}
    private Bitmap load(String server,String id)throws Exception{
        var result=new java.util.concurrent.atomic.AtomicReference<Bitmap>();var done=new CountDownLatch(1);
        store.load(server,id,image->{result.set(image);done.countDown();});assertTrue(done.await(5,TimeUnit.SECONDS));return result.get();
    }
    @Test public void offByDefaultAndConsentCannotBeBypassed()throws Exception{
        assertFalse(store.enabled());assertNull(store.begin("server","1"));store.setEnabled(true);flush();assertFalse(store.enabled());
        options.edit().putBoolean("networkConsent",true).commit();assertFalse(store.enabled());
        enable();assertNotNull(store.begin("server","1"));
        options.edit().putBoolean("networkConsent",false).commit();store.enforceConsent();flush();
        assertFalse(options.getBoolean(RemotePreviewStore.OPTION,true));assertNull(store.begin("server","1"));
    }
    @Test public void jpegPersistsAcrossStoreRecreationAndRemainsServerScoped()throws Exception{
        enable();var capture=store.begin("server:1","123456789");store.save(capture,solid(Color.GREEN));flush();
        assertTrue(new File(store.directory,capture.key+".jpg").isFile());
        assertNull(load("server:2","123456789"));assertNull(load("server:1","other"));
        store.io.shutdown();store=new RemotePreviewStore(store.directory,options,index);
        Bitmap loaded=load("server:1","123456789");assertNotNull(loaded);assertEquals(640,loaded.getWidth());assertEquals(360,loaded.getHeight());assertTrue(Color.green(loaded.getPixel(320,180))>240);loaded.recycle();
    }

    private static String encodedWallpaper() {
        Bitmap original = solid(Color.RED);
        var jpeg = new ByteArrayOutputStream();
        assertTrue(original.compress(Bitmap.CompressFormat.JPEG, 80, jpeg));
        original.recycle();
        return android.util.Base64.encodeToString(jpeg.toByteArray(), android.util.Base64.NO_WRAP);
    }

    @Test public void wallpaperWorksWithScreenshotsOffAndRemainsServerScoped() throws Exception {
        assertNull(store.beginWallpaper("server", "1"));
        options.edit().putBoolean("networkConsent", true).commit();
        assertNull(store.begin("server", "1"));
        var wallpaper = store.beginWallpaper("server", "1");
        String encoded = encodedWallpaper();
        store.saveWallpaper(wallpaper, encoded);
        flush();
        assertNull(load("other-server", "1"));
        Bitmap loaded = load("server", "1");
        assertNotNull(loaded);
        assertTrue(Color.red(loaded.getPixel(320, 180)) > 240);
        loaded.recycle();

        options.edit().putBoolean("networkConsent", false).commit();
        store.enforceConsent();
        store.saveWallpaper(wallpaper, encoded);
        flush();
        assertNull(load("server", "1"));
        assertFalse(new File(store.directory, wallpaper.key + ".wallpaper.jpg").exists());
    }

    @Test public void wallpaperWinsOverScreenshotAndEachSwitchClearsOnlyItsOwnImages() throws Exception {
        enable();
        var screenshot = store.begin("server", "1");
        var wallpaper = store.beginWallpaper("server", "1");
        store.saveWallpaper(wallpaper, encodedWallpaper());
        store.save(screenshot, solid(Color.BLUE));
        flush();
        Bitmap loaded = load("server", "1");
        assertNotNull(loaded);
        assertTrue(Color.red(loaded.getPixel(320, 180)) > 240);
        loaded.recycle();

        store.setWallpaperEnabled(false);
        store.saveWallpaper(wallpaper, encodedWallpaper());
        flush();
        loaded = load("server", "1");
        assertNotNull(loaded);
        assertTrue(Color.blue(loaded.getPixel(320, 180)) > 240);
        loaded.recycle();
        assertFalse(new File(store.directory, wallpaper.key + ".wallpaper.jpg").exists());

        store.setWallpaperEnabled(true);
        store.saveWallpaper(store.beginWallpaper("server", "1"), encodedWallpaper());
        store.setEnabled(false);
        flush();
        loaded = load("server", "1");
        assertNotNull(loaded);
        assertTrue(Color.red(loaded.getPixel(320, 180)) > 240);
        loaded.recycle();
        assertFalse(new File(store.directory, screenshot.key + ".jpg").exists());
        store.remove("server", "1");
        flush();
        assertNull(load("server", "1"));
    }

    @Test public void oldWallpaperSurvivesClearingTheLegacyScreenshotIndex() throws Exception {
        enable();
        var wallpaper = store.beginWallpaper("server", "1");
        store.saveWallpaper(wallpaper, encodedWallpaper());
        flush();
        index.edit().remove("wallpapers").putStringSet("files", Collections.singleton(wallpaper.key)).commit();
        store.io.shutdown();
        store = new RemotePreviewStore(store.directory, options, index);
        store.setEnabled(false);
        flush();
        store.io.shutdown();
        store = new RemotePreviewStore(store.directory, options, index);
        Bitmap loaded = load("server", "1");
        assertNotNull(loaded);
        loaded.recycle();
    }

    @Test public void disablingDeletesFilesAndInvalidatesInFlightCapture()throws Exception{
        enable();var capture=store.begin("server","1");store.save(capture,solid(Color.BLUE));flush();
        store.setEnabled(false);store.save(capture,solid(Color.RED));flush();
        assertFalse(store.enabled());assertFalse(store.directory.exists());assertTrue(index.getAll().isEmpty());assertNull(load("server","1"));
        store.setEnabled(true);assertNull(load("server","1"));
    }

}
