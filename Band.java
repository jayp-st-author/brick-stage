package app.brickstage;

import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.channels.*;
import java.security.SecureRandom;
import java.util.Arrays;

// A private IPv4 LAN room. Only use with trusted players on a trusted network.
// Each player sends the game's 75 serialized bytes, never addresses or padding.
final class Band implements Closeable {
    static final int HOST=1, SCAN=2, JOIN=3, PROMPT=4;
    private static final int PORT=38471, ROW=75, SIZE=2+4*ROW;
    private final ByteBuffer game;
    private final int library;
    private final Peer[] peers=new Peer[4];
    private ServerSocketChannel listener;
    private int code;
    private long started;
    private boolean active;

    Band(ByteBuffer game, boolean imported) {
        this(game,imported,false);
    }

    Band(ByteBuffer game, boolean rockBand3, boolean unplugged) {
        this(game,rockBand3,unplugged,new int[0]);
    }

    Band(ByteBuffer game, boolean rockBand3, boolean unplugged, int[] deleted) {
        if (game.capacity()!=341) throw new IllegalArgumentException();
        this.game=game;
        // The original DLC charts need a room namespace distinct from earlier packs.
        // Players also need the same songs deleted. With none, older versions can still join.
        library=(unplugged?(rockBand3?600000000:500000000):rockBand3?200000000:0)+
            (deleted.length==0?0:Arrays.hashCode(deleted));
    }

    static InetAddress parseAddress(String address) throws IOException {
        if (!address.matches("[0-9]{1,3}(\\.[0-9]{1,3}){3}"))
            throw new IOException("Enter a local IPv4 address.");
        String[] parts=address.split("\\.");
        byte[] octets=new byte[4];
        for (int i=0;i<4;i++) {
            int octet=Integer.parseInt(parts[i]);
            if (octet>255) throw new IOException("Invalid IPv4 address.");
            octets[i]=(byte)octet;
        }
        InetAddress target=InetAddress.getByAddress(octets);
        if (!target.isSiteLocalAddress()) throw new IOException("Enter a private IPv4 address.");
        return target;
    }
    static boolean sameSubnet(InetAddress a, InetAddress b, int bits) {
        if (bits<1 || bits>32 || !(a instanceof Inet4Address) || !(b instanceof Inet4Address)) return false;
        int diff=ByteBuffer.wrap(a.getAddress()).getInt() ^ ByteBuffer.wrap(b.getAddress()).getInt();
        return (diff >>> (32-bits))==0;
    }

    int host(InetAddress address) throws IOException {
        int pin=10000000+new SecureRandom().nextInt(90000000);
        code=pin+library;
        listener=ServerSocketChannel.open();
        listener.configureBlocking(false);
        listener.socket().setReuseAddress(true);
        listener.socket().bind(new InetSocketAddress(address,PORT),4);
        active=true;
        return pin;
    }

    void join(SocketChannel socket,InetAddress address,int pin) throws IOException {
        code=pin+library;
        peers[0]=new Peer(socket,false);
        socket.connect(new InetSocketAddress(address,PORT));
        started=System.nanoTime();
        active=true;
    }

    private static final class Peer implements Closeable {
        final SocketChannel socket;
        final ByteBuffer in,out;
        boolean joined,admitted;
        long last=System.nanoTime(),sent;
        final int packet;
        Peer(SocketChannel socket,boolean host) throws IOException {
            this.socket=socket;
            in=ByteBuffer.allocate(host ? ROW+5 : SIZE);
            packet=host ? SIZE : ROW+5;
            out=ByteBuffer.allocate(packet*8);
            try {
                socket.configureBlocking(false);
                socket.socket().setTcpNoDelay(true);
            } catch (IOException ex) { close(); throw ex; }
        }
        boolean read() throws IOException {
            if (socket.read(in)<0 || System.nanoTime()-last>8_000_000_000L) throw new EOFException();
            if (in.hasRemaining()) return false;
            in.flip();
            last=System.nanoTime();
            return true;
        }
        void send() throws IOException {
            if (out.position()==0) return;
            out.flip();
            socket.write(out);
            out.compact();
        }
        boolean enqueue(boolean event) throws IOException {
            long now=System.nanoTime();
            if (!event && now-sent<200_000_000L) return false;
            if (out.remaining()<packet) throw new IOException("Local player fell behind.");
            sent=now;
            return true;
        }
        public void close() {
            try {socket.close();} catch (IOException ignored) {}
        }
    }

