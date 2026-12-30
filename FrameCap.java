package app.brickstage;

// One per surface, called only by the game worker. Never wait for a display.
final class FrameCap {
    private int rate;
    private long next;
    private boolean pending;

    boolean due(long now,int fps,boolean changed) {
        pending |= changed;
        if (fps==0) {
            boolean due=pending;
            pending=false;
            rate=0;
            return due;
        }
        if (!pending || (fps==rate && now<next)) return false;
        long period=1_000_000_000L/fps;
        // Keep the cadence through audio callback jitter, discard missed deadlines after stalls.
        if (fps!=rate) next=now;
        next=Math.max(next+period,now+period/2);
        rate=fps;
        pending=false;
        return true;
    }
}
