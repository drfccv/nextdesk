package cn.crossdesk.mobile;

import org.json.JSONObject;
import java.util.function.Consumer;

/** Same request/acknowledgement and rollback rules as the iOS controller. */
final class RemoteVideoSettings {
    static String[] preferences(){return new String[]{L10n.tr("帧率优先"),L10n.tr("画质优先"),L10n.tr("平衡")};}
    static String[] details(){return new String[]{
        L10n.tr("优先保持画面流畅，带宽或编码压力较大时会更积极地降低分辨率。"),
        L10n.tr("始终保持较高分辨率，带宽不足时通过降低帧率来保证画面清晰度。"),
        L10n.tr("兼顾清晰度和流畅度，只在持续压力下逐步降低分辨率。")};}
    static final int QUALITY = 1, FRAME_RATE = 2, PREFERENCE = 4;

    private static boolean validFrameRate(long rate) {
        return rate == 30 || rate == 60 || rate == 90 || rate == 120;
    }

    static final class Values {
        final int quality,frameRate,preference;
        Values(int quality,int frameRate,int preference){this.quality=quality;this.frameRate=frameRate;this.preference=preference;}
        boolean valid(){return quality>=0&&quality<=2&&validFrameRate(frameRate)&&preference>=0&&preference<=2;}
        JSONObject status(long requestId,boolean accepted){
            try{return new JSONObject().put("type",12).put("video_settings",new JSONObject().put("quality",quality).put("frame_rate",frameRate).put("preference",preference).put("request_id",requestId).put("accepted",accepted));}
            catch(org.json.JSONException impossible){throw new IllegalStateException(impossible);}
        }
    }
    boolean supported, pending, failed;
    private int[] rates = {30, 60};
    private Values saved;
    private Consumer<Values> persist;
    private int pendingFields;
    Values selection,applied;
    long requestId,appliedRequestId;
    RemoteVideoSettings(int preference){this(preference,1920);}
    RemoteVideoSettings(int preference,int displayLongEdge){
        // Start within common mobile decoder limits. Hardware availability and
        // maximum resolution vary, and AV1 may still need software fallback.
        // Small screens need no more than 720p; larger screens start at 1080p.
        // All quality/frame-rate choices remain available for manual adjustment.
        selection=applied=new Values(displayLongEdge>0&&displayLongEdge<=1280?0:1,30,preference>=0&&preference<=2?preference:1);
    }
    void restore(Values previous, Consumer<Values> persist) {
        saved = previous.valid() ? previous : applied;
        this.persist = persist;
    }

    Values initialRequest() {
        Values value = saved == null ? selection : saved;
        if (supportsRate(value.frameRate)) return value;
        int fallback = rates[0];
        for (int rate : rates) if (rate <= value.frameRate) fallback = rate;
        return new Values(value.quality, fallback, value.preference);
    }

    int[] frameRates() { return rates.clone(); }

    private boolean supportsRate(int rate) {
        for (int available : rates) if (rate == available) return true;
        return false;
    }

    void hostInfo(JSONObject info) {
        setSupported(info.optBoolean("supports_video_settings", false));
        rates = new int[]{30, 60};
        org.json.JSONArray advertised = info.optJSONArray("video_frame_rates");
        if (!supported || advertised == null || advertised.length() > 16) return;
        java.util.TreeSet<Integer> available = new java.util.TreeSet<>();
        for (int i = 0; i < advertised.length(); i++) {
            Object rate = advertised.opt(i);
            if (rate instanceof Integer && validFrameRate((Integer) rate)) available.add((Integer) rate);
        }
        if (!available.isEmpty()) {
            rates = new int[available.size()];
            int index = 0;
            for (int rate : available) rates[index++] = rate;
        }
    }

    void setSupported(boolean value) {
        supported = value;
        if (!value) {
            selection = applied;
            pending = failed = false;
            pendingFields = 0;
        }
    }

    long begin(Values value) { return begin(value, 0); }

    long begin(Values value, int fields) {
        if (!supported || !value.valid() || !supportsRate(value.frameRate)) return -1;
        requestId = (requestId + 1) & 0xffffffffL;
        selection = value;
        pending = true;
        pendingFields |= fields;
        failed = false;
        return requestId;
    }

    void receive(Values value, long responseId, boolean accepted) {
        if (!supported || !value.valid() || responseId < 0 || responseId > 0xffffffffL ||
            (int)(requestId - responseId) < 0) return;
        if (accepted && (int)(responseId - appliedRequestId) >= 0) {
            applied = value;
            appliedRequestId = responseId;
        }
        if (responseId != requestId) return;
        if (accepted && pending && pendingFields != 0 && persist != null) {
            Values previous = saved == null ? applied : saved;
            saved = new Values((pendingFields & QUALITY) != 0 ? applied.quality : previous.quality,
                (pendingFields & FRAME_RATE) != 0 ? applied.frameRate : previous.frameRate,
                (pendingFields & PREFERENCE) != 0 ? applied.preference : previous.preference);
            persist.accept(saved);
        }
        pendingFields = 0;
        pending = false;
        failed = !accepted;
        selection = applied;
    }
    void receive(JSONObject message){
        try{
            if(message.getInt("type")!=12)return;
            JSONObject settings=message.getJSONObject("video_settings");
            for(String key:new String[]{"quality","frame_rate","preference","request_id"}){
                Object value=settings.get(key);if(!(value instanceof Integer)&&!(value instanceof Long))return;
            }
            long quality=settings.getLong("quality"),rate=settings.getLong("frame_rate"),preference=settings.getLong("preference");
            if(quality<0||quality>2||!validFrameRate(rate)||preference<0||preference>2)return;
            Object accepted=settings.opt("accepted");if(accepted!=null&&!(accepted instanceof Boolean))return;
            receive(new Values((int)quality,(int)rate,(int)preference),settings.getLong("request_id"),Boolean.TRUE.equals(accepted));
        }catch(org.json.JSONException ignored){ }
    }
    void expire(long expiredId){if(pending&&expiredId==requestId){selection=applied;pending=false;pendingFields=0;failed=true;}}
    String feedback(){return !supported?L10n.tr("连接建立后可调整，需被控端支持。"):failed?L10n.tr("调整失败，请重试。"):"";}
}
