#include "win11.hpp"

static std::atomic<long> objects{0};
static HMODULE moduleHandle;
#define COM_REFS std::atomic<ULONG> refs{1}; ULONG STDMETHODCALLTYPE AddRef()override{return ++refs;} ULONG STDMETHODCALLTYPE Release()override{ULONG n=--refs;if(!n)delete this;return n;}
#define EVENTS \
 HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* c,IUnknown* s)override{Ptr<IMFMediaEventQueue> q;{std::lock_guard l(mu);q=events;}return q?q->BeginGetEvent(c,s):MF_E_SHUTDOWN;} \
 HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* r,IMFMediaEvent** e)override{Ptr<IMFMediaEventQueue> q;{std::lock_guard l(mu);q=events;}return q?q->EndGetEvent(r,e):MF_E_SHUTDOWN;} \
 HRESULT STDMETHODCALLTYPE GetEvent(DWORD f,IMFMediaEvent** e)override{Ptr<IMFMediaEventQueue> q;{std::lock_guard l(mu);q=events;}return q?q->GetEvent(f,e):MF_E_SHUTDOWN;} \
 HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType t,REFGUID g,HRESULT h,const PROPVARIANT* v)override{Ptr<IMFMediaEventQueue> q;{std::lock_guard l(mu);q=events;}return q?q->QueueEventParamVar(t,g,h,v):MF_E_SHUTDOWN;}

