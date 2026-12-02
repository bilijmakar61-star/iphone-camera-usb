#include "../windows/win11.hpp"
#include "../windows/transport.hpp"
#include <mfreadwrite.h>

// Integration check of the registered DLL inside Windows Frame Server.
// The input is explicitly synthetic; this is NOT an iPhone/USB validation.
class ReadCallback final:public IMFSourceReaderCallback{
    std::atomic<ULONG> refs{1};
public:
    std::mutex mu;HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);HRESULT status=S_OK;DWORD flags=0;Ptr<IMFSample> sample;
    ~ReadCallback(){CloseHandle(event);}
    ULONG STDMETHODCALLTYPE AddRef()override{return ++refs;}
    ULONG STDMETHODCALLTYPE Release()override{auto n=--refs;if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out)override{if(!out)return E_POINTER;*out=nullptr;if(id!=IID_IUnknown&&id!=__uuidof(IMFSourceReaderCallback))return E_NOINTERFACE;*out=static_cast<IMFSourceReaderCallback*>(this);AddRef();return S_OK;}
    HRESULT STDMETHODCALLTYPE OnReadSample(HRESULT hr,DWORD,DWORD f,LONGLONG,IMFSample* s)override{{std::lock_guard l(mu);status=hr;flags=f;sample=Ptr<IMFSample>(s);}SetEvent(event);return S_OK;}
    HRESULT STDMETHODCALLTYPE OnFlush(DWORD)override{return S_OK;}
    HRESULT STDMETHODCALLTYPE OnEvent(DWORD,IMFMediaEvent*)override{return S_OK;}
};
struct TestFeed{
    std::atomic<bool> halt{false};std::thread worker;
    TestFeed(FrameStore& store,Mode mode){worker=std::thread([this,&store,mode]{while(!halt){std::vector<BYTE> frame(size_t(mode.width)*mode.height*3/2,128);memset(frame.data(),81,size_t(mode.width)*mode.height);store.publish(std::move(frame));std::this_thread::sleep_for(std::chrono::milliseconds(100));}});}
    ~TestFeed(){halt=true;if(worker.joinable())worker.join();}
};
struct Graph{
    Ptr<IMFVirtualCamera> camera;Ptr<IMFMediaSource> source;Ptr<IMFSourceReader> reader;Ptr<ReadCallback> callback;
    ~Graph(){if(reader)reader->Flush(MF_SOURCE_READER_ALL_STREAMS);reader.reset();if(source)source->Shutdown();source.reset();if(camera){camera->Stop();camera->Remove();camera->Shutdown();}}
};
void require(bool ok,const char* what){if(!ok)throw std::runtime_error(what);}
void probe(Mode mode,FrameStore& store,CreateCameraFn create){
    store.configure(mode);TestFeed feed(store,mode);Graph graph;
    check(create(MFVirtualCameraType_SoftwareCameraSource,MFVirtualCameraLifetime_Session,MFVirtualCameraAccess_CurrentUser,L"iPhone Camera",CameraCLSIDText,nullptr,0,graph.camera.put()),"MFCreateVirtualCamera");
    check(graph.camera->Start(nullptr),"registered virtual camera Start");printf("PASS system camera Start: %ux%u/%u\n",mode.width,mode.height,mode.fps);fflush(stdout);
    Ptr<IMFAttributes> attributes;check(MFCreateAttributes(attributes.put(),2),"attributes");attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices=nullptr;UINT32 count=0;check(MFEnumDeviceSources(attributes,&devices,&count),"enumerate camera sources");HRESULT activation=MF_E_NOT_FOUND;std::wstring friendly;
    for(UINT32 i=0;i<count;i++){wchar_t* name=nullptr;UINT32 size=0;devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,&name,&size);if(name&&std::wstring(name).find(L"iPhone Camera")!=std::wstring::npos){friendly=name;activation=devices[i]->ActivateObject(__uuidof(IMFMediaSource),(void**)graph.source.put());}CoTaskMemFree(name);devices[i]->Release();}
    CoTaskMemFree(devices);check(activation,"activate enumerated iPhone Camera");require(graph.source.p!=nullptr,"camera source not enumerated");
    graph.callback.p=new ReadCallback;Ptr<IMFAttributes> settings;check(MFCreateAttributes(settings.put(),2),"reader settings");settings->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK,graph.callback);settings->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING,FALSE);
    check(MFCreateSourceReaderFromMediaSource(graph.source,settings,graph.reader.put()),"source reader from system camera");
    Ptr<IMFMediaType> native;check(graph.reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,0,native.put()),"native format");
    UINT64 size=0,rate=0;GUID subtype{};native->GetUINT64(MF_MT_FRAME_SIZE,&size);native->GetUINT64(MF_MT_FRAME_RATE,&rate);native->GetGUID(MF_MT_SUBTYPE,&subtype);
    require(size==pair64(mode.width,mode.height)&&rate==pair64(mode.fps,1)&&subtype==MFVideoFormat_NV12,"system camera native format differs from selected format");
    check(graph.reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,nullptr,native),"select exact native type");check(graph.reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM,TRUE),"select video stream");
    Ptr<IMFSample> sample;
    for(int attempt=0;attempt<5&&!sample;attempt++){
        check(graph.reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,0,nullptr,nullptr,nullptr,nullptr),"async ReadSample");
        require(WaitForSingleObject(graph.callback->event,5000)==WAIT_OBJECT_0,"Frame Server sample timeout");std::lock_guard l(graph.callback->mu);check(graph.callback->status,"Frame Server sample status");require(!(graph.callback->flags&MF_SOURCE_READERF_ERROR),"reader error flag");sample=graph.callback->sample;
    }
    require(sample.p!=nullptr,"no frame from system camera");Ptr<IMFMediaBuffer> buffer;check(sample->GetBufferByIndex(0,buffer.put()),"system frame buffer");Ptr<IMF2DBuffer> two;check(buffer.as(two),"system NV12 buffer");BYTE* pixels=nullptr;LONG stride=0;check(two->Lock2D(&pixels,&stride),"system frame Lock2D");bool valid=stride>=(LONG)mode.width&&pixels[0]==81&&pixels[size_t(mode.height)*stride]==128;two->Unlock2D();require(valid,"Frame Server did not receive the test frame through local IPC");
    printf("PASS registered Frame Server -> enumerated camera -> async Source Reader: %ux%u/%u NV12; synthetic pixels match\n",mode.width,mode.height,mode.fps);fflush(stdout);
}
int wmain(){
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);MFStartup(MF_VERSION);int result=0;
    try{HMODULE module=LoadLibraryW(L"mfsensorgroup.dll");require(module!=nullptr,"mfsensorgroup");auto create=(CreateCameraFn)GetProcAddress(module,"MFCreateVirtualCamera");require(create!=nullptr,"MFCreateVirtualCamera export");
        {FrameStore store;PipeServer server(store);std::this_thread::sleep_for(std::chrono::milliseconds(150));for(auto m:{Mode{1920,1080,30,24000000},Mode{1920,1080,60,40000000},Mode{}})probe(m,store,create);}
        FreeLibrary(module);printf("PASS installed Windows camera integration. This does not validate the iPhone or USB.\n");
    }catch(const std::exception& e){fprintf(stderr,"FAIL: %s\n",e.what());result=1;}
    MFShutdown();CoUninitialize();return result;
}
