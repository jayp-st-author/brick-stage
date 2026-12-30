package app.brickstage;

import java.io.IOException;
import java.net.InetAddress;
import java.nio.ByteBuffer;
import java.nio.channels.SocketChannel;

// Run against loopback only. Simulate a burst, an idle tick and a disconnect.
public final class RoomTest {
    private static final ByteBuffer[] game=new ByteBuffer[4];
    private static final Band[] room=new Band[4];

    static void step(int i) throws IOException {
        game[i].put(340,(byte)1);
        room[i].update();
    }
    static void check(boolean condition) {
        if(!condition) throw new AssertionError();
    }
    public static void main(String[] args) throws Exception {
        boolean imported=args.length>0;
        InetAddress loop=InetAddress.getByAddress(new byte[]{127,0,0,1});
        for(int i=0;i<4;i++) {
            game[i]=ByteBuffer.allocateDirect(341);
            game[i].put(0,(byte)(i==0 ? Band.HOST : Band.SCAN));
            room[i]=new Band(game[i],imported);
        }
        try {
            int code=room[0].host(loop);
            // Another library, or the same one with a song deleted, must be turned away.
            for (int wrong=imported?0:1;wrong<2;wrong++) {
                ByteBuffer otherLibrary=ByteBuffer.allocateDirect(341);
                otherLibrary.put(0,(byte)Band.SCAN);
                try (Band guest=new Band(otherLibrary,imported && wrong==1,false,wrong==0?new int[0]:new int[]{5})) {
                    guest.join(SocketChannel.open(),loop,code);
                    boolean rejected=false;
                    for (int j=0;j<100 && !rejected;j++) {
                        step(0);
                        try { guest.update(); }
                        catch(IOException closed) { rejected=true; }
                        Thread.sleep(2);
                    }
                    check(rejected && otherLibrary.get(1)==0 && game[0].get(2)==1);
                }
            }
            for(int i=1;i<4;i++) {
                room[i].join(SocketChannel.open(),loop,code);
                for(int j=0;j<100 && game[i].get(1)==0;j++) {
                    step(i);step(0);Thread.sleep(2);
                }
                check(game[i].get(1)==i);
                game[i].put(0,(byte)Band.JOIN);
                step(i);
            }
            for(int j=0;j<20;j++) {
                for(int i=0;i<4;i++) step(i);
                Thread.sleep(2);
            }
            for(ByteBuffer g:game)check(g.get(2)==15);
            int row=4+84;
            for(int n=1;n<=6;n++) {
                game[1].put(row,(byte)n);
                step(1);
            }
            int host=0,other=0;
            for(int j=0;j<60;j++) {
                step(0);step(3);
                int a=game[0].get(row), b=game[3].get(row);
                if(a!=0) check(a==++host);
                if(b!=0) check(b==++other);
                Thread.sleep(2);
            }
            check(host==6 && other==6);
            room[1].close();
            for(int j=0;j<100 && game[0].get(2)==15;j++) {step(0);Thread.sleep(2);}
            check(game[0].get(2)==13 && game[0].get(row)==0);
            for(String invalid:new String[]{"example.com","192.168.1.300","127.0.0.1","1.1.1.1"}) {
                try { Band.parseAddress(invalid); throw new AssertionError(); } catch(IOException expected) {}
            }
            InetAddress wifi=Band.parseAddress("192.168.1.20"), hostIp=Band.parseAddress("192.168.1.50");
            check(Band.sameSubnet(wifi,hostIp,24));
            check(!Band.sameSubnet(Band.parseAddress("10.0.2.15"),hostIp,24));
            System.out.println("Four seats, six ordered messages, idle, disconnect and address checks passed");
        } finally {
            for(Band band:room) band.close();
        }
    }
}
