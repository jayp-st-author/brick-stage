package app.brickstage;

import android.app.*;
import android.content.*;
import android.database.Cursor;
import android.graphics.*;
import android.opengl.GLSurfaceView;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;
import android.hardware.display.DisplayManager;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.*;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.util.AtomicFile;
import android.util.Log;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.nio.ByteBuffer;
import java.nio.channels.SocketChannel;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.TreeSet;
import java.util.concurrent.*;
import static android.view.KeyEvent.*;

public final class Game extends Activity implements DisplayManager.DisplayListener {
    static { System.loadLibrary("stage"); }
    private static native void addFile(int fd,String name,boolean saved);
    private native String prepare(String home,boolean selected);
    private static native ByteBuffer file(int index);
    private native boolean start(byte[] save,boolean rockBand3,byte[] legacy,String home);
    private static native int roomKey();
    private static native void pausePage();
    private static native void roomPage();
    static native void notice(String text);
    private static native int frame();
    private static native ByteBuffer room();
    private static native boolean pace();
    private static native boolean initPanel();
    private static native int drawPanel(int width,int height,int mode,int layout);
    private static native int touchRow(int y,int width,int height);
    private static native boolean audio(boolean start);
    private String output(int id) {
        for(AudioDeviceInfo dev:getSystemService(AudioManager.class).getDevices(AudioManager.GET_DEVICES_OUTPUTS)) {
            if(dev.getId()!=id)continue;
            switch(dev.getType()) {
                case AudioDeviceInfo.TYPE_BLUETOOTH_A2DP: case AudioDeviceInfo.TYPE_BLUETOOTH_SCO:
                case AudioDeviceInfo.TYPE_BLE_HEADSET: case AudioDeviceInfo.TYPE_BLE_SPEAKER:
                case AudioDeviceInfo.TYPE_BLE_BROADCAST: case AudioDeviceInfo.TYPE_HEARING_AID: return "Bluetooth";
                case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER: case AudioDeviceInfo.TYPE_BUILTIN_EARPIECE:
                case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER_SAFE: return "speaker";
                default: return "wired";
            }
        }
        return "speaker";
    }
    private static native void input(int buttons, int touch, long eventTime);
    private static native byte[] changedSave();
    private static native void stop();
    private static final int CARTRIDGE=1, SONG_FILES=2, GAME_FOLDER=3, SAVE_ACTION=4;
    // Serialize native lifetimes even if Android recreates the activity during loading.
    private static final ExecutorService worker = Executors.newSingleThreadExecutor();
    private Panel main;
    private volatile Panel lower;
    private Presentation second;
    private DisplayManager displays;
    private SharedPreferences prefs;
    private SaveFiles save;
    private boolean opened, ready, transferring;
    private volatile boolean swapFace;
    private boolean europe, imported;
    private static final int MENUS=1, STAGE=2, HIGHWAY=4;
    private volatile int layout;
    private volatile int fps;
    private volatile boolean resumed, running;
    private int keys, hat, pen = -1;
    private ByteBuffer link;
    private Band band;
    private Retro retro;

