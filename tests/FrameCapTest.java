package app.brickstage;

public final class FrameCapTest {
    public static void main(String[] args) {
        for (int fps : new int[]{30,60,120}) {
            FrameCap cap=new FrameCap();
            int rendered=0;
            for (int tick=0;tick<2400;tick++)
                if (cap.due(tick*1_000_000_000L/240,fps,true)) rendered++;
            assert rendered==10*fps : rendered;

            // The audio driver can wake a 60 Hz producer at 4 ms boundaries.
            FrameCap burst=new FrameCap();
            rendered=0;
            for (int tick=0;tick<6000;tick++) {
                long now=(long)Math.ceil(tick*(2130d*263/33513982)*250)*4_000_000;
                if (burst.due(now,fps,true)) rendered++;
            }
            assert rendered==(fps==30 ? 3000 : 6000) : rendered;

            // Concerts update each panel on alternate game ticks.
            FrameCap top=new FrameCap(),bottom=new FrameCap();
            for (int tick=0;tick<6000;tick++) {
                long now=Math.round(tick*(2130d*263/33513982)*1e9);
                assert top.due(now,fps,tick%2==0)==(tick%2==0);
                assert bottom.due(now,fps,tick%2!=0)==(tick%2!=0);
            }
        }
        FrameCap cap=new FrameCap();
        assert cap.due(0,30,true);
        assert !cap.due(16_000_000,30,true);
        assert cap.due(34_000_000,30,false);
        assert !cap.due(80_000_000,30,false);
        assert cap.due(2_000_000_000,30,true);
        assert !cap.due(2_001_000_000,30,true);
        assert cap.due(2_002_000_000,120,false);
        assert !cap.due(2_003_000_000,120,true);
        assert cap.due(2_011_000_000,120,true);
        assert !cap.due(2_012_000_000,120,true);
        assert cap.due(2_012_000_001,0,false);
        assert !cap.due(2_012_000_002,0,false);
        assert cap.due(2_012_000_003,0,true);
        assert cap.due(2_012_000_004,30,true);
        System.out.println("30/60/120 caps, alternating screens, pending frames and resume passed");
    }
}
