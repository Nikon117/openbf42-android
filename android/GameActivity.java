// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.Bundle;
import android.os.Build;
import android.hardware.display.DisplayManager;
import android.os.SystemClock;
import android.content.Context;
import android.content.Intent;
import android.provider.DocumentsContract;
import android.graphics.*;
import android.view.*;
import android.view.inputmethod.InputMethodManager;
import android.widget.*;
import android.media.MediaPlayer;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.text.InputFilter;
import android.text.InputType;
import android.util.Log;
import java.io.*;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.concurrent.ConcurrentLinkedQueue;
import java.util.concurrent.locks.LockSupport;
import java.util.zip.CRC32;
import static org.openbf42.mobile.MobileConfig.*;

public final class GameActivity extends Activity implements SurfaceHolder.Callback,DisplayManager.DisplayListener {
    static { System.loadLibrary("openbf42"); }
    private native long create(String root);
    private native void attach(long ptr,Surface surface);
    private native int tick(long ptr,float[] controls);
    private native void input(long ptr,int phase,float x,float y);
    private native void submit(long ptr,String text);
    private native void destroy(long ptr);
    private native void sound(long ptr,boolean enabled);
    private native int[] frameThreads(long ptr);
    int[] frameThreadsForHints(){return frameThreads(ptr);}
    private native void refreshMods(long ptr);
    private native String parkRows(long ptr);
    private native boolean visitBay(long ptr,int index);
    private static final int VEHICLE_PARK=128;
    private VehiclePicker picker;
    private boolean pickerPending;

    private FrameLayout root;
    private SurfaceView screen;
    private Touch touch;
    private GyroInput gyro;
    private PhoneHaptics haptics;
    private volatile MobileConfig config;
    private volatile boolean settingsOpen;
    private MobilePanel panel;
    private volatile int displayFps;
    private volatile int refreshHz=60;
    private final FramePacer pacer=new FramePacer();
    private int maximumHz=60,bufferWidth,bufferHeight;
    private DisplayManager displays;
    private LinearLayout progress;
    private ProgressBar progressBar;
    private TextView status;
    private AudioManager audioManager;
    private AudioFocusRequest focusRequest;
    private volatile boolean hasAudioFocus;
    private int focusSession;
    private int musicFailures;
    private MediaPlayer music;
    private BinkMusic bink;
    private VideoView video;
    private String currentTrack="";
    private boolean loopTrack=true;
    private volatile Surface surface;
    private volatile int serial=0,mode=-2;
    private volatile boolean active,closed,editing,inMovie;
    private volatile boolean importing;
    private static final int IMPORT_MOD=42;
    private int nativeWidth,nativeHeight;
    private boolean nativeBuffer;
    private final ConcurrentLinkedQueue<Runnable> events=new ConcurrentLinkedQueue<>();
    private long ptr;
    private File game;
    private boolean externalOnly,startPending=true;
    private volatile boolean engineReady;
    private volatile boolean muted;
    private static final String TAG="OpenBF42";