class Stream final:public IMFMediaStream2{
public:
    COM_REFS
    std::mutex mu;std::condition_variable cv;Ptr<IMFMediaEventQueue> events;
    Ptr<IMFStreamDescriptor> descriptor;Ptr<IMFAttributes> attributes;Ptr<IMFMediaSource> parent;
    Mode mode;MF_STREAM_STATE state=MF_STREAM_STATE_STOPPED;bool shutdown=false;uint64_t generation=0;
    std::deque<Ptr<IUnknown>> requests;std::thread thread;
    Stream(){++objects;}
    ~Stream(){end();--objects;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out)override{
        if(!out)return E_POINTER;*out=nullptr;
        if(id==IID_IUnknown||id==__uuidof(IMFMediaStream2)||id==__uuidof(IMFMediaStream)||id==__uuidof(IMFMediaEventGenerator))*out=static_cast<IMFMediaStream2*>(this);
        else return E_NOINTERFACE;AddRef();return S_OK;
    }
    HRESULT init(IMFMediaSource* p,Mode m){
        parent=Ptr<IMFMediaSource>(p);mode=m;
        TRY_HR(MFCreateEventQueue(events.put()));TRY_HR(MFCreateAttributes(attributes.put(),4));
        attributes->SetUINT32(StreamID,0);attributes->SetGUID(StreamCategory,PINNAME_VIDEO_CAPTURE);attributes->SetUINT32(StreamShared,1);attributes->SetUINT32(FrameSourceTypes,1);
        auto t=videoType(mode);IMFMediaType* list[]={t};TRY_HR(MFCreateStreamDescriptor(0,1,list,descriptor.put()));
        Ptr<IMFMediaTypeHandler> handler;TRY_HR(descriptor->GetMediaTypeHandler(handler.put()));TRY_HR(handler->SetCurrentMediaType(t));
        descriptor->SetUINT32(StreamID,0);descriptor->SetGUID(StreamCategory,PINNAME_VIDEO_CAPTURE);
        thread=std::thread([this]{run();});return S_OK;
    }
    void end(){
        {std::lock_guard l(mu);if(shutdown)return;shutdown=true;requests.clear();if(events)events->Shutdown();parent.reset();}cv.notify_all();
        if(thread.joinable())thread.join();
    }
    EVENTS
    HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** out)override{std::lock_guard l(mu);return shutdown?MF_E_SHUTDOWN:parent.copy(out);}
    HRESULT STDMETHODCALLTYPE GetStreamDescriptor(IMFStreamDescriptor** out)override{std::lock_guard l(mu);return shutdown?MF_E_SHUTDOWN:descriptor.copy(out);}
    HRESULT STDMETHODCALLTYPE SetStreamState(MF_STREAM_STATE s)override{std::lock_guard l(mu);if(shutdown)return MF_E_SHUTDOWN;state=s;++generation;requests.clear();cv.notify_all();return S_OK;}
    HRESULT STDMETHODCALLTYPE GetStreamState(MF_STREAM_STATE* s)override{if(!s)return E_POINTER;std::lock_guard l(mu);*s=state;return shutdown?MF_E_SHUTDOWN:S_OK;}
    HRESULT STDMETHODCALLTYPE RequestSample(IUnknown* token)override{
        std::lock_guard l(mu);if(shutdown)return MF_E_SHUTDOWN;if(state!=MF_STREAM_STATE_RUNNING)return MF_E_INVALIDREQUEST;
        if(requests.size()>=8)return MF_E_NOTACCEPTING;requests.emplace_back(token);cv.notify_one();return S_OK;
    }
    HRESULT start(IMFMediaType* type){
        UINT64 size=0,rate=0;GUID sub{};TRY_HR(type->GetUINT64(MF_MT_FRAME_SIZE,&size));TRY_HR(type->GetUINT64(MF_MT_FRAME_RATE,&rate));TRY_HR(type->GetGUID(MF_MT_SUBTYPE,&sub));
        if(size!=pair64(mode.width,mode.height)||rate!=pair64(mode.fps,1)||sub!=MFVideoFormat_NV12)return MF_E_INVALIDMEDIATYPE;
        TRY_HR(SetStreamState(MF_STREAM_STATE_RUNNING));PROPVARIANT time{};time.vt=VT_I8;time.hVal.QuadPart=MFGetSystemTime();return QueueEvent(MEStreamStarted,GUID_NULL,S_OK,&time);
    }
    HRESULT stop(){TRY_HR(SetStreamState(MF_STREAM_STATE_STOPPED));return QueueEvent(MEStreamStopped,GUID_NULL,S_OK,nullptr);}
    void run(){
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);PipeClient pipe;std::vector<BYTE> frame;uint64_t lastSequence=0;
        auto due=std::chrono::steady_clock::now();bool wasLive=false;
        for(;;){
            Ptr<IUnknown> token;uint64_t gen;
            {std::unique_lock l(mu);cv.wait(l,[&]{return shutdown||!requests.empty();});if(shutdown)break;token=std::move(requests.front());requests.pop_front();gen=generation;
             cv.wait_until(l,due,[&]{return shutdown||gen!=generation;});if(shutdown)break;if(gen!=generation)continue;}
            due=std::max(due+std::chrono::nanoseconds(1000000000/mode.fps),std::chrono::steady_clock::now());
            PipeReply reply;bool live=pipe.request(2,reply,&frame)&&reply.connected&&reply.width==mode.width&&reply.height==mode.height&&reply.fps==mode.fps&&reply.bytes==mode.width*mode.height*3/2&&GetTickCount64()-reply.tick<1000;
            try{
                Ptr<IMFSample> sample;Ptr<IMFMediaBuffer> buffer;Ptr<IMF2DBuffer> twoD;
                check(MFCreateSample(sample.put()),"sample");check(MFCreate2DMediaBuffer(mode.width,mode.height,0x3231564e,FALSE,buffer.put()),"NV12 buffer");check(buffer.as(twoD),"2D");
                BYTE* dst=nullptr;LONG stride=0;check(twoD->Lock2D(&dst,&stride),"Lock2D");
                for(uint32_t y=0;y<mode.height+mode.height/2;y++){
                    BYTE* row=dst+size_t(y)*stride;if(live)memcpy(row,frame.data()+size_t(y)*mode.width,mode.width);else memset(row,y<mode.height?16:128,mode.width);
                }
                twoD->Unlock2D();buffer->SetCurrentLength(mode.width*mode.height*3/2);sample->AddBuffer(buffer);
                sample->SetSampleTime(MFGetSystemTime());sample->SetSampleDuration(10000000/mode.fps);
                sample->SetUINT32(MFSampleExtension_CleanPoint,TRUE);
                if(live!=wasLive||(live&&lastSequence&&reply.sequence!=lastSequence+1))sample->SetUINT32(MFSampleExtension_Discontinuity,TRUE);
                wasLive=live;lastSequence=reply.sequence;if(token)sample->SetUnknown(MFSampleExtension_Token,token);
                std::lock_guard l(mu);if(!shutdown&&state==MF_STREAM_STATE_RUNNING&&gen==generation)events->QueueEventParamUnk(MEMediaSample,GUID_NULL,S_OK,sample);
            }catch(...){std::lock_guard l(mu);if(!shutdown)events->QueueEventParamVar(MEError,GUID_NULL,E_FAIL,nullptr);}
        }CoUninitialize();
    }
};

