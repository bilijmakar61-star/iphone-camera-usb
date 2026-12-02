#include "../windows/win11.hpp"
#include "../windows/transport.hpp"
#include "../windows/decoder.hpp"

static void require(bool b,const char* message){if(!b)throw std::runtime_error(message);}
static void testTransport(){
    Socket listener;listener.s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    require(bind(listener.s,(sockaddr*)&address,sizeof(address))==0&&listen(listener.s,2)==0,"mock listen");int length=sizeof(address);getsockname(listener.s,(sockaddr*)&address,&length);uint16_t port=ntohs(address.sin_port);std::string error;
    std::thread server([&]{try{for(int i=0;i<2;i++){
        Socket s;s.s=accept(listener.s,nullptr,nullptr);uint32_t h[4];require(socketIO(s.s,h,16,false)&&h[0]>=16&&h[0]<10000,"mock header");std::string xml(h[0]-16,0);require(socketIO(s.s,xml.data(),xml.size(),false),"mock plist");auto request=PlistReader(xml).read();
        std::string body="<plist version=\"1.0\"><dict>";
        if(i==0){require(request.at("MessageType").value=="ListDevices","ListDevices command");body+="<key>DeviceList</key><array><dict><key>DeviceID</key><integer>1</integer><key>Properties</key><dict><key>ConnectionType</key><string>Network</string></dict></dict><dict><key>DeviceID</key><integer>2</integer><key>Properties</key><dict><key>ConnectionType</key><string>USB</string></dict></dict></array>";}
        else{require(request.at("MessageType").value=="Connect"&&request.at("DeviceID").number()==2&&request.at("PortNumber").number()==htons(49152),"Connect/port byte order");body+="<key>Number</key><integer>0</integer>";}
        body+="</dict></plist>";h[0]=(uint32_t)body.size()+16;std::vector<BYTE> all(16+body.size());memcpy(all.data(),h,16);memcpy(all.data()+16,body.data(),body.size());
        for(size_t at=0;at<all.size();at+=3)require(socketIO(s.s,all.data()+at,std::min<size_t>(3,all.size()-at),true),"fragmented response");
        if(i==1){WireHeader frame;frame.type=4;frame.length=4;frame.pts=123456789;frame.sequence=42;require(socketIO(s.s,&frame,sizeof(frame),true)&&socketIO(s.s,(void*)"test",4,true),"frame send");frame.length=16*1024*1024+1;require(socketIO(s.s,&frame,sizeof(frame),true),"oversize header");}
    }}catch(const std::exception& e){error=e.what();}});
    try{auto ids=usbDevices(port);require(ids==std::vector<uint32_t>{2},"network device was not filtered");Socket s;s.s=connectPhone(2,port);std::vector<BYTE> bytes;auto h=receivePacket(s.s,bytes);require(h.pts==123456789&&h.sequence==42&&std::string(bytes.begin(),bytes.end())=="test","framed protocol");bool rejected=false;try{receivePacket(s.s,bytes);}catch(...){rejected=true;}require(rejected,"oversize frame accepted");}
    catch(...){shutdown(listener.s,SD_BOTH);if(server.joinable())server.join();throw;}
    server.join();require(error.empty(),error.c_str());printf("PASS local usbmux protocol mock: fragmented reads, USB-only filtering, network-order port, frame bounds (not a hardware USB test)\n");
}
static Ptr<IMFMediaEvent> awaitEvent(IMFMediaEventGenerator* g,MediaEventType expected){
    for(int i=0;i<400;i++){
        Ptr<IMFMediaEvent> e;HRESULT hr=g->GetEvent(MF_EVENT_FLAG_NO_WAIT,e.put());
        if(hr==MF_E_NO_EVENTS_AVAILABLE){std::this_thread::sleep_for(std::chrono::milliseconds(5));continue;}check(hr,"GetEvent");MediaEventType t;e->GetType(&t);if(t==MEError){HRESULT status;e->GetStatus(&status);check(status,"MEError");throw std::runtime_error("MEError");}if(t==expected)return e;
    }throw std::runtime_error("Timed out waiting for Media Foundation event");
}
static Ptr<IMFSample> nextSample(IMFMediaStream* stream){check(stream->RequestSample(nullptr),"RequestSample");auto event=awaitEvent(stream,MEMediaSample);PROPVARIANT v;PropVariantInit(&v);check(event->GetValue(&v),"sample event");Ptr<IMFSample> s;if(v.vt==VT_UNKNOWN)check(v.punkVal->QueryInterface(__uuidof(IMFSample),(void**)s.put()),"sample QI");PropVariantClear(&v);require(s.p!=nullptr,"no sample");return s;}
static void inspect(IMFSample* sample,Mode m,BYTE y,BYTE uv){
    Ptr<IMFMediaBuffer> b;check(sample->GetBufferByIndex(0,b.put()),"sample buffer");Ptr<IMF2DBuffer> two;check(b.as(two),"NV12 2D buffer");BYTE* p;LONG stride;check(two->Lock2D(&p,&stride),"sample Lock2D");
    bool same=true;for(uint32_t row=0;row<m.height+m.height/2;row++)for(uint32_t col=0;col<m.width;col++)if(p[size_t(row)*stride+col]!=(row<m.height?y:uv)){same=false;break;}two->Unlock2D();require(same,"frame pixels differ");
    LONGLONG time,duration;check(sample->GetSampleTime(&time),"timestamp");check(sample->GetSampleDuration(&duration),"duration");require(time>0&&duration==10000000/m.fps,"invalid timestamps");
}
static void testSource(HMODULE dll){
    auto get=(HRESULT(WINAPI*)(REFCLSID,REFIID,void**))GetProcAddress(dll,"DllGetClassObject");auto unload=(HRESULT(WINAPI*)())GetProcAddress(dll,"DllCanUnloadNow");require(get&&unload,"DLL exports");
    FrameStore store;PipeServer server(store);std::this_thread::sleep_for(std::chrono::milliseconds(70));
    for(auto mode:{Mode{},Mode{1920,1080,30,24000000},Mode{1920,1080,60,40000000}}){
        store.configure(mode);std::vector<BYTE> frame(size_t(mode.width)*mode.height*3/2,128);std::fill(frame.begin(),frame.begin()+size_t(mode.width)*mode.height,81);store.publish(std::move(frame));
        Ptr<IClassFactory> factory;check(get(CameraCLSID,IID_IClassFactory,(void**)factory.put()),"factory");Ptr<IMFActivate> activation;check(factory->CreateInstance(nullptr,__uuidof(IMFActivate),(void**)activation.put()),"activation");
        Ptr<IMFMediaSourceEx> source;check(activation->ActivateObject(__uuidof(IMFMediaSourceEx),(void**)source.put()),"source");
        Ptr<IMFPresentationDescriptor> pd;check(source->CreatePresentationDescriptor(pd.put()),"presentation");BOOL selected;Ptr<IMFStreamDescriptor> sd;check(pd->GetStreamDescriptorByIndex(0,&selected,sd.put()),"descriptor");require(selected,"stream not selected");
        Ptr<IMFMediaTypeHandler> handler;Ptr<IMFMediaType> mt;sd->GetMediaTypeHandler(handler.put());handler->GetCurrentMediaType(mt.put());UINT64 size,rate;mt->GetUINT64(MF_MT_FRAME_SIZE,&size);mt->GetUINT64(MF_MT_FRAME_RATE,&rate);require(size==pair64(mode.width,mode.height)&&rate==pair64(mode.fps,1),"source advertised wrong dimensions/fps");
        PROPVARIANT pos;PropVariantInit(&pos);check(source->Start(pd,nullptr,&pos),"source start");auto event=awaitEvent(source,MENewStream);PROPVARIANT streamValue;PropVariantInit(&streamValue);event->GetValue(&streamValue);Ptr<IMFMediaStream> stream;check(streamValue.punkVal->QueryInterface(__uuidof(IMFMediaStream),(void**)stream.put()),"stream QI");PropVariantClear(&streamValue);
        auto sample=nextSample(stream);inspect(sample,mode,81,128);store.clear();auto blank=nextSample(stream);inspect(blank,mode,16,128);
        check(source->Stop(),"source stop");check(source->Shutdown(),"source shutdown");
        printf("PASS COM source + local IPC: %ux%u/%u NV12, pixels unchanged, disconnect black, clean shutdown\n",mode.width,mode.height,mode.fps);
    }
    require(unload()==S_OK,"COM objects leaked after shutdown");printf("PASS DLL lifetime: DllCanUnloadNow == S_OK\n");
}
static void testCodec(Mode mode){
    Ptr<IMFTransform> encoder;check(CoCreateInstance(CLSID_CMSH264EncoderMFT,nullptr,CLSCTX_INPROC_SERVER,__uuidof(IMFTransform),(void**)encoder.put()),"encoder");
    Ptr<IMFAttributes> attrs;if(SUCCEEDED(encoder->GetAttributes(attrs.put())))attrs->SetUINT32(CODECAPI_AVLowLatencyMode,TRUE);
    auto outType=videoType(mode,MFVideoFormat_H264);outType->SetUINT32(MF_MT_AVG_BITRATE,mode.bitrate);outType->SetUINT32(MF_MT_MPEG2_PROFILE,100);
    check(encoder->SetOutputType(0,outType,0),"encoder output type");auto input=videoType(mode);check(encoder->SetInputType(0,input,0),"encoder NV12");
    check(encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING,0),"encoder begin");check(encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM,0),"encoder start");
    Decoder decoder(mode);unsigned decoded=0,encoded=0;uint64_t payload=0;
    auto onFrame=[&](std::vector<BYTE>&& pixels){require(pixels.size()==size_t(mode.width)*mode.height*3/2,"decoder size");require(abs((int)pixels[0]-81)<5,"decoder luma/color range");require(abs((int)pixels[size_t(mode.width)*mode.height]-128)<5,"decoder chroma");++decoded;};
    auto drain=[&]{for(;;){MFT_OUTPUT_STREAM_INFO info{};check(encoder->GetOutputStreamInfo(0,&info),"encoder info");Ptr<IMFSample> sample;Ptr<IMFMediaBuffer> buffer;if(!(info.dwFlags&MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)){MFCreateSample(sample.put());MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize,mode.width*mode.height),buffer.put());sample->AddBuffer(buffer);}MFT_OUTPUT_DATA_BUFFER out{};out.pSample=sample;DWORD status;HRESULT hr=encoder->ProcessOutput(0,1,&out,&status);if(out.pEvents)out.pEvents->Release();if(info.dwFlags&MFT_OUTPUT_STREAM_PROVIDES_SAMPLES)sample.p=out.pSample;if(hr==MF_E_TRANSFORM_NEED_MORE_INPUT)return;check(hr,"encoder output");check(sample->ConvertToContiguousBuffer(buffer.put()),"encoded buffer");BYTE* p;DWORD max,len;buffer->Lock(&p,&max,&len);std::vector<BYTE> data(p,p+len);buffer->Unlock();WireHeader h;h.type=3;h.sequence=encoded;h.pts=uint64_t(encoded)*1000000/mode.fps;h.flags=encoded==0;payload+=data.size();++encoded;decoder.push(data,h,onFrame);}};
    for(int f=0;f<6;f++){Ptr<IMFSample> sample;Ptr<IMFMediaBuffer> buffer;check(MFCreateSample(sample.put()),"encoder sample");check(MFCreateMemoryBuffer(mode.width*mode.height*3/2,buffer.put()),"encoder buffer");BYTE* p;DWORD max,len;buffer->Lock(&p,&max,&len);memset(p,81,size_t(mode.width)*mode.height);memset(p+size_t(mode.width)*mode.height,128,size_t(mode.width)*mode.height/2);buffer->Unlock();buffer->SetCurrentLength(mode.width*mode.height*3/2);sample->AddBuffer(buffer);sample->SetSampleTime(int64_t(f)*10000000/mode.fps);sample->SetSampleDuration(10000000/mode.fps);HRESULT hr=encoder->ProcessInput(0,sample,0);if(hr==MF_E_NOTACCEPTING){drain();hr=encoder->ProcessInput(0,sample,0);}check(hr,"encoder input");drain();}
    check(encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN,0),"encoder drain");drain();decoder.finish(onFrame);require(encoded==6&&decoded==6,"not all encoded frames decoded");
    printf("PASS real MF H.264 -> decoder -> exact NV12: %ux%u/%u, %u frames, %llu compressed bytes (synthetic test input only)\n",mode.width,mode.height,mode.fps,decoded,(unsigned long long)payload);
}
int wmain(int argc,wchar_t** argv){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);WSADATA w;WSAStartup(MAKEWORD(2,2),&w);MFStartup(MF_VERSION);
    int result=0;try{
        if(argc>1&&std::wstring(argv[1])==L"--diagnose"){try{auto ids=usbDevices();printf("USB-only devices visible to Apple usbmux: %zu\n",ids.size());for(auto id:ids){try{Socket s;s.s=connectPhone(id);printf("iOS application port reachable on USB\n");}catch(const std::exception& e){printf("iOS application port NOT ready: %s\n",e.what());}}}catch(const std::exception& e){printf("Apple usbmux NOT ready: %s\n",e.what());result=2;}}
        else{
            auto p=PlistReader("<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>Number</key><integer>0</integer><key>DeviceList</key><array><dict><key>DeviceID</key><integer>7</integer><key>Properties</key><dict><key>ConnectionType</key><string>USB</string></dict></dict></array></dict></plist>").read();require(p.at("Number").number()==0&&p.at("DeviceList").array[0].at("Properties").at("ConnectionType").value=="USB","plist parse");bool rejected=false;try{PlistReader("<plist><dict><key>bad</key></dict></plist>").read();}catch(...){rejected=true;}require(rejected,"malformed plist accepted");printf("PASS bounded plist parsing and malformed payload rejection\n");
            testTransport();HMODULE dll=LoadLibraryW(L"iPhoneCameraSource.dll");require(dll!=nullptr,"LoadLibrary source");testSource(dll);FreeLibrary(dll);
            testCodec({1920,1080,30,24000000});testCodec({1920,1080,60,40000000});testCodec({});
        }
    }catch(const std::exception& e){fprintf(stderr,"FAIL: %s\n",e.what());result=1;}
    MFShutdown();WSACleanup();CoUninitialize();return result;
}