    private void immersive(){
        if(engineReady)getWindow().getDecorView().setSystemUiVisibility(5894);
    }
    @Override protected void onCreate(Bundle state){
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        immersive();
        if(Build.VERSION.SDK_INT>=28){
            WindowManager.LayoutParams p=getWindow().getAttributes();
            p.layoutInDisplayCutoutMode=WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(p);
        }
        audioManager=getSystemService(AudioManager.class);
        game=GameDocuments.gameDirectory(this);
        displays=getSystemService(DisplayManager.class);
        root=new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        screen=new SurfaceView(this);
        screen.getHolder().addCallback(this);
        root.addView(screen);
        config=MobileConfig.load(getSharedPreferences("mobile",MODE_PRIVATE));
        gyro=new GyroInput(this,getWindowManager().getDefaultDisplay());
        gyro.calibration(config);
        haptics=new PhoneHaptics(this);
        touch=new Touch(this);
        root.addView(touch);
        progress=new LinearLayout(this);
        progress.setOrientation(LinearLayout.VERTICAL);
        progress.setGravity(Gravity.CENTER);
        progress.setBackgroundColor(0xff11130f);
        status=new TextView(this);
        status.setText("OpenBF42");status.setTextColor(0xffe4e6d1);status.setTextSize(18);
        progress.addView(status);
        progressBar=new ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(1000);
        progress.addView(progressBar,(int)(getResources().getDisplayMetrics().widthPixels*.45),-2);
        root.addView(progress);
        setContentView(root);
    }
    @Override public void surfaceCreated(SurfaceHolder h){}
    @Override public void surfaceChanged(SurfaceHolder h,int format,int w,int height){
        if(surface!=h.getSurface()||w!=bufferWidth||height!=bufferHeight){
            surface=h.getSurface();bufferWidth=w;bufferHeight=height;serial++;
        }
        requestDisplayRate();
    }
    @Override public void surfaceDestroyed(SurfaceHolder h){surface=null;serial++;}
    @Override public void onDisplayAdded(int id){}
    @Override public void onDisplayRemoved(int id){}
    @Override public void onDisplayChanged(int id){
        Display display=getWindowManager().getDefaultDisplay();
        if(id==display.getDisplayId()){
            refreshHz=Math.round(display.getRefreshRate());
            if(touch!=null)touch.invalidate();
        }
    }
    private void requestDisplayRate(){
        Display display=getWindowManager().getDefaultDisplay();
        Display.Mode current=display.getMode(),best=current,highest=current;
        for(Display.Mode m:display.getSupportedModes()){
            long pixels=(long)m.getPhysicalWidth()*m.getPhysicalHeight();
            long largest=(long)highest.getPhysicalWidth()*highest.getPhysicalHeight();
            if(pixels>largest||(pixels==largest&&m.getRefreshRate()>highest.getRefreshRate()))highest=m;
            if(m.getPhysicalWidth()==current.getPhysicalWidth()&&m.getPhysicalHeight()==current.getPhysicalHeight()
                    &&m.getRefreshRate()>best.getRefreshRate())best=m;
        }
        boolean full=config.quality==0&&!isInMultiWindowMode();
        int width=Math.max(highest.getPhysicalWidth(),highest.getPhysicalHeight());
        int height=Math.min(highest.getPhysicalWidth(),highest.getPhysicalHeight());
        if(full)best=highest;
        if(full!=nativeBuffer||full&&(width!=nativeWidth||height!=nativeHeight)){
            nativeBuffer=full;
            if(full)screen.getHolder().setFixedSize(width,height);
            else screen.getHolder().setSizeFromLayout();
        }
        nativeWidth=width;nativeHeight=height;
        refreshHz=Math.round(display.getRefreshRate());
        maximumHz=Math.round(best.getRefreshRate());
        boolean match=active&&(mode==1||mode==2||mode==5||mode==6);
        pacer.enable(match&&!settingsOpen&&!editing&&!inMovie);
        float wanted=match?(config.limit==0?best.getRefreshRate():Math.min(config.limit,best.getRefreshRate())):0;
        WindowManager.LayoutParams lp=getWindow().getAttributes();
        int modeId=match&&((config.limit==0&&Build.VERSION.SDK_INT<30)||
            (full&&config.limit==0))?best.getModeId():0;
        if(lp.preferredDisplayModeId!=modeId||lp.preferredRefreshRate!=wanted){
            lp.preferredDisplayModeId=modeId;
            lp.preferredRefreshRate=wanted;
            getWindow().setAttributes(lp);
        }
        Surface target=surface;
        if(Build.VERSION.SDK_INT>=30&&target!=null&&target.isValid()){
            try{target.setFrameRate(wanted,Surface.FRAME_RATE_COMPATIBILITY_DEFAULT);}
            catch(IllegalArgumentException|IllegalStateException ex){Log.w(TAG,"Refresh request declined",ex);}
        }
        Log.i(TAG,"Refresh requested "+wanted+" Hz, active "+refreshHz+" Hz, available "+maximumHz+" Hz");
    }
    private boolean canPlay(){return active&&!closed&&!muted&&hasAudioFocus&&!inMovie;}
    private void syncPlayback(){
        if(closed)return;
        boolean play=canPlay();
        if(music!=null)try{
            if(play&&!music.isPlaying())music.start();
            else if(!play&&music.isPlaying())music.pause();
        }catch(IllegalStateException e){retryMusic(music);}
        else if(play&&bink==null&&!currentTrack.isEmpty()&&musicFailures<3)startMusic();
        if(bink!=null)bink.enable(play);
        if(video!=null){
            if(active&&hasAudioFocus)video.start();else video.pause();
        }
    }
    private void requestGameAudio(){
        if(!engineReady||!active||closed||focusRequest!=null)return;
        final int session=++focusSession;
        focusRequest=new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
            .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
            .setAcceptsDelayedFocusGain(true).setWillPauseWhenDucked(true)
            .setOnAudioFocusChangeListener(change->{
                if(session!=focusSession||!active||closed)return;
                hasAudioFocus=change==AudioManager.AUDIOFOCUS_GAIN;
                if(!hasAudioFocus)haptics.cancel();
                if(change==AudioManager.AUDIOFOCUS_LOSS)releaseGameAudio();
                Log.i(TAG,"Game audio focus change "+change);
                syncPlayback();
            }).build();
        int result=audioManager.requestAudioFocus(focusRequest);
        hasAudioFocus=result==AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        if(result==AudioManager.AUDIOFOCUS_REQUEST_FAILED)releaseGameAudio();
        Log.i(TAG,"Game audio focus request "+result);
        syncPlayback();
    }
    private void releaseGameAudio(){
        ++focusSession;
        hasAudioFocus=false;
        if(focusRequest!=null){
            audioManager.abandonAudioFocusRequest(focusRequest);
            focusRequest=null;
        }
    }
    @Override public void onWindowFocusChanged(boolean focused){
        super.onWindowFocusChanged(focused);
        if(focused){immersive();requestGameAudio();}
    }
    @Override protected void onResume(){
        super.onResume();active=true;immersive();updateGyro();
        if(startPending){
            startPending=false;
            new Thread(null,this::engine,"OpenBF42",16*1024*1024).start();
        }
        displays.registerDisplayListener(this,null);requestDisplayRate();
        musicFailures=0;
        requestGameAudio();
    }
    @Override protected void onPause(){
        active=false;touch.reset();gyro.enable(false);haptics.cancel();
        displays.unregisterDisplayListener(this);requestDisplayRate();
        syncPlayback();releaseGameAudio();
        super.onPause();
    }
    @Override protected void onDestroy(){
        releaseGameAudio();
        closed=true;gyro.enable(false);haptics.cancel();pacer.enable(false);
        if(music!=null){music.release();music=null;}
        if(bink!=null){bink.close();bink=null;}
        if(video!=null)video.stopPlayback();
        super.onDestroy();
    }
    @Override public void onBackPressed(){
        if(importing)return;
        if(picker!=null){closePicker(-1);return;}
        if(panel!=null){panel.back();return;}
        if(inMovie){stopIntro();return;}
        if(mode==-2){finish();return;}
        events.add(()->input(ptr,3,0,0));
    }
    private void updateGyro(){
        gyro.enable(active&&!settingsOpen&&!inMovie&&!editing&&(mode==2||mode==5)&&config.gyro!=0,
            mode==5&&touch.profile==AIR);
    }
    private void requestPicker(){
        if(pickerPending||settingsOpen||closed||!active||(mode!=2&&mode!=5)||(touch.flags&VEHICLE_PARK)==0)return;
        pickerPending=true;touch.reset();
        events.add(()->{
            String table=parkRows(ptr);
            runOnUiThread(()->{
                pickerPending=false;
                if(table==null||closed||!active||settingsOpen||editing||(mode!=2&&mode!=5))return;
                settingsOpen=true;touch.reset();touch.setVisibility(View.INVISIBLE);
                haptics.cancel();pacer.enable(false);updateGyro();
                picker=new VehiclePicker(this,table,this::closePicker);
                root.addView(picker,new FrameLayout.LayoutParams(-1,-1));picker.requestFocus();
            });
        });
    }
    private void closePicker(int index){
        if(picker==null)return;
        picker.hideKeyboard();root.removeView(picker);picker=null;
        if(index>=0)events.add(()->{
            if(!visitBay(ptr,index))runOnUiThread(()->{
                if(!closed)Toast.makeText(this,"Vehicle unavailable. Please try again.",Toast.LENGTH_SHORT).show();
            });
        });
        touch.reset();touch.setVisibility(View.VISIBLE);displayFps=0;settingsOpen=false;
        immersive();updateGyro();requestDisplayRate();
    }
    private void openSettings(){
        if(mode<0||editing||inMovie||settingsOpen||!active||mode==3)return;
        settingsOpen=true;haptics.cancel();pacer.enable(false);touch.reset();updateGyro();touch.setVisibility(View.INVISIBLE);
        panel=new MobilePanel(this,config,gyro.available(),refreshHz,maximumHz,
            nativeWidth+" × "+nativeHeight,touch.profile,this::closeSettings);
        root.addView(panel,new FrameLayout.LayoutParams(-1,-1));
    }
    private void manageFiles(){
        File mods=new File(game,"Mods");
        new AlertDialog.Builder(this).setTitle("Game files and mods")
            .setMessage("OpenBF42 reads game files from\n\n"+mods.getAbsolutePath()+
                "\n\nSelect OpenBF42 in your Files app or import a mod folder that contains init.con. Select the mod in CUSTOM GAME and choose ACTIVATE. Restart the game after editing files in use.")
            .setPositiveButton("Import mod",(d,i)->{
                Intent pick=new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                pick.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                try{startActivityForResult(pick,IMPORT_MOD);}
                catch(android.content.ActivityNotFoundException ex){Toast.makeText(this,"No file picker available.",Toast.LENGTH_LONG).show();}
            })
            .setNeutralButton("Open folder",(d,i)->{
                Intent browse=new Intent(Intent.ACTION_VIEW,DocumentsContract.buildRootUri(GameDocuments.AUTHORITY,GameDocuments.ROOT));
                try{startActivity(browse);}
                catch(android.content.ActivityNotFoundException ex){
                    Intent picker=new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
                    picker.putExtra(DocumentsContract.EXTRA_INITIAL_URI,DocumentsContract.buildDocumentUri(GameDocuments.AUTHORITY,GameDocuments.ROOT));
                    try{startActivity(picker);}catch(android.content.ActivityNotFoundException missing){
                        Toast.makeText(this,"No file picker available. Open the folder from a computer.",Toast.LENGTH_LONG).show();
                    }
                }
            }).setNegativeButton("Back",null).show();
    }
    @Override protected void onActivityResult(int code,int result,Intent data){
        super.onActivityResult(code,result,data);
        if(code!=IMPORT_MOD||result!=RESULT_OK||data==null||data.getData()==null)return;
        importing=true;progressBar.setIndeterminate(true);status.setText("Importing mod…");
        progress.setVisibility(View.VISIBLE);progress.bringToFront();
        new Thread(()->{
            String message;
            try{
                String dir=new ModImport(getContentResolver(),data.getData()).run(game);
                getContentResolver().notifyChange(DocumentsContract.buildChildDocumentsUri(GameDocuments.AUTHORITY,GameDocuments.ROOT),null);
                message="Imported "+dir+". Activate it in CUSTOM GAME.";
            }catch(Exception e){message="Import failed. "+e.getMessage();}
            final String text=message;
            runOnUiThread(()->{
                importing=false;if(closed)return;
                events.add(()->refreshMods(ptr));
                progress.setVisibility(View.GONE);progressBar.setIndeterminate(false);
                Toast.makeText(this,text,Toast.LENGTH_LONG).show();
            });
        },"OpenBF42-ModImport").start();
    }
    private void closeSettings(MobileConfig applied){
        if(panel==null)return;
        if(applied!=null){
            applied.save(getSharedPreferences("mobile",MODE_PRIVATE));
            config=applied;gyro.calibration(applied);touch.show=true;
        }
        root.removeView(panel);panel=null;touch.reset();displayFps=0;
        touch.setVisibility(View.VISIBLE);
        settingsOpen=false;immersive();updateGyro();requestDisplayRate();
    }
    private void changedMode(int next){
        if(next!=2&&next!=5)haptics.cancel();
        displayFps=0;
        progress.setVisibility(View.GONE);touch.reset();updateGyro();requestDisplayRate();
        if(next==0&&!externalOnly){
            android.content.SharedPreferences prefs=getSharedPreferences("mobile",MODE_PRIVATE);
            if(!prefs.getBoolean("hint2",false)){
                Toast.makeText(this,"Hold the top left corner to open Mobile Settings.",Toast.LENGTH_LONG).show();
                prefs.edit().putBoolean("hint2",true).apply();
            }
        }
    }