    boolean isPlaying() { return running; }
    private volatile String roomInfo;
    private boolean inRoom;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setDecorFitsSystemWindows(false);
        displays = getSystemService(DisplayManager.class);
        displays.registerDisplayListener(this, null);
        prefs = getPreferences(MODE_PRIVATE);
        swapFace = prefs.getBoolean("swapFace",false);
        layout=prefs.getInt("layout",prefs.getBoolean("fullscreen",true)?MENUS|STAGE|HIGHWAY:0);
        fps=prefs.getBoolean("cap",true)?savedRate():0;
        String source = prefs.getString("next",prefs.getString("source",prefs.getString("rom",null)));
        prefs.edit().remove("next").apply();
        if(source==null && !prefs.contains("songFolder"))welcome(null);
        else load(source==null?null:Uri.parse(source));
    }

    private void welcome(String error) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setBackgroundColor(0xff111425);
        TextView title = new TextView(this);
        title.setText("BRICK STAGE");
        title.setGravity(Gravity.CENTER);
        title.setTextSize(32);
        title.setTypeface(Typeface.DEFAULT_BOLD,Typeface.BOLD_ITALIC);
        title.setTextColor(0xffffcf37);
        box.addView(title);
        TextView message = new TextView(this);
        message.setText(error == null ? "LEGO Rock Band  /  Nintendo DS" : error);
        message.setTextColor(Color.WHITE);
        message.setGravity(Gravity.CENTER);
        message.setPadding(30,12,30,32);
        box.addView(message);
        Button pick = new Button(this);
        pick.setTextColor(0xff111425);
        pick.setBackgroundTintList(android.content.res.ColorStateList.valueOf(0xffffcf37));
        pick.setPadding(48,0,48,0);
        pick.setText(opened?"Loading game…":"Choose game folder");
        pick.setEnabled(!opened);
        pick.setOnClickListener(v -> command("folder",""));
        box.addView(pick,LinearLayout.LayoutParams.WRAP_CONTENT,LinearLayout.LayoutParams.WRAP_CONTENT);
        setContentView(box);
        pick.requestFocus();
    }

    private void pickCartridge(int request) {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),request);
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request,result,data);
        if(request>=800 && request<=802) {
            if(request==802 && songOutput==null)return;
            if(result!=RESULT_OK || data==null || data.getData()==null) {
                songSelection="-";
                return;
            }
            Uri uri=data.getData();
            new Thread(() -> {
                try {songTransfer(request,uri);}
                catch(Exception failure) {songSelection="-";songNotice("Could not transfer song files.");}
            },"Song files").start();
            return;
        }
        if(request>=SAVE_ACTION && request<SAVE_ACTION+4) {
            if(ready && result==RESULT_OK && data!=null && data.getData()!=null)
                transferSave(request-SAVE_ACTION,data.getData());
            return;
        }
        if ((request == CARTRIDGE || request == SONG_FILES || request == GAME_FOLDER) &&
                result == RESULT_OK && data != null && data.getData() != null) {
            Uri uri = data.getData();
            try {
                getContentResolver().takePersistableUriPermission(uri,Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException ignored) { /* A temporary grant still works for this session. */ }
            if(request==GAME_FOLDER) {
                if(!ready) {
                    prefs.edit().putString("songFolder",uri.toString()).apply();
                    load(null);
                }
                else worker.execute(() -> {
                    try {
                        scanFolder(uri,"",DocumentsContract.getTreeDocumentId(uri),0);
                        prepare(getFilesDir().getAbsolutePath(),true);
                        prefs.edit().putString("songFolder",uri.toString()).apply();
                    }
                    catch(IOException | SecurityException e) {
                        prepare(null,true);
                        notice("Could not read the folder.");
                    }
                });
            }
            else if(request==SONG_FILES) {
                prefs.edit().putString("songSource",uri.toString()).putBoolean("rb3",true).apply();
                recreate();
            } else if(ready) {
                prefs.edit().putString("next",uri.toString()).apply();
                recreate();
            } else load(uri);
        }
    }

    private final java.util.Map<String,Uri> cartridges=new java.util.HashMap<>();
    private Uri scannedCartridge;
    private void scanFile(Uri uri,String name,boolean saved) {
        try(ParcelFileDescriptor fd=getContentResolver().openFileDescriptor(uri,"r")) {
            if(fd!=null) {
                addFile(fd.getFd(),name,saved);
                if(!ready && name.matches("(?i).*\\.(nds|zip)"))cartridges.put(name,uri);
            }
        } catch(IOException | SecurityException ignored) { /* A saved grant may have expired. */ }
    }
    private void scanFolder(Uri tree,String prefix,String parent,int depth) throws IOException {
        Uri children=DocumentsContract.buildChildDocumentsUriUsingTree(tree,parent);
        String[] columns={Document.COLUMN_DOCUMENT_ID,Document.COLUMN_DISPLAY_NAME,Document.COLUMN_MIME_TYPE};
        try(Cursor rows=getContentResolver().query(children,columns,null,null,null)) {
            if(rows==null)throw new IOException("Cannot read the game folder.");
            while(rows.moveToNext()) {
                String id=rows.getString(0),name=rows.getString(1);
                if(name==null || name.contains("/") || name.contains("\\"))continue;
                if(Document.MIME_TYPE_DIR.equals(rows.getString(2))) {
                    if(depth<3)scanFolder(tree,prefix+name+"/",id,depth+1);
                } else {
                    String ext=name.substring(name.lastIndexOf('.')+1).toLowerCase(Locale.ROOT);
                    if((depth<=1 && ext.matches("zip|nds|iso|bricksongs|rgb")) || ext.matches("str|at3|rbu|atm|edat"))
                        scanFile(DocumentsContract.buildDocumentUriUsingTree(tree,id),prefix+name,false);
                }
            }
        }
    }

    private boolean validate(ByteBuffer rom,String name) throws Exception {
        MessageDigest digest=MessageDigest.getInstance("SHA-256");
        digest.update(rom.duplicate());
        String hash=String.format("%064x",new java.math.BigInteger(1,digest.digest()));
        europe=hash.equals("5e09534a1f8685204cb26e70caceea3004b172a31852cb328c49df336060814d");
        if(!europe && !hash.equals("2d92a911d6e40aeedc5321fa4bc6e2d978146fb33fd879946f9ebefe6c4a3e83"))return false;
        scannedCartridge=cartridges.get(name);
        return true;
    }

    private void load(Uri cartridge) {
        opened=true;
        welcome("Checking your game image");
        worker.execute(() -> {
            try {
                scannedCartridge=null;
                if(cartridge!=null)scanFile(cartridge,"/original.nds",true);
                String folder=prefs.getString("songFolder",null);
                if(folder!=null) {
                    Uri tree=Uri.parse(folder);
                    try {scanFolder(tree,"",DocumentsContract.getTreeDocumentId(tree),0);}
                    catch(IOException | SecurityException e) {Log.w("BrickStage","Cannot read the song folder");}
                }
                String source=prefs.getString("songSource",null);
                if(source!=null)scanFile(Uri.parse(source),"/songs.nds",false);
                String error=prepare(getFilesDir().getAbsolutePath(),false);
                cartridges.clear();
                if(error!=null)throw new IOException(error);
                ByteBuffer songs=file(1);
                boolean rockBand3=false;
                if(songs!=null) {
                    MessageDigest digest=MessageDigest.getInstance("SHA-256");
                    digest.update(songs);
                    rockBand3=String.format("%064x",new java.math.BigInteger(1,digest.digest())).equals(
                        "ad5cddaae59af5468b916ff3d4189f79cd15e47deaa1f503a63214fb8a80350a");
                }
                imported=rockBand3 || file(2)!=null;
                save=new SaveFiles(getFilesDir(),europe?"BLRP":"BLRE");
                // Preserve existing scores even when a source is temporarily absent.
                byte[] previous=save.load(true);
                byte[] legacy=null;
                if (imported && europe && (previous==null || previous.length==SaveFiles.DS)) {
                    File old=new File(getFilesDir(),"BLRP-RB3.sav");
                    if (old.exists())
                        try { legacy=new AtomicFile(old).readFully(); }
                        catch (IOException unavailable) { Log.w("BrickStage","Cannot read the previous song save",unavailable); }
                }
                if (!start(previous,rockBand3,legacy,getFilesDir().getAbsolutePath()))
                    throw new IOException("Could not start with the selected cartridge and save.");
                if(imported && legacy==null && previous!=null && previous.length==SaveFiles.DS)
                    save.persist(previous,true);
                link=room();
                band=new Band(link,false,false);
                if (prefs.getBoolean("retro",true)) retro=new Retro(this,worker,europe);
                if(scannedCartridge!=null)prefs.edit().putString("source",scannedCartridge.toString()).apply();
                runOnUiThread(() -> {
                    if (isDestroyed() || isFinishing()) return;
                    main = new Panel(this,false);
                    setContentView(main);
                    ready = true;
                    syncDisplays();
                    play();
                });
            } catch (Exception e) {
                stop();
                Log.e("BrickStage","Cannot load",e);
                runOnUiThread(() -> {
                    opened = false;
                    welcome(e instanceof IOException && !(e instanceof FileNotFoundException)
                        ? e.getMessage() : "Open your local .nds file again.");
                });
            }
        });
    }

    private void persist() throws IOException {
        byte[] bytes = changedSave();
        if(bytes!=null)save.persist(bytes,imported);
    }

    private void play() {
        if (!ready || running || !resumed || transferring) return;
        running = true;
        worker.execute(() -> {
            if (!running) return;
            try {
                android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_DISPLAY);
                if (!audio(true)) throw new IOException("Cannot open native audio output.");
                long then = SystemClock.elapsedRealtime();
                int frames = 0;
                while (running) {
                    int changed=frame();
                    if (changed<0) throw new IOException("The game stopped.");
                    if (retro!=null) retro.pump((changed&4)==0);
                    changed&=3;
                    if (link.get(0)!=0 || inRoom) multiplayer();
                    long now=System.nanoTime();
                    Panel bottom = lower;
                    main.update(now,bottom==null ? changed!=0 : (changed&1)!=0);
                    if (bottom != null) bottom.update(now,(changed&2)!=0);
                    persist();
                    if (!pace()) throw new IOException("Audio output disconnected.");
                    if (++frames == 300) {
                        Log.i("BrickStage","300 frames in " + (SystemClock.elapsedRealtime()-then) + " ms");
                        then = SystemClock.elapsedRealtime();
                        frames = 0;
                    }
                }
            } catch (Exception e) {
                Log.e("BrickStage","Playback failed",e);
                running = false;
                runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    ready = false;
                    new AlertDialog.Builder(this).setTitle("Playback stopped")
                        .setMessage(e.getMessage()).setCancelable(false)
                        .setPositiveButton("Close",(d,w) -> finish()).show();
                });
            } finally {
                audio(false);
            }
        });
    }

    private void openLan(InetAddress host,int pin) throws IOException {
        ConnectivityManager connectivity=getSystemService(ConnectivityManager.class);
        // Wi-Fi can provide a local route while cellular is the default network.
        Network primary=connectivity.getActiveNetwork();
        List<Network> networks=new ArrayList<>(Arrays.asList(connectivity.getAllNetworks()));
        if (networks.remove(primary)) networks.add(0,primary);
        for (Network network : networks) {
            NetworkCapabilities caps=connectivity.getNetworkCapabilities(network);
            if (caps==null || caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN) ||
                !(caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ||
                  caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET))) continue;
            LinkProperties properties=connectivity.getLinkProperties(network);
            if (properties==null) continue;
            for (LinkAddress local : properties.getLinkAddresses()) {
                InetAddress address=local.getAddress();
                if (!(address instanceof Inet4Address) || !address.isSiteLocalAddress()) continue;
                if (host==null) {
                    roomInfo=address.getHostAddress()+"  /  "+band.host(address);
                    return;
                }
                if (!Band.sameSubnet(address,host,local.getPrefixLength())) continue;
                SocketChannel socket=SocketChannel.open();
                try {
                    network.bindSocket(socket.socket());
                    band.join(socket,host,pin);
                } catch (IOException | SecurityException e) {
                    socket.close();
                    throw e;
                }
                return;
            }
        }
        throw new IOException("Connect both players to the same private IPv4 Wi-Fi or Ethernet network.");
    }

    private void networkError(Exception error,String message) {
        Log.w("BrickStage","Local multiplayer connection ended",error);
        band.close();
        if(link.get(0)==Band.SCAN) {
            link.put(1,(byte)0).put(2,(byte)0);
        } else link.put(3,(byte)1);
        roomInfo=null;
        notice(message);
    }

    private void multiplayer() {
        int mode=link.get(0);
        try {
            if (mode!=0 && (!inRoom || mode==Band.PROMPT)) {
                if(!inRoom)band=newBand();
                inRoom=true;
                if (mode==Band.HOST) {
                    openLan(null,0);
                    roomPage();
                } else {
                    band.close();
                    link.put(0,(byte)Band.SCAN);
                    roomPage();
                }
            }
            boolean findingHost=link.get(0)==Band.SCAN && link.get(2)==0;
            band.update();
            if (findingHost && link.get(2)!=0) notice("Host found. Select LAN Room to join.");
            if (mode==0) { inRoom=false; roomInfo=null; }
        } catch(IOException | SecurityException e) {
            networkError(e,mode==Band.SCAN?"Check the code and use the same songs, edits and hidden songs.":"Local connection unavailable.");
        }
    }

    private void pauseGame() {
        running = false;
        keys = hat = 0;
        pen = -1;
        input(-1,-1,0);
    }

    @Override protected void onResume() {
        super.onResume();
        resumed = true;
        if (main != null) main.onResume();
        hideBars(getWindow());
        syncDisplays();
        play();
    }
    @Override protected void onPause() {
        resumed = false;
        pauseGame();
        syncDisplays();
        if (main != null) main.onPause();
        super.onPause();
    }
    @Override protected void onDestroy() {
        displays.unregisterDisplayListener(this);
        if(retro!=null)retro.dismiss();
        worker.execute(() -> {
            if (band!=null) band.close();
            if (retro!=null) retro.close();
            stop();
        });
        super.onDestroy();
    }

    private int savedRate() {
        int rate=prefs.getInt("fps",60);
        return rate==30 || rate==120?rate:60;
    }

    private int number(String key,int fallback) {
        switch(key) {
            case "legacySongs": return prefs.contains("songs") || prefs.contains("pack")?1:0;
            case "layout": return layout;
            case "fps": return fps;
            case "swapFace": return swapFace?1:0;
            case "pack": case "rb3": case "retro": return prefs.getBoolean(key,fallback!=0)?1:0;
            default: return prefs.getInt(key,fallback);
        }
    }
    private void setting(String key,int value) {
        SharedPreferences.Editor edit=prefs.edit();
        switch(key) {
            case "layout": layout=value; edit.putInt(key,value); break;
            case "fps":
                fps=value;
                edit.putBoolean("cap",value!=0);
                if(value!=0)edit.putInt(key,value);
                break;
            case "swapFace": swapFace=value!=0; edit.putBoolean(key,swapFace); break;
            case "pack": case "rb3": case "retro": edit.putBoolean(key,value!=0); break;
            default: edit.putInt(key,value);
        }
        edit.apply();
    }
    private String string(String key) {
        if(key.equals("room"))return roomInfo;
        if(key.equals("deletedSongs"))return String.join(" ",prefs.getStringSet(key,Set.of()));
        return prefs.getString(key,null);
    }
    private volatile String songSelection;
    private File songOutput;
    private String songResult() {
        String result=songSelection;
        if(result!=null)songSelection=null;
        return result;
    }
    private static native boolean cancelled();
    private volatile javax.net.ssl.HttpsURLConnection downloading;
    private void cancelDownload() {
        javax.net.ssl.HttpsURLConnection http=downloading;
        if(http!=null)http.disconnect();
    }
    private byte[] fetch(String address,int limit) {
        javax.net.ssl.HttpsURLConnection http=null;
        try {
            java.net.URL url=new java.net.URL(address);
            if(!url.getProtocol().equals("https") || url.getUserInfo()!=null)return null;
            http=(javax.net.ssl.HttpsURLConnection)url.openConnection();
            http.setInstanceFollowRedirects(false);
            http.setConnectTimeout(20000);
            http.setReadTimeout(20000);
            http.setUseCaches(false);
            http.setRequestProperty("User-Agent","BrickStage");
            downloading=http;
            if(cancelled())return null;
            if(http.getResponseCode()!=200 || http.getContentLengthLong()>limit)return null;
            try(InputStream in=http.getInputStream()) {
                ByteArrayOutputStream out=new ByteArrayOutputStream();
                byte[] buffer=new byte[16384];
                while(!cancelled()) {
                    int n=in.read(buffer);
                    if(n<0)return out.toByteArray();
                    if(n>limit-out.size())return null;
                    out.write(buffer,0,n);
                }
            }
        } catch(IOException | SecurityException e) {return null;}
        finally {downloading=null;if(http!=null)http.disconnect();}
        return null;
    }
    private String songDigest(byte[] bytes) {
        try {
            StringBuilder hex=new StringBuilder();
            for(byte b:MessageDigest.getInstance("SHA-256").digest(bytes))
                hex.append(String.format(Locale.ROOT,"%02x",b&255));
            return hex.toString();
        } catch(java.security.NoSuchAlgorithmException e) {return "";}
    }
    private String songStage() {
        File dir=new File(getCacheDir(),java.util.UUID.randomUUID().toString());
        return dir.mkdir()?dir.getAbsolutePath():"";
    }
    private void songCopy(Uri uri,File file,int limit) throws IOException {
        try(InputStream in=getContentResolver().openInputStream(uri);
            OutputStream out=new FileOutputStream(file)) {
            byte[] buf=new byte[65536];
            for(int n;(n=in.read(buf))!=-1;) {
                if((limit-=n)<0)throw new IOException();
                out.write(buf,0,n);
            }
        }
    }
    private void songNotice(String message) {
        runOnUiThread(() -> {if(!isDestroyed() && !isFinishing())notice(message);});
    }
    private void songTransfer(int request,Uri uri) throws IOException {
        ContentResolver resolver=getContentResolver();
        if(request==802) {
            Uri parent=DocumentsContract.buildDocumentUriUsingTree(uri,DocumentsContract.getTreeDocumentId(uri));
            Uri dir=DocumentsContract.createDocument(resolver,parent,Document.MIME_TYPE_DIR,songOutput.getName());
            for(File file:songOutput.listFiles()) {
                Uri to=DocumentsContract.createDocument(resolver,dir,
                    file.getName().endsWith(".ogg")?"audio/ogg":"application/octet-stream",file.getName());
                try(InputStream in=new FileInputStream(file);OutputStream out=resolver.openOutputStream(to)) {
                    byte[] buf=new byte[65536];
                    for(int n;(n=in.read(buf))!=-1;)out.write(buf,0,n);
                }
            }
            songNotice("Song exported.");
            return;
        }
        String stage=songStage();
        if(stage.isEmpty())throw new IOException();
        File dir=new File(stage);
        if(request==800) {
            File audio=new File(dir,"mix");
            songCopy(uri,audio,256*1024*1024);
            songSelection=audio.getAbsolutePath();
            return;
        }
        Uri list=DocumentsContract.buildChildDocumentsUriUsingTree(uri,DocumentsContract.getTreeDocumentId(uri));
        try(Cursor c=resolver.query(list,new String[]{Document.COLUMN_DOCUMENT_ID,Document.COLUMN_DISPLAY_NAME},null,null,null)) {
            while(c.moveToNext()) {
                String name=c.getString(1);
                if(!name.matches("song\\.brickchart|(bass|drums|guitar|vocals|backing)\\.ogg"))throw new IOException();
                File file=new File(dir,name);
                if(file.exists())throw new IOException();
                songCopy(DocumentsContract.buildDocumentUriUsingTree(uri,c.getString(0)),file,
                    (name.endsWith(".ogg")?4:2)*1024*1024);
            }
        }
        songSelection=stage;
    }
    private Band newBand() {
        // Band folds a one-element array into 31 + value.
        return new Band(link,false,false,new int[]{roomKey()-31});
    }
    private void command(String action,String value) {
        if(action.equals("join")) {
            try {
                String[] fields=value.split(" ");
                openLan(Band.parseAddress(fields[0]),Integer.parseInt(fields[1]));
            } catch(IOException | SecurityException | IllegalArgumentException invalid) {
                networkError(invalid,"Check the host address, room code and local network.");
            }
            return;
        }
        if(action.equals("deletedSongs")) {
            prefs.edit().putStringSet(action,value.isEmpty()?Set.of():new TreeSet<>(Arrays.asList(value.trim().split(" ")))).apply();
            return;
        }
        runOnUiThread(() -> {
            if(isDestroyed() || isFinishing())return;
            switch(action) {
                case "restart": recreate(); break;
                case "exit": finish(); break;
                case "songFile":
                    songSelection=null;
                    if(value.equals("folder")) startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE),801);
                    else startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("audio/*"),800);
                    break;
                case "songExport":
                    songOutput=new File(value);
                    startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE),802);
                    break;
                case "folder":
                    startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
                        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),GAME_FOLDER);
                    break;
                case "pick": pickCartridge(value.equals("rb3")?SONG_FILES:CARTRIDGE); break;
                case "import": pickCartridge(SAVE_ACTION+(value.equals("extra")?3:2)); break;
                case "export":
                    startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("application/octet-stream")
                        .putExtra(Intent.EXTRA_TITLE,(europe?"BLRP":"BLRE")+"."+value),SAVE_ACTION+(value.equals("extra")?1:0));
                    break;
                default: prefs.edit().putString(action,value).apply();
            }
        });
    }
    @Override public void onBackPressed() {
        if(ready)pausePage();else finish();
    }

    private void transferResult(String message) {
        runOnUiThread(() -> {
            if(isDestroyed() || isFinishing())return;
            notice(message);
            transferring=false;
            play();
        });
    }

    private void transferSave(int choice,Uri uri) {
        transferring=true;
        pauseGame();
        boolean side=(choice&1)!=0;
        worker.execute(() -> {
            try {
                if(choice<2) {
                    byte[] data=save.exportFile(side);
                    try(OutputStream out=getContentResolver().openOutputStream(uri,"wt")) {
                        if(out==null)throw new IOException();
                        out.write(data);
                    }
                    transferResult(side?"Extra song data exported.":"DS save exported (512 bytes).");
                    return;
                }
                byte[] data;
                try(InputStream in=getContentResolver().openInputStream(uri)) {
                    data=SaveFiles.read(in,side?SaveFiles.EXTRA+4:SaveFiles.DS);
                }
                if(side)SaveFiles.validateExtra(data);else SaveFiles.validateBase(data);
                save.importFile(side,data);
                runOnUiThread(() -> {if(!isDestroyed() && !isFinishing())recreate();});
            } catch(IOException | SecurityException e) {
                transferResult(choice<2?"Could not export this file. Check that it exists and is writable.":
                    "Could not import this file. Check the file type and checksum.");
            }
        });
    }

    private static void hideBars(Window w) {
        WindowInsetsController bars = w.getInsetsController();
        if (bars != null) {
            bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            bars.hide(WindowInsets.Type.systemBars());
        }
    }

    private void syncDisplays() {
        Display target = null;
        if (ready && resumed) for (Display d : displays.getDisplays()) {
            if (d.getDisplayId() != getDisplay().getDisplayId() && d.getState() == Display.STATE_ON
                && d.getName().equalsIgnoreCase("Screen-2")) target = d;
        }
        if (second != null && second.isShowing() && target != null
            && second.getDisplay().getDisplayId() == target.getDisplayId()) return;

        if (pen != -1 && (second != null || target != null)) {
            pen = -1;
            input(keys|hat,-1,0);
        }
        if (second != null) second.dismiss();
        second = null;
        lower = null;
        if (target != null) {
            try {
                Presentation p = new Presentation(this,target);
                p.getWindow().setDecorFitsSystemWindows(false);
                p.getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE |
                                        WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                p.show();
                Panel panel = new Panel(p.getContext(),true);
                p.setContentView(panel);
                hideBars(p.getWindow());
                second = p;
                lower = panel;
            } catch (WindowManager.InvalidDisplayException e) {
                Log.w("BrickStage","Lower screen unavailable",e);
            }
        }
        if (main != null) main.requestRender();
    }

    @Override public void onDisplayAdded(int id) { syncDisplays(); }
    @Override public void onDisplayRemoved(int id) { syncDisplays(); }
    @Override public void onDisplayChanged(int id) { syncDisplays(); }

    private final class Panel extends GLSurfaceView implements GLSurfaceView.Renderer {
        private final boolean bottom;
        private final FrameCap cap=new FrameCap();
        private int appliedRate;
        private final Rect touch = new Rect();
        private int width,height;
        private volatile int drawnHeight;
        Panel(Context context, boolean bottom) {
            super(context);
            this.bottom = bottom;
            setContentDescription(bottom ? "DS touch screen" : "LEGO Rock Band");
            setEGLContextClientVersion(3);
            setRenderer(this);
            setRenderMode(RENDERMODE_WHEN_DIRTY);
        }
        void update(long now,boolean changed) {
            if (cap.due(now,fps,changed)) requestRender();
        }
        @Override public void onSurfaceCreated(GL10 gl, EGLConfig cfg) {
            if (!initPanel()) runOnUiThread(() -> {
                new AlertDialog.Builder(Game.this).setTitle("Display setup failed").setCancelable(false)
                    .setPositiveButton("Close",(d,w) -> finish()).show();
            });
        }
        @Override public void onSurfaceChanged(GL10 gl, int w, int h) {
            width=w; height=h;
            appliedRate=-1;
        }
        @Override public void onDrawFrame(GL10 gl) {
            int rate=fps;
            if (appliedRate!=rate) {
                Surface surface=getHolder().getSurface();
                if (surface.isValid()) {
                    try {
                        surface.setFrameRate(rate,Surface.FRAME_RATE_COMPATIBILITY_DEFAULT,
                            Surface.CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS);
                    } catch (IllegalArgumentException | IllegalStateException e) {
                        Log.w("BrickStage","Display rate hint unavailable",e);
                    }
                    appliedRate=rate;
                }
            }
            drawnHeight=drawPanel(width,height,bottom ? 1 : lower == null ? 2 : 0,layout);
        }
        @Override public boolean onTouchEvent(MotionEvent e) {
            if (!bottom && lower != null) return false;
            int area = bottom ? getWidth() : getWidth()/2;
            int w = Math.min(area,getHeight()*4/3), h=w*3/4;
            if(bottom && drawnHeight>0)h=drawnHeight;
            int left = (bottom ? 0 : area)+(area-w)/2, top=(getHeight()-h)/2;
            touch.set(left,top,left+w,top+h);
            int x = (int)e.getX(), y = (int)e.getY();
            if (!running || touch.isEmpty()) return false;
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN && !touch.contains(x,y)) return false;
            if (e.getActionMasked() == MotionEvent.ACTION_UP || e.getActionMasked() == MotionEvent.ACTION_CANCEL
                    || !touch.contains(x,y)) pen = -1;
            else {
                int row=bottom ? touchRow(y-touch.top,touch.width(),touch.height()) : (y-touch.top)*192/touch.height();
                pen=row<0 ? -1 : row*256+(x-touch.left)*256/touch.width();
            }
            input(keys|hat,pen,e.getEventTime());
            return true;
        }
    }

    private int button(int code) {
        switch (code) {
            case KEYCODE_BUTTON_A: return swapFace ? 2 : 1;
            case KEYCODE_BUTTON_B: return swapFace ? 1 : 2;
            case KEYCODE_BUTTON_X: return swapFace ? 2048 : 1024;
            case KEYCODE_BUTTON_Y: return swapFace ? 1024 : 2048;
            case KEYCODE_BUTTON_SELECT: return 4;
            case KEYCODE_BUTTON_START: return 8;
            case KEYCODE_DPAD_RIGHT: return 16;
            case KEYCODE_DPAD_LEFT: return 32;
            case KEYCODE_DPAD_UP: return 64;
            case KEYCODE_DPAD_DOWN: return 128;
            case KEYCODE_BUTTON_R1: return 256;
            case KEYCODE_BUTTON_L1: return 512;
            default: return 0;
        }
    }
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        int bit = button(e.getKeyCode());
        if (!running || bit == 0) return super.dispatchKeyEvent(e);
        if (e.getAction() == ACTION_DOWN) keys |= bit;
        else if (e.getAction() == ACTION_UP) keys &= ~bit;
        input(keys|hat,pen,e.getEventTime());
        return true;
    }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (!running || !e.isFromSource(InputDevice.SOURCE_JOYSTICK)) return super.dispatchGenericMotionEvent(e);
        for (int i = 0; i <= e.getHistorySize(); i++) {
            float x = i == e.getHistorySize() ? e.getAxisValue(MotionEvent.AXIS_HAT_X)
                : e.getHistoricalAxisValue(MotionEvent.AXIS_HAT_X,i);
            float y = i == e.getHistorySize() ? e.getAxisValue(MotionEvent.AXIS_HAT_Y)
                : e.getHistoricalAxisValue(MotionEvent.AXIS_HAT_Y,i);
            hat = (x < -.5f ? 32 : x > .5f ? 16 : 0) | (y < -.5f ? 64 : y > .5f ? 128 : 0);
            long time=i==e.getHistorySize()?e.getEventTime():e.getHistoricalEventTime(i);
            input(keys|hat,pen,time);
        }
        return true;
    }
}
