#pragma once
#include "common.hpp"
#include <wmcodecdsp.h>
#include <codecapi.h>

class Decoder{
    Ptr<IMFTransform> transform;Mode mode;bool started=false;
    uint32_t codedWidth=0,codedHeight=0,cropX=0,cropY=0;
    void outputType(){
        for(DWORD i=0;;i++){
            Ptr<IMFMediaType> t;HRESULT hr=transform->GetOutputAvailableType(0,i,t.put());if(hr==MF_E_NO_MORE_TYPES)break;check(hr,"decoder output types");
            GUID sub{};UINT64 size=0;t->GetGUID(MF_MT_SUBTYPE,&sub);t->GetUINT64(MF_MT_FRAME_SIZE,&size);
            if(sub!=MFVideoFormat_NV12)continue;
            uint32_t w=uint32_t(size>>32),h=uint32_t(size),x=0,y=0;bool valid=size==pair64(mode.width,mode.height);
            MFVideoArea area{};UINT32 length=0;
            if(SUCCEEDED(t->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,(UINT8*)&area,sizeof(area),&length))&&length==sizeof(area)){
                valid=area.Area.cx==(LONG)mode.width&&area.Area.cy==(LONG)mode.height&&area.OffsetX.fract==0&&area.OffsetY.fract==0&&area.OffsetX.value>=0&&area.OffsetY.value>=0;
                x=area.OffsetX.value;y=area.OffsetY.value;
            }
            if(valid&&w<=4096&&h<=2304&&x+mode.width<=w&&y+mode.height<=h&&!(x&1)&&!(y&1)){
                check(transform->SetOutputType(0,t,0),"decoder NV12");codedWidth=w;codedHeight=h;cropX=x;cropY=y;return;
            }
        }throw std::runtime_error("Декодер Windows не поддерживает запрошенное разрешение NV12; выберите 1080p");
    }
public:
    explicit Decoder(Mode m):mode(m){
        check(CoCreateInstance(CLSID_CMSH264DecoderMFT,nullptr,CLSCTX_INPROC_SERVER,__uuidof(IMFTransform),(void**)transform.put()),"H.264 decoder");
        constexpr GUID codecIID={0x901db4c7,0x31ce,0x41a2,{0x85,0xdc,0x8f,0xa0,0xbf,0x41,0xb8,0xda}};
        Ptr<ICodecAPI> codec;if(SUCCEEDED(transform->QueryInterface(codecIID,(void**)codec.put()))){VARIANT v;VariantInit(&v);v.vt=VT_BOOL;v.boolVal=VARIANT_TRUE;codec->SetValue(&CODECAPI_AVLowLatencyMode,&v);}
        auto t=videoType(mode,MFVideoFormat_H264);check(transform->SetInputType(0,t,0),"decoder input");outputType();
        check(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0),"decoder begin");check(transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0),"decoder start");started=true;
    }
    ~Decoder(){if(started)transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH,0);}
    void finish(const std::function<void(std::vector<BYTE>&&)>& frame){check(transform->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN,0),"decoder drain");drain(frame);}
    void drain(const std::function<void(std::vector<BYTE>&&)>& frame){
        for(unsigned tries=0;tries<32;tries++){
            MFT_OUTPUT_STREAM_INFO info{};check(transform->GetOutputStreamInfo(0,&info),"decoder info");
            Ptr<IMFSample> sample;if(!(info.dwFlags&MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)){
                check(MFCreateSample(sample.put()),"decoder sample");Ptr<IMFMediaBuffer> buffer;
                check(MFCreateAlignedMemoryBuffer(std::max<DWORD>(info.cbSize,mode.width*(mode.height+32)*3/2),info.cbAlignment?info.cbAlignment-1:0,buffer.put()),"decoder buffer");sample->AddBuffer(buffer);
            }
            MFT_OUTPUT_DATA_BUFFER out{};out.pSample=sample;DWORD status=0;HRESULT hr=transform->ProcessOutput(0,1,&out,&status);if(out.pEvents)out.pEvents->Release();
            if(info.dwFlags&MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)sample.p=out.pSample;
            if(hr==MF_E_TRANSFORM_NEED_MORE_INPUT)return;if(hr==MF_E_TRANSFORM_STREAM_CHANGE){outputType();continue;}check(hr,"decoder output");if(!sample)continue;
            Ptr<IMFMediaBuffer> buffer;check(sample->ConvertToContiguousBuffer(buffer.put()),"decoder contiguous");
            std::vector<BYTE> pixels(size_t(mode.width)*mode.height*3/2);Ptr<IMF2DBuffer> twoD;
            if(SUCCEEDED(buffer.as(twoD))){BYTE* p;LONG stride;check(twoD->Lock2D(&p,&stride),"decoder Lock2D");
                if(stride<(LONG)codedWidth){twoD->Unlock2D();throw std::runtime_error("Неподдерживаемый шаг NV12");}
                for(uint32_t y=0;y<mode.height;y++)memcpy(pixels.data()+size_t(y)*mode.width,p+size_t(y+cropY)*stride+cropX,mode.width);
                // Strip only padding described by the decoder's display aperture; no scaling.
                for(uint32_t y=0;y<mode.height/2;y++)memcpy(pixels.data()+size_t(mode.height+y)*mode.width,p+size_t(codedHeight+y+cropY/2)*stride+cropX,mode.width);twoD->Unlock2D();
            }else{
                BYTE* p;DWORD max,len;check(buffer->Lock(&p,&max,&len),"decoder Lock");Ptr<IMFMediaType> t;transform->GetOutputCurrentType(0,t.put());UINT32 stride=mode.width;t->GetUINT32(MF_MT_DEFAULT_STRIDE,&stride);
                if(stride<codedWidth||stride>65536||len<size_t(stride)*codedHeight*3/2){buffer->Unlock();throw std::runtime_error("Декодер вернул неподдерживаемую раскладку NV12");}
                for(uint32_t y=0;y<mode.height;y++)memcpy(pixels.data()+size_t(y)*mode.width,p+size_t(y+cropY)*stride+cropX,mode.width);
                for(uint32_t y=0;y<mode.height/2;y++)memcpy(pixels.data()+size_t(mode.height+y)*mode.width,p+size_t(codedHeight+y+cropY/2)*stride+cropX,mode.width);buffer->Unlock();
            }frame(std::move(pixels));
        }throw std::runtime_error("Декодер не завершил выдачу кадров");
    }
    void push(const std::vector<BYTE>& bytes,const WireHeader& header,const std::function<void(std::vector<BYTE>&&)>& frame){
        if(bytes.empty())throw std::runtime_error("Пустой H.264 кадр");Ptr<IMFSample> sample;Ptr<IMFMediaBuffer> buffer;check(MFCreateSample(sample.put()),"input sample");check(MFCreateMemoryBuffer((DWORD)bytes.size(),buffer.put()),"H264 buffer");
        BYTE* p;DWORD max,len;check(buffer->Lock(&p,&max,&len),"H264 Lock");memcpy(p,bytes.data(),bytes.size());buffer->Unlock();buffer->SetCurrentLength((DWORD)bytes.size());sample->AddBuffer(buffer);sample->SetSampleTime(header.pts*10);sample->SetSampleDuration(10000000/mode.fps);sample->SetUINT32(MFSampleExtension_CleanPoint,header.flags&1);
        HRESULT h=transform->ProcessInput(0,sample,0);if(h==MF_E_NOTACCEPTING){drain(frame);h=transform->ProcessInput(0,sample,0);}check(h,"decoder input frame");drain(frame);
    }
};