    private void extract() throws IOException {
        // Keep the directory hierarchy intact for RFA patch ordering. Never
        // overwrite edited assets or directories installed by the player.
        if(!game.isDirectory()&&!game.mkdirs())throw new IOException("Could not create the game folder.");
        File oldRoot=new File(getFilesDir(),"Game");
        File legacyPrefs=new File(oldRoot,"mobile.cfg"),prefsFile=new File(game,"mobile.cfg");
        if(legacyPrefs.isFile()&&!prefsFile.exists())
            java.nio.file.Files.copy(legacyPrefs.toPath(),prefsFile.toPath());
        ArrayList<String[]> files=new ArrayList<>();
        long total=0;
        for(String manifest : new String[]{"index.txt","training.txt"})
        try(BufferedReader reader=new BufferedReader(new InputStreamReader(getAssets().open(manifest),"UTF-8"))){
            String line;
            while((line=reader.readLine())!=null){
                String[] item=line.split(" ",3);
                if(item.length!=3||item[2].contains("..")||item[2].startsWith("/"))throw new IOException("Bad asset index");
                total+=Long.parseLong(item[1]);files.add(item);
            }
        }
        // A base APK can be populated before signing without regenerating
        // the manifests. Use the ZIP directory, without scanning file contents.
        if(files.isEmpty()){
            String prefix="assets/Game/";
            try(java.util.zip.ZipFile apk=new java.util.zip.ZipFile(getApplicationInfo().sourceDir)){
                java.util.Enumeration<? extends java.util.zip.ZipEntry> entries=apk.entries();
                while(entries.hasMoreElements()){
                    java.util.zip.ZipEntry entry=entries.nextElement();
                    if(entry.isDirectory()||!entry.getName().startsWith(prefix))continue;
                    String path=entry.getName().substring(prefix.length());
                    if(path.isEmpty()||path.contains("..")||path.startsWith("/")||path.indexOf('\\')>=0)
                        throw new IOException("Bad game asset path");
                    files.add(new String[]{Long.toString(entry.getCrc()),Long.toString(entry.getSize()),path});
                    total+=entry.getSize();
                }
            }
            if(files.isEmpty()){
                externalOnly=true;
                // Let players merge the original PC folders, or copy bf1942
                // into the existing Mods root in the Android Files app.
                for(String folder:new String[]{"Mods","Movies"})new File(game,folder).mkdirs();
                getContentResolver().notifyChange(DocumentsContract.buildRootsUri(GameDocuments.AUTHORITY),null);
                return;
            }
        }
        long done=0,last=0;
        byte[] buf=new byte[256*1024];
        android.content.SharedPreferences prefs=getSharedPreferences("game-files-v3",0);
        for(String[] item:files){
            if(closed)return;
            String path=item[2];File file=new File(game,path);
            long size=Long.parseLong(item[1]),crc=Long.parseLong(item[0]);
            if(file.isFile()){
                long oldCRC=prefs.getLong(path,-1);
                if(oldCRC==crc||oldCRC<0||file.length()!=prefs.getLong("bytes/"+path,-1)){
                    done+=size;continue;
                }
                CRC32 current=new CRC32();
                try(InputStream in=new FileInputStream(file)){
                    int count;while((count=in.read(buf))!=-1)current.update(buf,0,count);
                }
                if(current.getValue()!=oldCRC){done+=size;continue;}
            }
            File parent=file.getParentFile();
            if(!parent.isDirectory()&&!parent.mkdirs())throw new IOException("Could not create the game folder.");
            File tmp=File.createTempFile(".ob42-",".part",parent);
            CRC32 check=new CRC32();
            try{
            try(InputStream in=getAssets().open("Game/"+path,android.content.res.AssetManager.ACCESS_STREAMING);
                FileOutputStream out=new FileOutputStream(tmp)){
                int n;
                while((n=in.read(buf))!=-1){
                    if(closed)return;
                    check.update(buf,0,n);out.write(buf,0,n);done+=n;
                    if(SystemClock.uptimeMillis()-last>150){
                        last=SystemClock.uptimeMillis();
                        final int value=(int)(done*1000/total);
                        runOnUiThread(()->{
                            status.setText("Preparing game files    "+value/10+"%");
                            progressBar.setProgress(value);
                        });
                    }
                }
            }
            if(tmp.length()!=size||check.getValue()!=crc||!tmp.renameTo(file))
                throw new IOException("Could not verify game file  "+file.getName());
            prefs.edit().putLong(path,crc).putLong("bytes/"+path,size).apply();
            }finally{if(tmp.exists())tmp.delete();}
            // Only retire byte-identical, installer-owned v2 duplicates.
            File old=new File(oldRoot,path);
            if(!oldRoot.equals(game)&&old.isFile()&&old.length()==size&&getSharedPreferences("files",0).getLong(path,-1)==crc){
                CRC32 prior=new CRC32();
                try(InputStream in=new FileInputStream(old)){
                    int n;while((n=in.read(buf))!=-1)prior.update(buf,0,n);
                }
                if(prior.getValue()==crc)old.delete();
            }
        }
        getContentResolver().notifyChange(DocumentsContract.buildRootsUri(GameDocuments.AUTHORITY),null);
    }

