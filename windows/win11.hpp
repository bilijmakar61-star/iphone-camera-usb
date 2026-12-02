#pragma once
#include "common.hpp"
#include <devpropdef.h>
// ABI declarations for Windows 11 APIs absent from mingw-w64's older SDK.
// Signatures and IIDs verified against Microsoft's win32metadata SDK headers.
#ifndef __IMFMediaStream2_INTERFACE_DEFINED__
MIDL_INTERFACE("C5BC37D6-75C7-46A1-A132-81B5F723C20F") IMFMediaStream2:IMFMediaStream{
    virtual HRESULT STDMETHODCALLTYPE SetStreamState(MF_STREAM_STATE)=0;
    virtual HRESULT STDMETHODCALLTYPE GetStreamState(MF_STREAM_STATE*)=0;
};
__CRT_UUID_DECL(IMFMediaStream2,0xc5bc37d6,0x75c7,0x46a1,0xa1,0x32,0x81,0xb5,0xf7,0x23,0xc2,0x0f)
#endif
#ifndef __IMFSampleAllocatorControl_INTERFACE_DEFINED__
enum MFSampleAllocatorUsage{MFSampleAllocatorUsage_UsesProvidedAllocator=0,MFSampleAllocatorUsage_UsesCustomAllocator=1,MFSampleAllocatorUsage_DoesNotAllocate=2};
MIDL_INTERFACE("DA62B958-3A38-4A97-BD27-149C640C0771") IMFSampleAllocatorControl:IUnknown{
    virtual HRESULT STDMETHODCALLTYPE SetDefaultAllocator(DWORD,IUnknown*)=0;
    virtual HRESULT STDMETHODCALLTYPE GetAllocatorUsage(DWORD,DWORD*,MFSampleAllocatorUsage*)=0;
};
__CRT_UUID_DECL(IMFSampleAllocatorControl,0xda62b958,0x3a38,0x4a97,0xbd,0x27,0x14,0x9c,0x64,0x0c,0x07,0x71)
#endif
enum MFVirtualCameraType{MFVirtualCameraType_SoftwareCameraSource=0};
enum MFVirtualCameraLifetime{MFVirtualCameraLifetime_Session=0,MFVirtualCameraLifetime_System=1};
enum MFVirtualCameraAccess{MFVirtualCameraAccess_CurrentUser=0,MFVirtualCameraAccess_AllUsers=1};
struct IMFCameraSyncObject;
MIDL_INTERFACE("1C08A864-EF6C-4C75-AF59-5F2D68DA9563") IMFVirtualCamera:IMFAttributes{
    virtual HRESULT STDMETHODCALLTYPE AddDeviceSourceInfo(LPCWSTR)=0;
    virtual HRESULT STDMETHODCALLTYPE AddProperty(const DEVPROPKEY*,DEVPROPTYPE,const BYTE*,ULONG)=0;
    virtual HRESULT STDMETHODCALLTYPE AddRegistryEntry(LPCWSTR,LPCWSTR,DWORD,const BYTE*,ULONG)=0;
    virtual HRESULT STDMETHODCALLTYPE Start(IMFAsyncCallback*)=0;
    virtual HRESULT STDMETHODCALLTYPE Stop()=0;
    virtual HRESULT STDMETHODCALLTYPE Remove()=0;
    virtual HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource**)=0;
    virtual HRESULT STDMETHODCALLTYPE SendCameraProperty(REFGUID,ULONG,ULONG,void*,ULONG,void*,ULONG,ULONG*)=0;
    virtual HRESULT STDMETHODCALLTYPE CreateSyncEvent(REFGUID,ULONG,ULONG,HANDLE,IMFCameraSyncObject**)=0;
    virtual HRESULT STDMETHODCALLTYPE CreateSyncSemaphore(REFGUID,ULONG,ULONG,HANDLE,LONG,IMFCameraSyncObject**)=0;
    virtual HRESULT STDMETHODCALLTYPE Shutdown()=0;
};
using CreateCameraFn=HRESULT(WINAPI*)(MFVirtualCameraType,MFVirtualCameraLifetime,MFVirtualCameraAccess,LPCWSTR,LPCWSTR,const GUID*,ULONG,IMFVirtualCamera**);
inline constexpr GUID StreamID={0x11bd5120,0xd124,0x446b,{0x88,0xe6,0x17,0x06,0x02,0x57,0xff,0xf9}};
inline constexpr GUID StreamCategory={0x2939e7b8,0xa62e,0x4579,{0xb6,0x74,0xd4,0x07,0x3d,0xfa,0xbb,0xba}};
inline constexpr GUID StreamShared={0x1cb378e9,0xb279,0x41d4,{0xaf,0x97,0x34,0xa2,0x43,0xe6,0x83,0x20}};
inline constexpr GUID FrameSourceTypes={0x17145fd1,0x1b2b,0x423c,{0x80,0x01,0x2b,0x68,0x33,0xed,0x35,0x88}};
struct SensorProfileId{GUID type;UINT32 index,unused;};
struct SensorProfileABI:IUnknown{
    virtual HRESULT STDMETHODCALLTYPE GetProfileId(SensorProfileId*)=0;
    virtual HRESULT STDMETHODCALLTYPE AddProfileFilter(UINT32,LPCWSTR)=0;
    virtual HRESULT STDMETHODCALLTYPE IsMediaTypeSupported(UINT32,IMFMediaType*,BOOL*)=0;
    virtual HRESULT STDMETHODCALLTYPE AddBlockedControl(LPCWSTR)=0;
};
struct SensorProfileCollectionABI:IUnknown{
    virtual DWORD STDMETHODCALLTYPE GetProfileCount()=0;
    virtual HRESULT STDMETHODCALLTYPE GetProfile(DWORD,SensorProfileABI**)=0;
    virtual HRESULT STDMETHODCALLTYPE AddProfile(SensorProfileABI*)=0;
    virtual HRESULT STDMETHODCALLTYPE FindProfile(SensorProfileId*,SensorProfileABI**)=0;
    virtual void STDMETHODCALLTYPE RemoveProfileByIndex(DWORD)=0;
    virtual void STDMETHODCALLTYPE RemoveProfile(SensorProfileId*)=0;
};
extern "C" __declspec(dllimport) HRESULT WINAPI MFCreateSensorProfile(REFGUID,UINT32,LPCWSTR,SensorProfileABI**);
extern "C" __declspec(dllimport) HRESULT WINAPI MFCreateSensorProfileCollection(SensorProfileCollectionABI**);
inline HRESULT addProfiles(IMFAttributes* attributes){
    constexpr GUID legacy={0xb4894d81,0x62b7,0x4eec,{0x87,0x40,0x80,0x65,0x8c,0x4a,0x9d,0x3e}};
    constexpr GUID highRate={0x566e6113,0x8c35,0x48e7,{0xb8,0x9f,0xd2,0x3f,0xdc,0x12,0x19,0xdc}};
    constexpr GUID profileCollection={0x36ebdc44,0xb12c,0x441b,{0x89,0xf4,0x08,0xb2,0xf4,0x1a,0x9c,0xfc}};
    Ptr<SensorProfileCollectionABI> collection;Ptr<SensorProfileABI> profile;
    TRY_HR(MFCreateSensorProfileCollection(collection.put()));TRY_HR(MFCreateSensorProfile(legacy,0,nullptr,profile.put()));
    TRY_HR(profile->AddProfileFilter(0,L"((RES==;FRT<=60,1;SUT==))"));TRY_HR(collection->AddProfile(profile));
    TRY_HR(MFCreateSensorProfile(highRate,0,nullptr,profile.put()));TRY_HR(profile->AddProfileFilter(0,L"((RES==;FRT>=60,1;SUT==))"));TRY_HR(collection->AddProfile(profile));
    return attributes->SetUnknown(profileCollection,collection);
}
