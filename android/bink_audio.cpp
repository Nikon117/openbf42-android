// SPDX-License-Identifier: GPL-3.0-or-later
#include <jni.h>
#include <android/log.h>
#include <memory>
#include <string>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace {
struct Track {
    AVFormatContext* file=nullptr;
    AVCodecContext* decoder=nullptr;
    AVFrame* block=av_frame_alloc();
    AVPacket* packet=av_packet_alloc();
    int stream=-1,channels=0;
    ~Track(){
        av_frame_free(&block);av_packet_free(&packet);
        avcodec_free_context(&decoder);avformat_close_input(&file);
    }
    bool open(const char* path){
        auto* format=av_find_input_format("bink");
        if(!format||!packet||!block||avformat_open_input(&file,path,format,nullptr)<0)return false;
        for(unsigned n=0;n<file->nb_streams;++n){
            auto par=file->streams[n]->codecpar;
            if(par->codec_type!=AVMEDIA_TYPE_AUDIO)continue;
            if(par->codec_id!=AV_CODEC_ID_BINKAUDIO_DCT&&par->codec_id!=AV_CODEC_ID_BINKAUDIO_RDFT)return false;
            auto* codec=avcodec_find_decoder(par->codec_id);
            if(!codec||!(decoder=avcodec_alloc_context3(codec)))return false;
            if(avcodec_parameters_to_context(decoder,par)<0||avcodec_open2(decoder,codec,nullptr)<0)return false;
            stream=int(n);channels=decoder->ch_layout.nb_channels;
            return (channels==1||channels==2)&&decoder->sample_rate>=8000&&decoder->sample_rate<=192000;
        }
        return false;
    }
    int read(JNIEnv* env,jfloatArray pcm){
        for(;;){
            int result=avcodec_receive_frame(decoder,block);
            if(result==0)break;
            if(result!=AVERROR(EAGAIN))return -1;
            do{
                av_packet_unref(packet);
                int code=av_read_frame(file,packet);
                if(code<0)return code==AVERROR_EOF?0:-1;
            }while(packet->stream_index!=stream);
            if(avcodec_send_packet(decoder,packet)<0)return -1;
        }
        int count=block->nb_samples;
        if(count<=0||block->ch_layout.nb_channels!=channels||count>env->GetArrayLength(pcm)/channels)return -1;
        if(block->format==AV_SAMPLE_FMT_FLT||block->format==AV_SAMPLE_FMT_FLTP&&channels==1)
            env->SetFloatArrayRegion(pcm,0,count*channels,reinterpret_cast<float*>(block->data[0]));
        else if(block->format==AV_SAMPLE_FMT_FLTP){
            auto* samples=env->GetFloatArrayElements(pcm,nullptr);if(!samples)return -1;
            auto* left=reinterpret_cast<const float*>(block->data[0]);
            auto* right=reinterpret_cast<const float*>(block->data[1]);
            for(int n=0;n<count;n++){samples[2*n]=left[n];samples[2*n+1]=right[n];}
            env->ReleaseFloatArrayElements(pcm,samples,0);
        }else return -1;
        return count*channels;
    }
};
}
#define BINK(NAME) JNICALL Java_org_openbf42_mobile_BinkMusic_##NAME
extern "C" JNIEXPORT jlong BINK(openTrack)(JNIEnv* env,jclass,jstring name,jintArray format){
    const char* path=env->GetStringUTFChars(name,nullptr);if(!path)return 0;
    auto track=std::make_unique<Track>();
    bool ok=track->open(path);env->ReleaseStringUTFChars(name,path);
    if(!ok)return 0;
    jint values[]={track->decoder->sample_rate,track->channels};
    env->SetIntArrayRegion(format,0,2,values);
    return reinterpret_cast<jlong>(track.release());
}
extern "C" JNIEXPORT jint BINK(readTrack)(JNIEnv* env,jclass,jlong handle,jfloatArray pcm){
    return reinterpret_cast<Track*>(handle)->read(env,pcm);
}
extern "C" JNIEXPORT void BINK(closeTrack)(JNIEnv*,jclass,jlong handle){
    delete reinterpret_cast<Track*>(handle);
}