    // No picker or background watcher. A missing install can be checked
    // again on the next launch or after returning from the Files app.
    private void showGameFolder(){
        runOnUiThread(()->{
            if(closed)return;
            startPending=true;
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            status.setGravity(Gravity.CENTER);
            String path=game.getAbsolutePath().replaceFirst("^/storage/emulated/[0-9]+/","");
            status.setText("OpenBF42\n\nCopy your Battlefield 1942 folders (Mods and Movies) to\n"
                +path+"/\n\nThen reopen OpenBF42.");
            progressBar.setVisibility(View.GONE);
        });
    }

    private void engine(){
        try{
            extract();
            if(closed)return;
            if(externalOnly&&!new File(game,"Mods/bf1942/init.con").isFile()){
                showGameFolder();return;
            }
            try{ptr=create(game.getAbsolutePath());}
            catch(RuntimeException e){
                if(!externalOnly)throw e;
                Log.w(TAG,"Cannot open local game files",e);
                showGameFolder();return;
            }
            if(closed)return;
            engineReady=true;
            Log.i(TAG,"Game data ready at "+game.getAbsolutePath());
            runOnUiThread(()->{
                if(closed)return;
                getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                status.setText("OpenBF42");progressBar.setVisibility(View.VISIBLE);
                progressBar.setProgress(1000);immersive();requestGameAudio();
            });
            int attached=-1,lastMode=-2;
            boolean paused=false,audible=false;
            long previous=0,start=0;
            int count=0;
            float[] io=new float[31];
            while(!closed){
                int version=serial;
                Surface current=surface;
                if(current==null||!current.isValid()||!active||inMovie||editing||settingsOpen){
                    if(!paused){sound(ptr,false);audible=false;pacer.release();paused=true;}
                    if(attached!=-1&&current==null){attach(ptr,null);attached=-1;}
                    if(editing&&active){
                        Runnable e=events.poll();if(e!=null)e.run();
                    }
                    SystemClock.sleep(25);continue;
                }
                if(attached!=version){attach(ptr,current);attached=version;}
                boolean playback=canPlay();
                if(paused||audible!=playback){sound(ptr,playback);audible=playback;}
                if(paused){paused=false;start=previous=0;count=0;}
                try{
                    Runnable e;
                    while((e=events.poll())!=null)e.run();
                    MobileConfig options=config;
                    touch.sample(io,options);
                    gyro.sample(io,options);
                    io[9]=options.assist*.01f;io[10]=options.quality;
                    io[11]=options.limit>0?Math.min(options.limit,refreshHz):refreshHz;
                    io[12]=options.bots;
                    for(int i=0;i<5;i++){
                        io[13+i]=options.sensitivity[i]*.01f;
                        io[18+i]=options.gyroSensitivity[i]*.01f;
                    }
                    io[23]=haptics.available()&&hasAudioFocus?options.vibration:0;
                    io[28]=options.flightAutoCenter?1:0;
                    int next=tick(ptr,io);
                    if((next==2||next==5)&&io[23]>0&&io[3]>0){
                        final int fire=(int)io[3];
                        final long issued=SystemClock.uptimeMillis();
                        final int generation=haptics.generation();
                        runOnUiThread(()->{
                            if(active&&!closed&&hasAudioFocus&&!settingsOpen&&!inMovie&&!editing&&
                                (mode==2||mode==5)&&generation==haptics.generation()&&SystemClock.uptimeMillis()-issued<120)
                                haptics.pulse(fire,config.vibration);
                        });
                    }
                    if(next==2||next==5||next==6)touch.scene((int)io[1],(int)io[2],(int)io[29],(int)io[30]);
                    else if(next!=lastMode)touch.leavePlay();
                    if(next<0){runOnUiThread(this::finish);break;}
                    if(next==4){
                        inMovie=true;runOnUiThread(this::playIntro);continue;
                    }
                    if(lastMode!=next){
                        mode=lastMode=next;
                        runOnUiThread(()->changedMode(next));
                        start=0;count=0;
                    }
                    boolean inGame=next==1||next==2||next==5||next==6;
                    if(inGame)pacer.report(this,(int)io[11],(long)io[0]);
                    else pacer.release();
                    int cap=next==0?25:next==3?30:options.limit;
                    boolean paced=inGame&&pacer.await(cap,refreshHz,previous);
                    long now=System.nanoTime();
                    if(!paced&&cap>0){
                        long wait=previous+1_000_000_000L/cap-now;
                        if(wait>0)LockSupport.parkNanos(wait);
                        now=System.nanoTime();
                    }
                    previous=now;
                    if(options.fps&&(next==2||next==5)){
                        if(start==0)start=now;
                        else{
                            count++;
                            if(now-start>=850_000_000L){
                                displayFps=Math.round(count*1e9f/(now-start));
                                start=now;count=0;touch.postInvalidateOnAnimation();
                            }
                        }
                    }
                }catch(RuntimeException ex){
                    if(version!=serial||surface==null)continue;
                    Log.e(TAG,"Frame",ex);
                    mode=lastMode=-3;
                    editing=true;runOnUiThread(()->showError(ex,false));
                }
            }
        }catch(Throwable e){Log.e(TAG,"Startup",e);runOnUiThread(()->showError(e,true));}
        finally{pacer.release();if(ptr!=0)destroy(ptr);}
    }
    private void showError(Throwable e,boolean fatal){
        if(closed||isFinishing())return;
        new AlertDialog.Builder(this).setTitle("OpenBF42").setMessage(e.getMessage())
            .setCancelable(false).setPositiveButton(android.R.string.ok,(d,i)->{
                if(fatal)finish();else editing=false;
            }).show();
    }
    private void onLoad(){runOnUiThread(()->{mode=3;touch.reset();});}
    private void onMusic(String path,boolean loop){runOnUiThread(()->track(path,loop));}
    private void onEdit(String value,int limit,boolean numeric){
        editing=true;
        runOnUiThread(()->{
            if(closed)return;
            EditText edit=new EditText(this);
            edit.setSingleLine(true);edit.setText(value);edit.selectAll();
            edit.setFilters(new InputFilter[]{new InputFilter.LengthFilter(limit)});
            if(numeric)edit.setInputType(InputType.TYPE_CLASS_NUMBER);
            AlertDialog dialog=new AlertDialog.Builder(this).setView(edit)
                .setPositiveButton(android.R.string.ok,(d,i)->finishEdit(edit.getText().toString()))
                .setNegativeButton(android.R.string.cancel,(d,i)->finishEdit(value))
                .setOnCancelListener(d->finishEdit(value)).create();
            dialog.show();edit.requestFocus();
            edit.setOnEditorActionListener((v,action,event)->{
                finishEdit(edit.getText().toString());dialog.dismiss();return true;
            });
            edit.postDelayed(()->getSystemService(InputMethodManager.class).showSoftInput(edit,0),120);
        });
    }
    private void finishEdit(String value){
        events.add(()->{submit(ptr,value);editing=false;});immersive();
    }
    private void track(String name,boolean loop){
        if(closed||(currentTrack.equals(name)&&loopTrack==loop))return;
        currentTrack=name;loopTrack=loop;musicFailures=0;
        if(music!=null){music.release();music=null;}
        if(bink!=null){bink.close();bink=null;}
        if(!name.isEmpty())startMusic();
    }
    private void retryMusic(MediaPlayer player){
        if(player!=music||closed)return;
        if(music!=null)music.release();
        music=null;
        final String name=currentTrack;
        if(++musicFailures<3)root.postDelayed(()->{
            if(name.equals(currentTrack)&&canPlay()&&music==null&&bink==null)startMusic();
        },600);
    }
    private void startMusic(){
        String name=currentTrack;
        if(name.isEmpty()||closed)return;
        if(name.toLowerCase(java.util.Locale.ROOT).endsWith(".bik")){
            bink=new BinkMusic(name,canPlay(),loopTrack);return;
        }
        try{
            music=new MediaPlayer();
            music.setOnErrorListener((player,what,extra)->{retryMusic(player);return true;});
            music.setDataSource(name);
            music.setLooping(loopTrack);music.setVolume(.6f,.6f);music.prepare();
            if(canPlay())music.start();
        }catch(Exception e){Log.w(TAG,"Music",e);retryMusic(music);}
    }
    private void playIntro(){
        File mp4=new File(game,"Media/intro.mp4");
        if(!mp4.isFile()){stopIntro();return;}
        syncPlayback();
        video=new VideoView(this);video.setZOrderOnTop(true);
        video.setAudioFocusRequest(AudioManager.AUDIOFOCUS_NONE);
        root.addView(video,new FrameLayout.LayoutParams(-1,-1,Gravity.CENTER));
        video.setVideoPath(mp4.getPath());
        video.setOnCompletionListener(v->stopIntro());
        video.setOnErrorListener((v,a,b)->{stopIntro();return true;});
        video.setOnTouchListener((v,e)->{if(e.getActionMasked()==MotionEvent.ACTION_DOWN)stopIntro();return true;});
        syncPlayback();
    }
    private void stopIntro(){
        if(video!=null){video.stopPlayback();root.removeView(video);video=null;}
        inMovie=false;immersive();syncPlayback();
    }