class Source final:public IMFMediaSourceEx,public IMFGetService,public IKsControl,public IMFSampleAllocatorControl{
public:
    COM_REFS
    std::mutex mu;Ptr<IMFMediaEventQueue> events;Ptr<IMFAttributes> attributes;Ptr<IMFPresentationDescriptor> descriptor;Ptr<Stream> stream;bool shutdown=false,started=false;
    Source(){++objects;}~Source(){Shutdown();--objects;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out)override{
        if(!out)return E_POINTER;*out=nullptr;
        if(id==IID_IUnknown||id==__uuidof(IMFMediaSourceEx)||id==__uuidof(IMFMediaSource)||id==__uuidof(IMFMediaEventGenerator))*out=static_cast<IMFMediaSourceEx*>(this);
        else if(id==__uuidof(IMFGetService))*out=static_cast<IMFGetService*>(this);
        else if(id==IID_IKsControl)*out=static_cast<IKsControl*>(this);
        else if(id==__uuidof(IMFSampleAllocatorControl))*out=static_cast<IMFSampleAllocatorControl*>(this);
        else return E_NOINTERFACE;AddRef();return S_OK;
    }
    HRESULT init(IMFAttributes* attrs){
        TRY_HR(MFCreateAttributes(attributes.put(),8));if(attrs)TRY_HR(attrs->CopyAllItems(attributes));TRY_HR(addProfiles(attributes));
        TRY_HR(MFCreateEventQueue(events.put()));
        PipeClient pipe;PipeReply info;if(!pipe.request(1,info)||!validMode({info.width,info.height,info.fps,0}))return HRESULT_FROM_WIN32(ERROR_NOT_READY);
        Mode m{info.width,info.height,info.fps,0};
        stream.p=new Stream;TRY_HR(stream->init(this,m));IMFStreamDescriptor* d=stream->descriptor;
        TRY_HR(MFCreatePresentationDescriptor(1,&d,descriptor.put()));return descriptor->SelectStream(0);
    }
    EVENTS
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* out)override{if(!out)return E_POINTER;std::lock_guard l(mu);*out=MFMEDIASOURCE_IS_LIVE;return shutdown?MF_E_SHUTDOWN:S_OK;}
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(IMFPresentationDescriptor** out)override{std::lock_guard l(mu);return shutdown?MF_E_SHUTDOWN:descriptor->Clone(out);}
    HRESULT STDMETHODCALLTYPE Pause()override{return MF_E_INVALID_STATE_TRANSITION;}
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor* pd,const GUID* format,const PROPVARIANT* pos)override{
        if(!pd||!pos)return E_POINTER;if(format&&*format!=GUID_NULL)return MF_E_UNSUPPORTED_TIME_FORMAT;if(pos->vt!=VT_EMPTY&&!(pos->vt==VT_I8&&pos->hVal.QuadPart==0))return MF_E_INVALIDREQUEST;
        std::lock_guard l(mu);if(shutdown)return MF_E_SHUTDOWN;DWORD count=0;TRY_HR(pd->GetStreamDescriptorCount(&count));if(count!=1)return MF_E_INVALIDSTREAMNUMBER;
        BOOL selected=FALSE;Ptr<IMFStreamDescriptor> d;TRY_HR(pd->GetStreamDescriptorByIndex(0,&selected,d.put()));DWORD id=9;TRY_HR(d->GetStreamIdentifier(&id));if(!selected||id!=0)return MF_E_INVALIDSTREAMNUMBER;
        Ptr<IMFMediaTypeHandler> handler;Ptr<IMFMediaType> t;TRY_HR(d->GetMediaTypeHandler(handler.put()));TRY_HR(handler->GetCurrentMediaType(t.put()));
        TRY_HR(events->QueueEventParamUnk(started?MEUpdatedStream:MENewStream,GUID_NULL,S_OK,static_cast<IMFMediaStream2*>(stream.p)));
        TRY_HR(stream->start(t));started=true;PROPVARIANT time{};time.vt=VT_I8;time.hVal.QuadPart=MFGetSystemTime();return events->QueueEventParamVar(MESourceStarted,GUID_NULL,S_OK,&time);
    }
    HRESULT STDMETHODCALLTYPE Stop()override{std::lock_guard l(mu);if(shutdown)return MF_E_SHUTDOWN;TRY_HR(stream->stop());return events->QueueEventParamVar(MESourceStopped,GUID_NULL,S_OK,nullptr);}
    HRESULT STDMETHODCALLTYPE Shutdown()override{
        Ptr<Stream> s;{std::lock_guard l(mu);if(shutdown)return S_OK;shutdown=true;s=stream;stream.reset();if(events)events->Shutdown();}if(s)s->end();return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSourceAttributes(IMFAttributes** out)override{std::lock_guard l(mu);return shutdown?MF_E_SHUTDOWN:attributes.copy(out);}
    HRESULT STDMETHODCALLTYPE GetStreamAttributes(DWORD id,IMFAttributes** out)override{std::lock_guard l(mu);return shutdown?MF_E_SHUTDOWN:id?MF_E_INVALIDSTREAMNUMBER:stream->attributes.copy(out);}
    HRESULT STDMETHODCALLTYPE SetD3DManager(IUnknown*)override{return S_OK;}
    HRESULT STDMETHODCALLTYPE GetService(REFGUID,REFIID,void** out)override{if(out)*out=nullptr;return MF_E_UNSUPPORTED_SERVICE;}
    HRESULT STDMETHODCALLTYPE SetDefaultAllocator(DWORD id,IUnknown*)override{return id?MF_E_INVALIDSTREAMNUMBER:S_OK;}
    HRESULT STDMETHODCALLTYPE GetAllocatorUsage(DWORD id,DWORD* input,MFSampleAllocatorUsage* usage)override{if(!input||!usage)return E_POINTER;if(id)return MF_E_INVALIDSTREAMNUMBER;*input=0;*usage=MFSampleAllocatorUsage_UsesCustomAllocator;return S_OK;}
    HRESULT STDMETHODCALLTYPE KsProperty(PKSPROPERTY,ULONG,void*,ULONG,ULONG* n)override{if(n)*n=0;return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);}
    HRESULT STDMETHODCALLTYPE KsMethod(PKSMETHOD,ULONG,void*,ULONG,ULONG* n)override{if(n)*n=0;return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);}
    HRESULT STDMETHODCALLTYPE KsEvent(PKSEVENT,ULONG,void*,ULONG,ULONG* n)override{if(n)*n=0;return HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND);}
};

