package cn.crossdesk.mobile;

import org.junit.Test;
import static org.junit.Assert.*;

public class VideoSettingsTest {
    private final RemoteVideoSettings.Values first=new RemoteVideoSettings.Values(1,30,2),second=new RemoteVideoSettings.Values(0,60,1);
    private void same(RemoteVideoSettings.Values expected,RemoteVideoSettings.Values actual){assertEquals(expected.quality,actual.quality);assertEquals(expected.frameRate,actual.frameRate);assertEquals(expected.preference,actual.preference);}

    @Test public void acknowledgementCommitsAndRejectionRollsBack(){
        RemoteVideoSettings state=new RemoteVideoSettings(1);state.setSupported(true);long id=state.begin(first);assertTrue(state.pending);same(new RemoteVideoSettings.Values(1,30,1),state.applied);
        state.receive(first,id,true);same(first,state.selection);assertFalse(state.pending);assertFalse(state.failed);state.expire(id);assertFalse(state.failed);
        id=state.begin(second);state.receive(second,id,false);same(first,state.selection);assertTrue(state.failed);state.begin(second);assertFalse(state.failed);
    }

    @Test public void timeoutLateReplyAndCapabilityLoss(){
        RemoteVideoSettings state=new RemoteVideoSettings(1);state.setSupported(true);long id=state.begin(first);state.expire(id);assertTrue(state.failed);same(new RemoteVideoSettings.Values(1,30,1),state.selection);
        state.receive(first,id,true);same(first,state.selection);assertFalse(state.failed);
        id=state.begin(second);state.setSupported(false);state.receive(second,id,true);state.expire(id);same(first,state.selection);assertFalse(state.failed);assertFalse(state.pending);
    }

    @Test public void onlyConfirmedManualSettingsAreSaved() throws Exception {
        java.util.List<RemoteVideoSettings.Values> saved = new java.util.ArrayList<>();
        RemoteVideoSettings state = new RemoteVideoSettings(1);
        RemoteVideoSettings.Values fast = new RemoteVideoSettings.Values(2,120,1);
        state.restore(first, saved::add);
        state.hostInfo(new org.json.JSONObject().put("supports_video_settings", true)
            .put("video_frame_rates", new org.json.JSONArray("[120,90,60,30,90,999]")));
        assertArrayEquals(new int[]{30,60,90,120}, state.frameRates());
        state.receive(first.status(state.begin(state.initialRequest()), true));
        assertTrue(saved.isEmpty());
        long previous = state.begin(fast, RemoteVideoSettings.FRAME_RATE);
        long latest = state.begin(fast, RemoteVideoSettings.QUALITY);
        state.receive(fast.status(previous, true));
        assertTrue(saved.isEmpty());
        state.receive(fast.status(latest, true));
        assertEquals(1, saved.size());
        same(new RemoteVideoSettings.Values(2,120,2), saved.get(0));
        long rejected = state.begin(second, RemoteVideoSettings.FRAME_RATE);
        state.receive(second.status(rejected, false));
        long expired = state.begin(second, RemoteVideoSettings.FRAME_RATE);
        state.expire(expired);
        state.receive(second.status(expired, true));
        assertEquals(1, saved.size());
    }

    @Test public void legacyHostFallbackPreservesSavedHighFrameRate() throws Exception {
        java.util.List<RemoteVideoSettings.Values> saved = new java.util.ArrayList<>();
        RemoteVideoSettings state = new RemoteVideoSettings(1);
        RemoteVideoSettings.Values fast = new RemoteVideoSettings.Values(1,90,2);
        state.restore(fast, saved::add);
        state.hostInfo(new org.json.JSONObject().put("supports_video_settings", true));
        assertArrayEquals(new int[]{30,60}, state.frameRates());
        assertEquals(-1, state.begin(fast, RemoteVideoSettings.FRAME_RATE));
        RemoteVideoSettings.Values fallback = state.initialRequest();
        assertEquals(60, fallback.frameRate);
        state.receive(fallback.status(state.begin(fallback), true));
        assertTrue(saved.isEmpty());
        state.receive(second.status(state.begin(second, RemoteVideoSettings.QUALITY), true));
        assertEquals(1, saved.size());
        same(new RemoteVideoSettings.Values(0,90,2), saved.get(0));
    }
}