    @Override public boolean onKeyDown(int code,KeyEvent e){
        if(code==KeyEvent.KEYCODE_BACK)return super.onKeyDown(code,e);
        if(picker!=null){
            if(code==KeyEvent.KEYCODE_ESCAPE)closePicker(-1);
            return true;
        }
        if(code==KeyEvent.KEYCODE_F8&&e.getRepeatCount()==0&&(mode==2||mode==5)&&(touch.flags&VEHICLE_PARK)!=0){
            requestPicker();return true;
        }
        if(code==KeyEvent.KEYCODE_F9&&e.getRepeatCount()==0){
            if(panel==null)openSettings();else panel.back();return true;
        }
        if(panel!=null){if(code==KeyEvent.KEYCODE_ESCAPE)panel.back();return true;}
        if(code==KeyEvent.KEYCODE_M&&mode==0){
            if(e.getRepeatCount()==0){
                muted=!muted;
                if(!muted)requestGameAudio();
                syncPlayback();
            }
            return true;
        }
        if(mode==5&&code>=KeyEvent.KEYCODE_1&&code<=KeyEvent.KEYCODE_9){
            if(e.getRepeatCount()==0)touch.selectNumber(code-KeyEvent.KEYCODE_1+1);
            return true;
        }
        if(code==KeyEvent.KEYCODE_ESCAPE){onBackPressed();return true;}
        if(code==KeyEvent.KEYCODE_F10){if(e.getRepeatCount()==0)touch.toggleKeys();return true;}
        if((code==KeyEvent.KEYCODE_SHIFT_LEFT||code==KeyEvent.KEYCODE_SHIFT_RIGHT)&&e.getRepeatCount()>0)return true;
        return touch.key(code,true)||super.onKeyDown(code,e);
    }
    @Override public boolean onKeyUp(int code,KeyEvent e){
        return touch.key(code,false)||super.onKeyUp(code,e);
    }