// IMFActivate owns a normal MF attribute store; it never invents attribute behavior.
#define ATTR(method,params,args) HRESULT STDMETHODCALLTYPE method params override{return attrs->method args;}
class Activation final:public IMFActivate{
public:
    COM_REFS
    Ptr<IMFAttributes> attrs;Activation(){++objects;check(MFCreateAttributes(attrs.put(),8),"activation attributes");}~Activation(){--objects;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out)override{if(!out)return E_POINTER;*out=nullptr;if(id!=IID_IUnknown&&id!=__uuidof(IMFAttributes)&&id!=__uuidof(IMFActivate))return E_NOINTERFACE;*out=static_cast<IMFActivate*>(this);AddRef();return S_OK;}
    ATTR(GetItem,(REFGUID a,PROPVARIANT* b),(a,b)) ATTR(GetItemType,(REFGUID a,MF_ATTRIBUTE_TYPE* b),(a,b))
    ATTR(CompareItem,(REFGUID a,REFPROPVARIANT b,BOOL* c),(a,b,c)) ATTR(Compare,(IMFAttributes* a,MF_ATTRIBUTES_MATCH_TYPE b,BOOL* c),(a,b,c))
    ATTR(GetUINT32,(REFGUID a,UINT32* b),(a,b)) ATTR(GetUINT64,(REFGUID a,UINT64* b),(a,b)) ATTR(GetDouble,(REFGUID a,double* b),(a,b)) ATTR(GetGUID,(REFGUID a,GUID* b),(a,b))
    ATTR(GetStringLength,(REFGUID a,UINT32* b),(a,b)) ATTR(GetString,(REFGUID a,LPWSTR b,UINT32 c,UINT32* d),(a,b,c,d)) ATTR(GetAllocatedString,(REFGUID a,LPWSTR* b,UINT32* c),(a,b,c))
    ATTR(GetBlobSize,(REFGUID a,UINT32* b),(a,b)) ATTR(GetBlob,(REFGUID a,UINT8* b,UINT32 c,UINT32* d),(a,b,c,d)) ATTR(GetAllocatedBlob,(REFGUID a,UINT8** b,UINT32* c),(a,b,c))
    ATTR(GetUnknown,(REFGUID a,REFIID b,void** c),(a,b,c)) ATTR(SetItem,(REFGUID a,REFPROPVARIANT b),(a,b)) ATTR(DeleteItem,(REFGUID a),(a)) ATTR(DeleteAllItems,(),())
    ATTR(SetUINT32,(REFGUID a,UINT32 b),(a,b)) ATTR(SetUINT64,(REFGUID a,UINT64 b),(a,b)) ATTR(SetDouble,(REFGUID a,double b),(a,b)) ATTR(SetGUID,(REFGUID a,REFGUID b),(a,b))
    ATTR(SetString,(REFGUID a,LPCWSTR b),(a,b)) ATTR(SetBlob,(REFGUID a,const UINT8* b,UINT32 c),(a,b,c)) ATTR(SetUnknown,(REFGUID a,IUnknown* b),(a,b))
    ATTR(LockStore,(),()) ATTR(UnlockStore,(),()) ATTR(GetCount,(UINT32* a),(a)) ATTR(GetItemByIndex,(UINT32 a,GUID* b,PROPVARIANT* c),(a,b,c)) ATTR(CopyAllItems,(IMFAttributes* a),(a))
    HRESULT STDMETHODCALLTYPE ActivateObject(REFIID id,void** out)override{
        if(!out)return E_POINTER;*out=nullptr;Source* s=nullptr;
        try{s=new Source;HRESULT h=s->init(attrs);if(SUCCEEDED(h))h=s->QueryInterface(id,out);if(FAILED(h))s->Shutdown();s->Release();return h;}catch(...){if(s){s->Shutdown();s->Release();}return E_FAIL;}
    }
    HRESULT STDMETHODCALLTYPE ShutdownObject()override{return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE DetachObject()override{return E_NOTIMPL;}
};
class Factory final:public IClassFactory{
public:
    COM_REFS
    Factory(){++objects;}~Factory(){--objects;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out)override{if(!out)return E_POINTER;*out=nullptr;if(id!=IID_IUnknown&&id!=IID_IClassFactory)return E_NOINTERFACE;*out=static_cast<IClassFactory*>(this);AddRef();return S_OK;}
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer,REFIID id,void** out)override{if(outer)return CLASS_E_NOAGGREGATION;if(!out)return E_POINTER;*out=nullptr;try{auto a=new Activation;HRESULT h=a->QueryInterface(id,out);a->Release();return h;}catch(...){return E_OUTOFMEMORY;}}
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock)override{if(lock)++objects;else --objects;return S_OK;}
};
extern "C" __declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID cls,REFIID id,void** out){if(cls!=CameraCLSID)return CLASS_E_CLASSNOTAVAILABLE;auto f=new Factory;HRESULT h=f->QueryInterface(id,out);f->Release();return h;}
extern "C" __declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(){return objects==0?S_OK:S_FALSE;}
extern "C" __declspec(dllexport) HRESULT WINAPI DllRegisterServer(){
    wchar_t path[32768];GetModuleFileNameW(moduleHandle,path,32768);std::wstring key=L"Software\\Classes\\CLSID\\";key+=CameraCLSIDText;key+=L"\\InprocServer32";
    HKEY h;LONG e=RegCreateKeyExW(HKEY_LOCAL_MACHINE,key.c_str(),0,nullptr,0,KEY_WRITE,nullptr,&h,nullptr);if(e)return HRESULT_FROM_WIN32(e);
    e=RegSetValueExW(h,nullptr,0,REG_SZ,(BYTE*)path,(DWORD)((wcslen(path)+1)*2));if(!e)e=RegSetValueExW(h,L"ThreadingModel",0,REG_SZ,(BYTE*)L"Both",10);RegCloseKey(h);return HRESULT_FROM_WIN32(e);
}
extern "C" __declspec(dllexport) HRESULT WINAPI DllUnregisterServer(){std::wstring key=L"Software\\Classes\\CLSID\\";key+=CameraCLSIDText;LONG e=RegDeleteTreeW(HKEY_LOCAL_MACHINE,key.c_str());return e==ERROR_FILE_NOT_FOUND?S_OK:HRESULT_FROM_WIN32(e);}
BOOL WINAPI DllMain(HINSTANCE h,DWORD reason,LPVOID){if(reason==DLL_PROCESS_ATTACH){moduleHandle=h;DisableThreadLibraryCalls(h);}return TRUE;}