    private void copyRow(ByteBuffer dest,int index) {
        game.position(4+84*index);
        for(int i=0;i<ROW;i++) dest.put(game.get());
    }
    private void receiveRow(ByteBuffer src,int index) {
        game.position(4+84*index);
        for(int i=0;i<ROW;i++) game.put(src.get());
    }
    private static final byte[] EMPTY=new byte[ROW];

    private void clearRow(int i) {
        game.position(4+84*i);
        game.put(EMPTY);
        game.put(4+84*i+68,game.get(2));
    }

    private boolean event(int i) {
        for(int j=0;j<ROW;j++) if(j!=68 && game.get(4+84*i+j)!=0) return true;
        return false;
    }

    private void parent() throws IOException {
        SocketChannel incoming=listener.accept();
        if (incoming!=null) {
            InetAddress remote=incoming.socket().getInetAddress();
            int seat=1;
            while (seat<4 && peers[seat]!=null) ++seat;
            if (seat==4 || !(remote.isLoopbackAddress() || remote.isSiteLocalAddress())) incoming.close();
            else peers[seat]=new Peer(incoming,true);
        }
        int mask=1;
        for(int i=1;i<4;i++) {
            clearRow(i);
            Peer p=peers[i];
            if (p==null) continue;
            if(p.joined && (game.get(2)&(1<<i))==0) {
                p.close(); peers[i]=null; continue;
            }
            try {
                if (p.read()) {
                    if (p.in.getInt()!=code) throw new IOException();
                    p.admitted=true;
                    int request=p.in.get();
                    if(request!=JOIN && request!=SCAN)throw new IOException();
                    p.joined=request==JOIN;
                    if(p.joined) receiveRow(p.in,i);
                    p.in.clear();
                }
                if(p.joined) mask|=1<<i;
            } catch(IOException e) { p.close(); peers[i]=null; }
        }
        boolean send=game.get(2)!=mask;
        for(int i=0;i<4;i++) if ((mask&(1<<i))!=0 && event(i)) send=true;
        game.put(2,(byte)mask);
        for(int i=1;i<4;i++) {
            Peer p=peers[i];
            if (p==null || !p.admitted) continue;
            try {
                if (p.enqueue(send && p.joined)) {
                    p.out.put((byte)i).put((byte)(mask|1<<i));
                    for(int j=0;j<4;j++) {
                        if (p.joined && (mask&(1<<j))!=0) copyRow(p.out,j);
                        else p.out.put(EMPTY);
                    }
                }
                p.send();
            } catch(IOException e) {p.close(); peers[i]=null;}
        }
    }
    private void child() throws IOException {
        Peer p=peers[0];
        if (!p.socket.finishConnect()) {
            if(System.nanoTime()-started>8_000_000_000L) throw new SocketTimeoutException();
            return;
        }
        for(int i=0;i<4;i++) if(i!=game.get(1)) clearRow(i);
        if (p.read()) {
            int seat=p.in.get(), mask=p.in.get();
            if (seat<1 || seat>3 || mask<1 || mask>15 || (mask&1)==0 || (mask&(1<<seat))==0)
                throw new IOException("Invalid room.");
            if (game.get(1)!=0 && game.get(1)!=seat) throw new IOException("Seat changed.");
            game.put(1,(byte)seat).put(2,(byte)mask);
            for(int i=0;i<4;i++) {
                if (i==seat) p.in.position(p.in.position()+ROW);
                else receiveRow(p.in,i);
            }
            p.in.clear();
        }
        boolean joined=game.get(0)==JOIN;
        if (p.enqueue(joined && (!p.joined || event(game.get(1))))) {
            p.joined=joined;
            p.out.putInt(code).put(game.get(0));
            copyRow(p.out,game.get(1));
        }
        p.send();
    }
    void update() throws IOException {
        if (game.get(0)==0) { if (active) close(); return; }
        if (!active || (game.get(0)!=SCAN && game.get(340)==0)) return;
        game.put(340,(byte)0);
        if (listener!=null) parent(); else child();
    }
    public void close() {
        active=false;
        if (listener!=null) {
            try {listener.close();} catch(IOException ignored) {}
            listener=null;
        }
        for(int i=0;i<4;i++) if(peers[i]!=null) {
            peers[i].close();peers[i]=null;
        }
    }
}