    // Separate input surface. No Android widgets cover the game's menu or deployment graph.
    private final class Touch extends View {
        final Paint pen=new Paint(Paint.ANTI_ALIAS_FLAG);
        final HashMap<Integer,Integer> pointers=new HashMap<>();
        final Runnable holdSettings=GameActivity.this::openSettings;
        int move=-1,look=-1,held,pressed,buttons,keys;
        float mx,my,px,py,dx,dy,s=1,span=960,height=540;
        boolean show=true,crouching=false,walking=false;
        private int touchHeld(){
            int toggles=(crouching?ACTION[CROUCH]:0)|(walking?ACTION[WALK]:0);
            return held|(profile==FOOT?toggles:0);
        }
        private void toggleWalk(){walking=!walking;postInvalidateOnAnimation();}
        Touch(Context context){super(context);setFocusableInTouchMode(true);pen.setTextAlign(Paint.Align.CENTER);}
        synchronized void reset(){
            cancelSeatGesture();seatRequest=0;crouching=walking=false;
            move=look=-1;held=pressed=keys=buttons=0;mx=my=dx=dy=0;
            pointers.clear();removeCallbacks(holdSettings);gyro.reset();invalidate();
        }
        synchronized void sample(float[] data,MobileConfig options){
            float yaw=((held&524288)!=0?1:0)-((held&1048576)!=0?1:0);
            data[0]=Math.max(-1,Math.min(1,mx+yaw+((keys&8)!=0?1:0)-((keys&4)!=0?1:0)));
            data[1]=Math.max(-1,Math.min(1,my+((keys&1)!=0?1:0)-((keys&2)!=0?1:0)));
            data[2]=dx;data[3]=options.invertTouch?-dy:dy;data[4]=touchHeld()|buttons;data[5]=pressed;
            data[29]=seatRequest!=0?seatRequest:seatPointer>=0||seatsOpen?-1:0;
            data[30]=seatContext;
            dx=dy=0;pressed=seatRequest=0;
        }
        synchronized boolean key(int code,boolean down){
            int flag=0,axis=0;
            switch(code){
                case KeyEvent.KEYCODE_W:axis=1;break;
                case KeyEvent.KEYCODE_S:axis=2;break;
                case KeyEvent.KEYCODE_A:axis=4;break;
                case KeyEvent.KEYCODE_D:axis=8;break;
                case KeyEvent.KEYCODE_BUTTON_R2:case KeyEvent.KEYCODE_CTRL_LEFT:flag=1;break;
                case KeyEvent.KEYCODE_BUTTON_L2:flag=2;break;
                case KeyEvent.KEYCODE_SPACE:case KeyEvent.KEYCODE_BUTTON_A:flag=4;break;
                case KeyEvent.KEYCODE_9:
                    if(down&&(mode!=2||profile!=FOOT))return false;
                    flag=ACTION[PARACHUTE];break;
                case KeyEvent.KEYCODE_E:flag=8;break;
                case KeyEvent.KEYCODE_N:flag=8192;break;
                case KeyEvent.KEYCODE_T:flag=2097152;break;
                case KeyEvent.KEYCODE_F:flag=16384;break;
                case KeyEvent.KEYCODE_L:flag=32768;break;
                case KeyEvent.KEYCODE_SHIFT_LEFT:case KeyEvent.KEYCODE_SHIFT_RIGHT:
                    if(mode==2&&profile==FOOT){if(down)toggleWalk();return true;}
                    flag=ACTION[LOOK];break;
                case KeyEvent.KEYCODE_BUTTON_R1:flag=131072;break;
                case KeyEvent.KEYCODE_BUTTON_L1:flag=262144;break;
                case KeyEvent.KEYCODE_R:flag=16;break;
                case KeyEvent.KEYCODE_Q:flag=32;break;
                case KeyEvent.KEYCODE_C:flag=64;break;
                case KeyEvent.KEYCODE_Z:flag=128;break;
                case KeyEvent.KEYCODE_G:flag=256;break;
                case KeyEvent.KEYCODE_ENTER:flag=1024;break;
                case KeyEvent.KEYCODE_M:flag=2048;break;
                case KeyEvent.KEYCODE_TAB:flag=4096;break;
                default:return false;
            }
            if(down&&profile==FOOT&&crouching&&(flag&(ACTION[JUMP]|ACTION[PRONE]|ACTION[CROUCH]))!=0){
                crouching=false;postInvalidateOnAnimation();
            }
            if(down){keys|=axis;pressed|=flag&~buttons;buttons|=flag;}
            else{keys&=~axis;buttons&=~flag;}
            return true;
        }
        private final SeatStrip seatStrip=new SeatStrip();
        private int seatPointer=-1,seatAction,seatContext,seatRequest,seatHover,seatMask;
        private float seatX,seatY;
        private boolean seatsOpen;
        private final Runnable showSeats=()->{
            synchronized(this){
                if(seatPointer<0||mode!=5||seatContext==0)return;
                seatsOpen=true;
                invalidate();
            }
        };
        private final Runnable dismissSeats=()->{
            synchronized(this){cancelSeatGesture();invalidate();}
        };
        private void cancelSeatGesture(){
            removeCallbacks(showSeats);removeCallbacks(dismissSeats);
            seatPointer=-1;seatsOpen=false;seatHover=seatAction=0;
        }
        synchronized void selectNumber(int number){
            if(mode==5&&seatContext!=0)seatRequest=number;
            cancelSeatGesture();postInvalidateOnAnimation();
        }
        private void beginSeatGesture(int id,int action,float x,float y){
            if(seatPointer>=0)return;
            seatPointer=id;seatX=x;seatY=y;seatAction=action;seatHover=seatMask=0;
            seatStrip.place(0,x,y,span,height);
            postDelayed(showSeats,340);
        }
        private void endSeatGesture(float x,float y){
            if(!seatsOpen){
                pressed|=seatAction;
                cancelSeatGesture();
                return;
            }
            int number=seatStrip.hit(x,y);
            if(seatStrip.enabled(number)){
                selectNumber(number);
            }else{
                seatPointer=-1;seatAction=seatHover=0;
                postDelayed(dismissSeats,4000);
            }
        }
        private void drawSeats(Canvas c){
            if(!seatsOpen||seatStrip.present==0)return;
            float left=seatStrip.left,top=seatStrip.top,w=seatStrip.width;
            pen.setStyle(Paint.Style.FILL);pen.setColor(0xee10221f);
            c.drawRoundRect(left,top,left+w,top+88,9,9,pen);
            pen.setColor(0xffebf1ed);pen.setTextSize(14);
            c.drawText("Seats",left+w*.5f,top+21,pen);
            float x=left+8+SeatStrip.CELL*.5f,y=top+55;
            for(int i=1;i<=9;i++){
                if((seatStrip.present&(1<<(i-1)))==0)continue;
                boolean current=i==(seatContext&31),ok=seatStrip.enabled(i);
                boolean selected=ok&&i==seatHover;
                pen.setColor(current?0xffffd57e:selected?0xffa5e6ca:ok?0xff315851:0xff25332f);
                c.drawCircle(x,y,21,pen);
                pen.setColor(current||selected?0xff0b201a:ok?0xffffffff:0xff85968d);
                pen.setTextSize(21);
                c.drawText(String.valueOf(i),x,y+7,pen);
                x+=SeatStrip.CELL;
            }
        }
        private final ControlGlyphs glyphs=new ControlGlyphs();
        private volatile int profile,flags;
        private float centerX,centerY;
        synchronized void scene(int next,int features,int choices,int context){
            if(seatContext!=context){
                seatContext=context;seatRequest=0;cancelSeatGesture();postInvalidateOnAnimation();
            }else if((seatsOpen||seatPointer>=0)&&choices!=seatMask){
                seatMask=choices;
                seatStrip.place(choices,seatX,seatY,span,height);
                postInvalidateOnAnimation();
            }
            if(profile==next&&flags==features)return;
            if(profile!=next||((flags^features)&(HAS_SEATS|VERTICAL|PREVIEW|HAS_GEAR))!=0){
                move=look=-1;held=pressed=keys=buttons=0;mx=my=dx=dy=0;
                pointers.clear();crouching=walking=false;gyro.reset();
            }
            boolean flightChanged=(profile==AIR)!=(next==AIR);
            profile=next;flags=features;postInvalidateOnAnimation();
            if(flightChanged)post(GameActivity.this::updateGyro);
        }
        synchronized void leavePlay(){
            // A menu or another round must never inherit the previous bay.
            cancelSeatGesture();seatRequest=seatContext=0;crouching=walking=false;
            flags=0;
            postInvalidateOnAnimation();
        }
        synchronized void toggleKeys(){
            reset();show=!show;postInvalidateOnAnimation();
        }
        private void move(float x,float y){
            Layout l=config.layouts[profile];
            if(profile==AIR){my=l.throttleAt(y,height);mx=0;return;}
            // A floating stick chooses its centre once on pointer down.
            // Past the rim only the direction changes, even on a long drag.
            float a=x-centerX,b=centerY-y;
            float d=Math.max(l.radius(STICK)*.84f,(float)Math.hypot(a,b));
            mx=a/d;my=b/d;
        }
        @Override protected void onSizeChanged(int w,int h,int ow,int oh){
            cancelSeatGesture();
            s=Math.min(h/540f,w/820f);span=w/s;height=h/s;
        }
        @Override public synchronized boolean onTouchEvent(MotionEvent e){
            int what=e.getActionMasked(),index=e.getActionIndex(),id=e.getPointerId(index);
            if(settingsOpen)return true;
            int state=mode;
            boolean playing=state==2||state==5||state==6;
            boolean visible=config.virtualKeys&&show;
            if(what==MotionEvent.ACTION_DOWN&&e.getX()<getWidth()*.11f&&e.getY()<getHeight()*.13f&&
               (!playing||!visible||!config.layouts[profile].enabled[SETTINGS]||config.layouts[profile].opacity[SETTINGS]==0))
                postDelayed(holdSettings,650);
            if(what==MotionEvent.ACTION_UP||what==MotionEvent.ACTION_POINTER_DOWN||
               e.getX()>getWidth()*.11f||e.getY()>getHeight()*.13f)removeCallbacks(holdSettings);
            if(what==MotionEvent.ACTION_CANCEL){reset();return true;}
            if(!playing){
                if(state<0)return true;
                float x=e.getX()/getWidth(),y=e.getY()/getHeight();
                int phase=what==MotionEvent.ACTION_DOWN?1:what==MotionEvent.ACTION_MOVE?2:0;
                if(what!=MotionEvent.ACTION_POINTER_DOWN&&what!=MotionEvent.ACTION_POINTER_UP)
                    events.add(()->input(ptr,phase,x,y));
                return true;
            }
            // Require all three contacts at the top. Ordinary simultaneous
            // steering, dragging and firing must never hide the controls.
            if(what==MotionEvent.ACTION_POINTER_DOWN&&e.getPointerCount()==3&&config.virtualKeys&&
               e.getY(0)<getHeight()*.2f&&e.getY(1)<getHeight()*.2f&&e.getY(2)<getHeight()*.2f){
                toggleKeys();return true;
            }
            if((flags&VEHICLE_PARK)!=0&&state!=6&&what==MotionEvent.ACTION_DOWN&&
               e.getY()/s>=4&&e.getY()/s<=50&&Math.abs(e.getX()/s-(span*.5f+134))<54){
                requestPicker();return true;
            }
            if(!visible)return true;
            Layout l=config.layouts[profile];
            if(what==MotionEvent.ACTION_DOWN||what==MotionEvent.ACTION_POINTER_DOWN){
                float x=e.getX(index)/s,y=e.getY(index)/s;
                if(seatsOpen&&seatPointer<0){
                    int n=seatStrip.hit(x,y);
                    if(seatStrip.enabled(n))selectNumber(n);
                    else {cancelSeatGesture();postInvalidateOnAnimation();}
                    return true;
                }
                int key=l.hit(x,y,span,height,flags,false,state==6);
                if(key==SETTINGS){openSettings();return true;}
                int target=key>=0?action(profile,key):0;
                // Latching buttons never enter the held-pointer map.
                if(state==2&&profile==FOOT&&key==WALK){toggleWalk();return true;}
                if(state==2&&profile==FOOT&&key==CROUCH){
                    crouching=!crouching;postInvalidateOnAnimation();return true;
                }
                if(profile==FOOT&&(key==PRONE||key==JUMP))crouching=false;
                if(state==5&&(target==131072||target==262144)){
                    beginSeatGesture(id,target,x,y);
                    held|=target;pointers.put(id,target);
                }else if(target!=0){
                    held|=target;pressed|=target;pointers.put(id,target);
                }else if(move<0&&state!=6&&applies(profile,STICK,flags)&&l.enabled[STICK]&&l.opacity[STICK]>0&&
                      (key==STICK||(profile!=AIR&&config.follow&&x<span*.48f&&y>98))){
                    move=id;
                    centerX=profile!=AIR&&config.follow?x:l.left(STICK,span);
                    centerY=profile!=AIR&&config.follow?y:l.top(STICK,height);
                    move(x,y);
                }
                // The left flight buttons do not consume a second finger's view gesture.
                if(look<0&&state!=6&&((profile!=AIR&&(target==1||target==2))||target==65536||
                   (target==0&&id!=move&&key!=STICK&&x>span*.34f))){look=id;px=x;py=y;}
            }else if(what==MotionEvent.ACTION_MOVE){
                for(int i=0;i<e.getPointerCount();i++){
                    int pointer=e.getPointerId(i);float x=e.getX(i)/s,y=e.getY(i)/s;
                    if(pointer==seatPointer&&seatsOpen)seatHover=seatStrip.hit(x,y);
                    if(pointer==move)move(x,y);
                    if(pointer==look){dx+=(x-px)*1.55f;dy+=(y-py)*1.55f;px=x;py=y;}
                }
            }else if(what==MotionEvent.ACTION_UP||what==MotionEvent.ACTION_POINTER_UP){
                if(id==move){
                    if(profile==AIR)move(e.getX(index)/s,e.getY(index)/s);else mx=my=0;
                    move=-1;
                }
                if(id==seatPointer)endSeatGesture(e.getX(index)/s,e.getY(index)/s);
                if(id==look)look=-1;
                pointers.remove(id);held=0;for(int b:pointers.values())held|=b;
            }
            postInvalidateOnAnimation();return true;
        }
        @Override protected synchronized void onDraw(Canvas c){
            if(mode!=2&&mode!=5&&mode!=6)return;
            c.scale(s,s);
            MobileConfig cfg=config;
            if(cfg.fps&&mode!=6&&displayFps>0){
                pen.setStyle(Paint.Style.FILL);pen.setColor(0xb0111810);
                c.drawRoundRect(span/2-74,8,span/2+74,35,6,6,pen);
                pen.setTextSize(14);pen.setColor(0xffd8e7b7);
                c.drawText(displayFps+" FPS  /  "+refreshHz+" Hz",span/2,26,pen);
            }
            if((flags&VEHICLE_PARK)!=0&&mode!=6){
                float x=span*.5f+134;
                pen.setStyle(Paint.Style.FILL);pen.setColor(0xdd192720);
                c.drawRoundRect(x-51,8,x+51,46,5,5,pen);
                pen.setColor(0xffffd57e);pen.setTextSize(15);
                int letter=flags>>19,number=(flags>>8)&2047;
                String text=letter>0?String.valueOf((char)('A'+letter-1))+(number<10?"00":number<100?"0":"")+number+"  Swap":"Vehicles";
                c.drawText(text,x,32,pen);
            }
            if(!show||!cfg.virtualKeys)return;
            Layout l=cfg.layouts[profile];
            for(int i=0;i<COUNT;i++){
                if(!applies(profile,i,flags)||!l.enabled[i]||l.opacity[i]==0||(mode==6&&!header(i)))continue;
                boolean stick=i==STICK&&profile!=AIR&&move>=0;
                float x=stick?centerX:l.left(i,span),y=stick?centerY:l.top(i,height);
                glyphs.draw(c,l,i,flags,x,y,mx,my,i==STICK?move>=0:(touchHeld()&action(profile,i))!=0,false);
            }
            if(mode==5)drawSeats(c);
            if(profile==AIR&&(flags&(GEAR_UP|GEAR_DOWN|GEAR_FIXED))!=0){
                pen.setStyle(Paint.Style.FILL);pen.setColor(0xd2171c17);
                c.drawRoundRect(span/2-70,61,span/2+70,92,6,6,pen);
                pen.setColor(0xffe6ca80);pen.setTextSize(15);
                c.drawText((flags&GEAR_UP)!=0?"Gear up":(flags&GEAR_DOWN)!=0?"Gear down":"Fixed gear",span/2,82,pen);
            }
        }
    }
}
