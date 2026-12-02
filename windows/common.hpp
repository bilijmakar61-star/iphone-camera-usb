#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mftransform.h>
#include <ks.h>
#include <ksmedia.h>
#include <ksproxy.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>
#include <cstdio>

template<class T> struct Ptr {
    T* p=nullptr;
    Ptr()=default; explicit Ptr(T* v):p(v){if(p)p->AddRef();}
    Ptr(const Ptr& v):Ptr(v.p){} Ptr(Ptr&& v) noexcept:p(v.p){v.p=nullptr;}
    ~Ptr(){reset();} void reset(){if(p)p->Release();p=nullptr;}
    Ptr& operator=(const Ptr& v){if(this!=&v){reset();p=v.p;if(p)p->AddRef();}return *this;}
    Ptr& operator=(Ptr&& v) noexcept {if(this!=&v){reset();p=v.p;v.p=nullptr;}return *this;}
    T* operator->()const{return p;} operator T*()const{return p;}
    T** put(){reset();return &p;} T* detach(){T* v=p;p=nullptr;return v;}
    HRESULT copy(T** out){if(!out)return E_POINTER;*out=p;if(p)p->AddRef();return S_OK;}
    template<class U> HRESULT as(Ptr<U>& out){return p?p->QueryInterface(__uuidof(U),(void**)out.put()):E_POINTER;}
};
inline void check(HRESULT hr,const char* what){if(FAILED(hr)){char b[200];snprintf(b,sizeof(b),"%s (HRESULT 0x%08lX)",what,(unsigned long)hr);throw std::runtime_error(b);}}
#define TRY_HR(x) do{HRESULT _hr=(x);if(FAILED(_hr))return _hr;}while(0)
inline std::wstring wide(const std::string& s){int n=MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0);std::wstring r(n,0);MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),r.data(),n);return r;}
inline uint64_t pair64(uint32_t a,uint32_t b){return (uint64_t(a)<<32)|b;}
struct Mode{uint32_t width=3840,height=2160,fps=30,bitrate=60000000;};
inline bool validMode(const Mode& m){return (m.width==3840&&m.height==2160&&m.fps==30)||(m.width==1920&&m.height==1080&&(m.fps==30||m.fps==60));}
inline Ptr<IMFMediaType> videoType(Mode m,GUID subtype=MFVideoFormat_NV12){
    Ptr<IMFMediaType> t;check(MFCreateMediaType(t.put()),"MFCreateMediaType");
    check(t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video),"major");check(t->SetGUID(MF_MT_SUBTYPE,subtype),"subtype");
    t->SetUINT64(MF_MT_FRAME_SIZE,pair64(m.width,m.height));t->SetUINT64(MF_MT_FRAME_RATE,pair64(m.fps,1));
    t->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO,pair64(1,1));t->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
    t->SetUINT32(MF_MT_VIDEO_PRIMARIES,MFVideoPrimaries_BT709);t->SetUINT32(MF_MT_TRANSFER_FUNCTION,MFVideoTransFunc_709);
    t->SetUINT32(MF_MT_YUV_MATRIX,MFVideoTransferMatrix_BT709);t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,MFNominalRange_16_235);
    if(subtype==MFVideoFormat_NV12){t->SetUINT32(MF_MT_DEFAULT_STRIDE,m.width);t->SetUINT32(MF_MT_SAMPLE_SIZE,m.width*m.height*3/2);t->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES,TRUE);t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT,TRUE);}
    return t;
}
inline constexpr GUID CameraCLSID={0x194a4301,0x880b,0x49d1,{0xa9,0x45,0x28,0xf3,0x04,0xf2,0x69,0x01}};
inline constexpr wchar_t CameraCLSIDText[]=L"{194A4301-880B-49D1-A945-28F304F26901}";
inline constexpr uint32_t Magic=0x4d414349;
#pragma pack(push,1)
struct WireHeader{uint32_t magic=Magic;uint16_t version=1,type=0;uint32_t length=0,flags=0;uint64_t pts=0,sequence=0;};
struct WireConfig{uint32_t width,height,fps,bitrate,codec=0x34363248,range=0;};
struct PipeReply{uint32_t magic=Magic,width=0,height=0,fps=0,bytes=0,connected=0;uint64_t sequence=0,tick=0;};
#pragma pack(pop)
static_assert(sizeof(WireHeader)==32&&sizeof(WireConfig)==24&&sizeof(PipeReply)==40);
inline constexpr wchar_t PipeName[]=L"\\\\.\\pipe\\iPhoneCamera.194A4301.v1";

// Bounded overlapped pipe I/O: no Frame Server callback waits indefinitely.
inline bool pipeIO(HANDLE h,void* bytes,DWORD size,bool write,DWORD timeout=750){
    BYTE* p=(BYTE*)bytes;
    while(size){OVERLAPPED ov{};ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);if(!ov.hEvent)return false;
        DWORD done=0;BOOL ok=write?WriteFile(h,p,size,&done,&ov):ReadFile(h,p,size,&done,&ov);
        if(!ok&&GetLastError()==ERROR_IO_PENDING){if(WaitForSingleObject(ov.hEvent,timeout)==WAIT_OBJECT_0)ok=GetOverlappedResult(h,&ov,&done,FALSE);else{CancelIoEx(h,&ov);GetOverlappedResult(h,&ov,&done,TRUE);ok=FALSE;}}
        CloseHandle(ov.hEvent);if(!ok||!done)return false;p+=done;size-=done;
    }return true;
}
struct PipeClient{
    HANDLE h=INVALID_HANDLE_VALUE;
    ~PipeClient(){close();} void close(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);h=INVALID_HANDLE_VALUE;}
    bool request(uint32_t command,PipeReply& reply,std::vector<BYTE>* frame=nullptr){
        if(h==INVALID_HANDLE_VALUE)h=CreateFileW(PipeName,GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if(h==INVALID_HANDLE_VALUE)return false;
        DWORD timeout=command==1?150:750;
        if(!pipeIO(h,&command,4,true,timeout)||!pipeIO(h,&reply,sizeof(reply),false,timeout)||reply.magic!=Magic||reply.bytes>3840*2160*3/2){close();return false;}
        if(reply.bytes){if(!frame){close();return false;}frame->resize(reply.bytes);if(!pipeIO(h,frame->data(),reply.bytes,false)){close();return false;}}
        return true;
    }
};
