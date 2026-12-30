package app.brickstage;

import java.io.*;
import java.nio.file.*;
import java.util.Arrays;
import java.util.zip.CRC32;

public final class SaveTest {
    private static void check(boolean ok) { if(!ok)throw new AssertionError(); }

    public static void main(String[] args) throws Exception {
        // Always create a fresh working directory, never write beside a supplied save.
        Path dir=Files.createTempDirectory(Paths.get("."),"pair-");
        SaveFiles game=new SaveFiles(dir.toFile(),"BLRE");
        byte[] packet=Files.readAllBytes(Paths.get(args[0]));
        check(game.load(true)==null);
        game.persist(packet,true);
        byte[] ds=game.exportFile(false),extra=game.exportFile(true);
        check(ds.length==512 && extra.length==SaveFiles.EXTRA+4);
        check(Arrays.equals(packet,game.load(true)));
        check(Arrays.equals(ds,game.load(false)));
        game.persist(game.load(false),false);
        check(Arrays.equals(extra,game.exportFile(true)));
        check(Arrays.equals(packet,game.load(true)));
        check(dir.toFile().list().length==2);
        byte[] broken=ds.clone();
        broken[128]^=1;
        for(byte[] bad:new byte[][]{broken, Arrays.copyOf(ds,511), packet,extra,new byte[512]}) {
            try { game.importFile(false,bad); throw new AssertionError(); } catch(IOException expected) {}
        }
        byte[] damaged=extra.clone();
        damaged[20]^=1;
        try { game.importFile(true,damaged); throw new AssertionError(); } catch(IOException expected) {}
        check(Arrays.equals(packet,game.load(true)));
        try { SaveFiles.read(new ByteArrayInputStream(packet),512); throw new AssertionError(); }
        catch(IOException expected) {}
        System.out.println("Validated pair and rejected malformed imports in "+dir.toAbsolutePath());

        // Bring an existing cartridge to a fresh install, then restore the extra songs separately.
        SaveFiles first=new SaveFiles(Files.createDirectory(dir.resolve("fresh")).toFile(),"BLRE");
        first.importFile(false,ds);
        check(Arrays.equals(first.load(true),ds));
        first.persist(ds,true);
        check(Arrays.equals(first.exportFile(false),ds));
        byte[] empty=packet.clone();
        Arrays.fill(empty,SaveFiles.DS+8,empty.length,(byte)0);
        check(Arrays.equals(first.load(true),empty));
        first.importFile(true,extra);
        check(Arrays.equals(first.load(true),packet));
        check(Arrays.equals(first.load(false),ds));

        // Upgrade a combined V1 file, then verify the original base, ratings and scores.
        Path old=Files.createDirectory(dir.resolve("upgrade"));
        byte[] combined=Arrays.copyOf(packet,820);
        combined[519]=1;
        Files.write(old.resolve("BLRP.sav"),combined);
        SaveFiles upgraded=new SaveFiles(old.toFile(),"BLRP");
        check(Arrays.equals(Arrays.copyOf(upgraded.load(true),820),Arrays.copyOf(packet,820)));
        check(Arrays.equals(ds,Files.readAllBytes(old.resolve("BLRP.sav"))));
        check(Files.size(old.resolve("BLRP.extra"))==SaveFiles.EXTRA+4);

        // A v2 sidecar ended after the RB3 scores and Tour history.
        byte[] v2=Arrays.copyOf(extra,SaveFiles.PREVIOUS_EXTRA+4);
        v2[7]=2;
        CRC32 crc=new CRC32();
        crc.update(v2,0,v2.length-4);
        for(int i=0;i<4;i++)v2[v2.length-4+i]=(byte)(crc.getValue()>>(8*i));
        upgraded.importFile(true,v2);
        byte[] migrated=packet.clone();
        Arrays.fill(migrated,SaveFiles.DS+SaveFiles.PREVIOUS_EXTRA,migrated.length,(byte)0);
        check(Arrays.equals(upgraded.load(true),migrated));

        if(args.length>1) {
            byte[] fromDS=Files.readAllBytes(Paths.get(args[1]));
            check(!Arrays.equals(ds,fromDS));
            game.importFile(false,fromDS);
            check(Arrays.equals(extra,game.exportFile(true)));
            check(Arrays.equals(fromDS,game.exportFile(false)));
            game.persist(fromDS,false);
            check(Arrays.equals(extra,game.exportFile(true)));
            SaveFiles fresh=new SaveFiles(dir.toFile(),"BLRE");
            byte[] rejoined=fresh.load(true);
            check(Arrays.equals(fromDS,Arrays.copyOf(rejoined,512)));
            check(Arrays.equals(Arrays.copyOfRange(packet,512,packet.length),
                Arrays.copyOfRange(rejoined,512,rejoined.length)));
            Files.write(dir.resolve("returned.packet"),rejoined,StandardOpenOption.CREATE_NEW);
            System.out.println("Returned base + unchanged extension. Packet in "+dir.toAbsolutePath());
        }
    }
}
