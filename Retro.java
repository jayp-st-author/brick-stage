package app.brickstage;

import android.content.*;
import android.os.*;
import android.security.keystore.*;
import android.util.Base64;
import java.io.*;
import java.net.URL;
import java.security.KeyStore;
import java.util.Arrays;
import java.util.concurrent.*;
import javax.crypto.*;
import javax.crypto.spec.GCMParameterSpec;
import javax.net.ssl.HttpsURLConnection;
import static java.nio.charset.StandardCharsets.UTF_8;

final class Retro {
    private static final String KEY="BrickStage.RetroAchievements";
    private final Game game;
    private final Executor worker;
    private final SharedPreferences prefs;
    private final ExecutorService network=Executors.newSingleThreadExecutor();
    private final ConcurrentLinkedQueue<Runnable> replies=new ConcurrentLinkedQueue<>();
    private final Handler main=new Handler(Looper.getMainLooper());
    private volatile boolean closed;
    private volatile int generation;
    private final Runnable onIdle=this::idle;
    private final String hash;

    private native String init();
    private native void warning();
    private native void release();
    private native void login(String username,byte[] secret,boolean token);
    private native void step(boolean frame);
    private native void reply(long id,int code,byte[] body);

    Retro(Game game, Executor worker, boolean europe) {
        this.game=game;
        this.worker=worker;
        prefs=game.getSharedPreferences("achievements",Context.MODE_PRIVATE);
        hash=init();
        if (!hash.isEmpty() && hash.equals(prefs.getString("cartridge",null))) {
            try {
                byte[] data=Base64.decode(prefs.getString("token",""),Base64.NO_WRAP);
                Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
                cipher.init(Cipher.DECRYPT_MODE,key(),new GCMParameterSpec(128,data,0,12));
                byte[] token=cipher.doFinal(data,12,data.length-12);
                login(prefs.getString("username",""),token,true);
                Arrays.fill(token,(byte)0);
                step(false);
            } catch (Exception unavailable) {
                prefs.edit().clear().apply();
                warning();
            }
        }
        main.postDelayed(onIdle,1000);
    }

    private static SecretKey key() throws Exception {
        KeyStore store=KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        if(store.containsAlias(KEY))return (SecretKey)store.getKey(KEY,null);
        KeyGenerator generator=KeyGenerator.getInstance("AES","AndroidKeyStore");
        generator.init(new KeyGenParameterSpec.Builder(KEY,KeyProperties.PURPOSE_ENCRYPT |
                KeyProperties.PURPOSE_DECRYPT).setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());
        return generator.generateKey();
    }

    private void remember(int session,String name,String token) {
        String encoded=null;
        try {
            Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.ENCRYPT_MODE,key());
            byte[] encrypted=cipher.doFinal(token.getBytes(UTF_8));
            byte[] iv=cipher.getIV();
            if(iv.length!=12)throw new IOException();
            byte[] data=Arrays.copyOf(iv,iv.length+encrypted.length);
            System.arraycopy(encrypted,0,data,iv.length,encrypted.length);
            encoded=Base64.encodeToString(data,Base64.NO_WRAP);
        } catch(Exception unavailable) { /* Keep the account in memory only. */ }
        synchronized(this) {
            if(closed || session!=generation)return;
            if(encoded==null) {
                prefs.edit().clear().apply();
                worker.execute(() -> { if(!closed && session==generation)warning(); });
            } else prefs.edit().putString("username",name).putString("cartridge",hash)
                .putString("token",encoded).apply();
        }
    }

    // rc_client owns the request bodies and retry policy. No HTTP runs on the frame thread.
    private void post(long id,byte[] body,String agent) {
        int session=generation;
        network.execute(() -> {
            HttpsURLConnection http=null;
            try {
                if(closed || session!=generation)return;
                http=(HttpsURLConnection)new URL("https://retroachievements.org/dorequest.php").openConnection();
                http.setInstanceFollowRedirects(false);
                http.setUseCaches(false);
                http.setConnectTimeout(8000);
                http.setReadTimeout(12000);
                http.setRequestMethod("POST");
                http.setRequestProperty("User-Agent",agent);
                http.setRequestProperty("Content-Type","application/x-www-form-urlencoded");
                http.setDoOutput(true);
                http.setFixedLengthStreamingMode(body.length);
                try(OutputStream out=http.getOutputStream()){
                    if(closed || session!=generation)return;
                    out.write(body);
                }
                int code=http.getResponseCode();
                if(code>=300 && code<400)throw new IOException();
                try(InputStream in=code>=400 ? http.getErrorStream() : http.getInputStream()) {
                    ByteArrayOutputStream bytes=new ByteArrayOutputStream();
                    byte[] buf=new byte[8192];
                    if(in!=null) for(int n;(n=in.read(buf))!=-1;) {
                        if(bytes.size()+n>4*1024*1024)throw new IOException();
                        bytes.write(buf,0,n);
                    }
                    deliver(session,id,code,bytes.toByteArray());
                }
            } catch(IOException | SecurityException e) {
                deliver(session,id,-2,new byte[0]);
            } finally {
                Arrays.fill(body,(byte)0);
                if(http!=null)http.disconnect();
            }
        });
    }

    private void deliver(int session,long id,int code,byte[] body) {
        if(closed || session!=generation)return;
        replies.add(() -> {
            if(session==generation)reply(id,code,body);
            Arrays.fill(body,(byte)0);
        });
        // The loop drains while running. A queued task handles a paused game.
        worker.execute(() -> { if(!closed && !replies.isEmpty())pump(false); });
    }

    void pump(boolean frame) {
        if(closed)return;
        for(Runnable job;(job=replies.poll())!=null;)job.run();
        step(frame);
    }

    private void idle() {
        if(closed)return;
        if(!game.isPlaying())worker.execute(() -> pump(false));
        main.postDelayed(onIdle,1000);
    }

    void dismiss() { main.removeCallbacks(onIdle); }

    synchronized void close() {
        closed=true;
        main.removeCallbacksAndMessages(null);
        release();
        network.shutdown();
    }

    private synchronized void session(String name,String token) {
        int current=++generation;
        if(token.isEmpty())prefs.edit().clear().apply();
        else network.execute(() -> remember(current,name,token));
    }
}
