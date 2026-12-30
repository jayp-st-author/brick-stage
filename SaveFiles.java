package app.brickstage;

import java.io.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.*;
import java.util.Arrays;
import java.util.zip.CRC32;

// Only the JNI transfer buffer combines the cartridge and the port's extension.
final class SaveFiles {
    static final int DS=512, SCORES=25*12, PREVIOUS_EXTRA=8+SCORES+16*3*4, EXTRA=PREVIOUS_EXTRA+47*12;
    private static final byte[] MAGIC={'B','R','I','C','K','R','B',3};
    private static final byte[] HEADER="LEGOROCKBAND_00\0".getBytes(java.nio.charset.StandardCharsets.US_ASCII);
    private final Path base, extra;

    SaveFiles(File directory,String code) {
        base=directory.toPath().resolve(code+".sav");
        extra=directory.toPath().resolve(code+".extra");
    }

    static byte[] read(InputStream in,int limit) throws IOException {
        if(in==null)throw new FileNotFoundException();
        byte[] data=new byte[limit+1];
        int n=0;
        while(n<data.length) {
            int count=in.read(data,n,data.length-n);
            if(count<0)return Arrays.copyOf(data,n);
            if(count==0)throw new IOException("Could not read save.");
            n+=count;
        }
        throw new IOException("Unexpected save size. Use a raw 512-byte DS save or the port's .extra file.");
    }

    private static byte[] read(Path path) throws IOException {
        try(InputStream in=Files.newInputStream(path)) { return read(in,DS+EXTRA); }
    }

    private static ByteBuffer words(byte[] data) {
        return ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
    }

    static void validateBase(byte[] data) throws IOException {
        if(data.length!=DS || !Arrays.equals(HEADER,Arrays.copyOf(data,16)))
            throw new IOException("Expected a 512-byte LEGO Rock Band DS save.");
        ByteBuffer buffer=words(data);
        int sum=0;
        for(int i=16;i<DS;i+=4)sum+=buffer.getInt(i);
        if(sum!=-1)throw new IOException("Invalid DS save checksum.");
    }

    private static int checksum(byte[] data) {
        CRC32 crc=new CRC32();
        crc.update(data,0,data.length-4);
        return (int)crc.getValue();
    }

    private static byte[] seal(byte[] data) {
        byte[] out=Arrays.copyOf(data,EXTRA+4);
        words(out).putInt(EXTRA,checksum(out));
        return out;
    }

    static void validateExtra(byte[] data) throws IOException {
        ByteBuffer buffer=words(data);
        if((data.length!=EXTRA+4 && data.length!=PREVIOUS_EXTRA+4) ||
                !Arrays.equals(MAGIC,0,7,data,0,7) || data[7]!=(data.length==EXTRA+4?3:2) ||
                buffer.getInt(data.length-4)!=checksum(data))
            throw new IOException("Invalid Brick Stage .extra file.");
        validateScores(buffer,8,8+SCORES);
        if(data.length==EXTRA+4)validateScores(buffer,PREVIOUS_EXTRA,EXTRA);
    }

    private static void validateScores(ByteBuffer buffer,int start,int end) throws IOException {
        for(int i=start;i<end;i+=12) {
            if((buffer.getInt(i)&~7)!=0 || (buffer.getInt(i+4)&0xf0000000)!=0 ||
                    (buffer.getInt(i+8)&~1)!=0)
                throw new IOException("Invalid imported song result.");
        }
    }

    private static byte[] unpackExtra(byte[] data) throws IOException {
        validateExtra(data);
        byte[] out=new byte[EXTRA];
        System.arraycopy(data,0,out,0,data.length-4);
        out[7]=MAGIC[7];
        return out;
    }

    // A failed or interrupted write must leave the previous file usable.
    private static void replace(Path file,byte[] bytes) throws IOException {
        if(Files.exists(file) && Arrays.equals(read(file),bytes))return;
        Path pending=file.resolveSibling(file.getFileName()+".new");
        try(FileOutputStream out=new FileOutputStream(pending.toFile())) {
            out.write(bytes);
            out.getFD().sync();
        }
        Files.move(pending,file,StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);
    }

    byte[] load(boolean songs) throws IOException {
        if(!Files.exists(base))return null;
        byte[] ds=read(base);
        // Migrate the earlier combined file. Make the extension durable before shortening it.
        if(ds.length==DS+8+SCORES && ds[DS+7]==1 &&
                Arrays.equals(Arrays.copyOf(MAGIC,7),Arrays.copyOfRange(ds,DS,DS+7))) {
            byte[] old=Arrays.copyOfRange(ds,DS,ds.length);
            old[7]=MAGIC[7];
            ds=Arrays.copyOf(ds,DS);
            validateBase(ds);
            byte[] migrated=seal(old);
            validateExtra(migrated);
            if(Files.exists(extra) && !Arrays.equals(unpackExtra(read(extra)),unpackExtra(migrated)))
                throw new IOException("Conflicting imported song saves. Both were preserved.");
            replace(extra,migrated);
            replace(base,ds);
        }
        validateBase(ds);
        if(!songs || !Files.exists(extra))return ds;
        byte[] side=unpackExtra(read(extra));
        byte[] packet=Arrays.copyOf(ds,DS+EXTRA);
        System.arraycopy(side,0,packet,DS,EXTRA);
        return packet;
    }

    void persist(byte[] packet,boolean songs) throws IOException {
        if(packet.length!=DS && packet.length!=DS+EXTRA)throw new IOException("Invalid game snapshot.");
        byte[] ds=Arrays.copyOf(packet,DS);
        validateBase(ds);
        if(packet.length>DS) {
            byte[] side=seal(Arrays.copyOfRange(packet,DS,packet.length));
            validateExtra(side);
            replace(extra,side);
        } else if(songs && !Files.exists(extra))replace(extra,seal(MAGIC));
        replace(base,ds);
    }

    byte[] exportFile(boolean side) throws IOException {
        byte[] bytes=read(side?extra:base);
        if(side)validateExtra(bytes);else validateBase(bytes);
        return bytes;
    }

    void importFile(boolean side,byte[] bytes) throws IOException {
        if(side)validateExtra(bytes);else validateBase(bytes);
        replace(side?extra:base,bytes);
    }
}
