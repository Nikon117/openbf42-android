// SPDX-License-Identifier: GPL-3.0-or-later
package org.openbf42.mobile;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.util.Log;
import java.io.IOException;

// The decoder and AudioTrack are owned by one background thread. Changing
// mod or map cancels that thread without waiting on Android's main looper.
final class BinkMusic implements Runnable {
    private static native long openTrack(String path,int[] format);
    private static native int readTrack(long handle,float[] pcm);
    private static native void closeTrack(long handle);
    private final String path;
    private final boolean loop;
    private volatile boolean stopped,enabled;
    BinkMusic(String path,boolean enabled,boolean loop){
        this.path=path;this.enabled=enabled;this.loop=loop;
        new Thread(this,"OpenBF42-BinkMusic").start();
    }
    synchronized void enable(boolean play){enabled=play;notifyAll();}
    synchronized void close(){stopped=true;notifyAll();}
    private AudioTrack createOutput(int[] fmt){
        int mask=fmt[1]==2?AudioFormat.CHANNEL_OUT_STEREO:AudioFormat.CHANNEL_OUT_MONO;
        int min=AudioTrack.getMinBufferSize(fmt[0],mask,AudioFormat.ENCODING_PCM_FLOAT);
        AudioTrack out=new AudioTrack.Builder().setAudioAttributes(new AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
            .setAudioFormat(new AudioFormat.Builder().setSampleRate(fmt[0]).setChannelMask(mask)
            .setEncoding(AudioFormat.ENCODING_PCM_FLOAT).build())
            .setBufferSizeInBytes(Math.max(min*2,16384)).build();
        out.setVolume(.6f);
        return out;
    }
    public void run(){
        AudioTrack out=null;
        try{
            int[] fmt=new int[2];float[] pcm=new float[32768];
            boolean announced=false;
            int failures=0;
            while(!stopped){
                long handle=openTrack(path,fmt);
                if(handle==0)throw new IOException("Cannot open Bink audio");
                boolean any=false;
                try{
                    while(!stopped){
                        int count=readTrack(handle,pcm);
                        if(count<0||count==0&&!any)throw new IOException("Invalid Bink audio packet");
                        if(count==0)break;
                        any=true;
                        for(int i=0;i<count&&!stopped;){
                            if(!enabled){
                                if(out!=null){out.release();out=null;}
                                synchronized(this){while(!enabled&&!stopped)wait();}
                                if(stopped)break;
                            }
                            int wrote;
                            try{
                                if(out==null){out=createOutput(fmt);out.play();announced=false;}
                                wrote=out.write(pcm,i,Math.min(2048,count-i),AudioTrack.WRITE_BLOCKING);
                                if(wrote<=0)throw new IllegalStateException("AudioTrack.write "+wrote);
                                failures=0;
                            }catch(IllegalStateException|UnsupportedOperationException error){
                                if(out!=null){out.release();out=null;}
                                if(++failures==1)Log.w("OpenBF42","Music output unavailable, retrying",error);
                                synchronized(this){if(!stopped)wait(Math.min(2000,failures*250));}
                                continue;
                            }
                            if(!announced){
                                float peak=0;
                                for(int p=i;p<i+wrote;p++)peak=Math.max(peak,Math.abs(pcm[p]));
                                if(peak>0){Log.i("OpenBF42","Bink audio "+path+" "+fmt[0]+" Hz, channels="+fmt[1]+" peak="+peak);announced=true;}
                            }
                            i+=wrote;
                        }
                    }
                }finally{closeTrack(handle);}
                if(!loop)break;
            }
        }catch(Exception e){if(!stopped)Log.w("OpenBF42","Bink music "+path,e);}
        finally{if(out!=null)out.release();}
    }
}