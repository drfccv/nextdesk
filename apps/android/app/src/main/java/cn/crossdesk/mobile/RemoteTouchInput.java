package cn.crossdesk.mobile;

import android.view.MotionEvent;

/**
 * Batches Android multi-pointer events into CrossDesk touch frames.
 *
 * <p>One MotionEvent becomes one frame that carries a single phase for every
 * contact in it. Sending the batch together is what lets the host apply a
 * two-finger gesture atomically instead of replaying two independent
 * single-pointer streams. The frame shape mirrors NetEase UU 远程's
 * {@code gv_pb.TouchEvent}: one event type plus the full point list, where each
 * point carries an id that stays stable for the lifetime of the contact.
 */
final class RemoteTouchInput {
    interface Sender {
        void send(int seq, int phase, int count, int[] ids, float[] xs, float[] ys,
                  float[] pressures);
    }

    /** Matches TouchPhase on the wire; the host maps these to pointer flags. */
    static final int PHASE_START = 1;
    static final int PHASE_MOVE = 2;
    static final int PHASE_END = 3;
    static final int PHASE_CANCEL = 4;
    private static final int MAX_POINTS = 10;

    private final Sender sender;
    private final RemoteViewport viewport;
    private int seq;

    RemoteTouchInput(Sender sender, RemoteViewport viewport) {
        this.sender = sender;
        this.viewport = viewport;
    }

    /** Returns true when the event was consumed as remote touch input. */
    boolean handle(MotionEvent event) {
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                // Only the new contact is announced; contacts already down keep
                // their host-side state and continue through MOVE frames.
                return emitSingle(PHASE_START, event, event.getActionIndex());
            case MotionEvent.ACTION_MOVE:
                return emitAll(event);
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP:
                return emitSingle(PHASE_END, event, event.getActionIndex());
            case MotionEvent.ACTION_CANCEL:
                cancel();
                return true;
            default:
                return false;
        }
    }

    /** Lifts everything on the host; used when leaving touch mode or on teardown. */
    void cancel() {
        sender.send(++seq, PHASE_CANCEL, 0, new int[0], new float[0], new float[0],
                new float[0]);
    }

    private boolean emitSingle(int phase, MotionEvent event, int index) {
        if (index < 0 || index >= event.getPointerCount()) return false;
        int[] ids = new int[1];
        float[] xs = new float[1];
        float[] ys = new float[1];
        float[] pressures = new float[1];
        fill(event, index, 0, ids, xs, ys, pressures);
        sender.send(++seq, phase, 1, ids, xs, ys, pressures);
        return true;
    }

    private boolean emitAll(MotionEvent event) {
        final int count = Math.min(event.getPointerCount(), MAX_POINTS);
        if (count <= 0) return false;
        // Fresh arrays per frame: the sender posts the call, so reusing one
        // buffer would let the next frame overwrite coordinates before the
        // native call reads them, which shows up as a lagging pointer.
        int[] ids = new int[count];
        float[] xs = new float[count];
        float[] ys = new float[count];
        float[] pressures = new float[count];
        for (int slot = 0; slot < count; slot++)
            fill(event, slot, slot, ids, xs, ys, pressures);
        sender.send(++seq, PHASE_MOVE, count, ids, xs, ys, pressures);
        return true;
    }

    private void fill(MotionEvent event, int index, int slot, int[] ids, float[] xs,
                      float[] ys, float[] pressures) {
        ids[slot] = event.getPointerId(index);
        // Clamped rather than dropped: a finger that leaves the video area must
        // still deliver coordinates so the host never keeps a stale contact.
        xs[slot] = viewport.normalizedX(event.getX(index));
        ys[slot] = viewport.normalizedY(event.getY(index));
        pressures[slot] = Math.max(0f, Math.min(1f, event.getPressure(index)));
    }
}
