#pragma once
#include "common.hpp"
#include <map>
#include <sddl.h>

struct FrameStore{
    std::mutex mu;Mode mode;std::vector<BYTE> pixels;bool connected=false;uint64_t sequence=0,tick=0,requests=0;
    void configure(Mode m){std::lock_guard l(mu);mode=m;pixels.clear();connected=false;sequence=0;tick=0;}
    void clear(){std::lock_guard l(mu);pixels.clear();connected=false;tick=0;}
    void publish(std::vector<BYTE>&& data){std::lock_guard l(mu);pixels=std::move(data);connected=true;tick=GetTickCount64();++sequence;}
};
class PipeServer{
    FrameStore& store;HANDLE halt=CreateEventW(nullptr,TRUE,FALSE,nullptr);std::thread acceptThread;std::vector<std::thread> clients;
    std::atomic<int> active{0};
    void serve(HANDLE h){
        while(WaitForSingleObject(halt,0)!=WAIT_OBJECT_0){
            uint32_t command=0;if(!pipeIO(h,&command,4,false,1000))break;if(command!=1&&command!=2)break;
            PipeReply reply;std::vector<BYTE> copy;
            {std::lock_guard l(store.mu);reply.width=store.mode.width;reply.height=store.mode.height;reply.fps=store.mode.fps;reply.sequence=store.sequence;reply.tick=store.tick;
             reply.connected=store.connected&&GetTickCount64()-store.tick<1000;
             if(command==2){++store.requests;if(reply.connected){copy=store.pixels;reply.bytes=(uint32_t)copy.size();}}}
            if(!pipeIO(h,&reply,sizeof(reply),true)||(!copy.empty()&&!pipeIO(h,copy.data(),(DWORD)copy.size(),true)))break;
        }DisconnectNamedPipe(h);CloseHandle(h);--active;
    }
    void accept(){
        PSECURITY_DESCRIPTOR sd=nullptr;
        // OW = creating user, LS = Frame Server, SY = monitor. No remote clients.
        if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GRGW;;;LS)(A;;GA;;;OW)",SDDL_REVISION_1,&sd,nullptr))return;
        SECURITY_ATTRIBUTES sa{sizeof(sa),sd,FALSE};
        while(WaitForSingleObject(halt,0)!=WAIT_OBJECT_0){
            HANDLE h=CreateNamedPipeW(PipeName,PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED,PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,16,65536,65536,0,&sa);
            if(h==INVALID_HANDLE_VALUE)break;
            OVERLAPPED ov{};ov.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);BOOL ok=ConnectNamedPipe(h,&ov);DWORD error=GetLastError();
            if(!ok&&error==ERROR_IO_PENDING){HANDLE waits[]={halt,ov.hEvent};if(WaitForMultipleObjects(2,waits,FALSE,INFINITE)==WAIT_OBJECT_0){CancelIoEx(h,&ov);DWORD n;GetOverlappedResult(h,&ov,&n,TRUE);CloseHandle(ov.hEvent);CloseHandle(h);break;}DWORD n;ok=GetOverlappedResult(h,&ov,&n,FALSE);}
            else if(!ok&&error==ERROR_PIPE_CONNECTED)ok=TRUE;
            CloseHandle(ov.hEvent);
            if(ok&&active<12){++active;clients.emplace_back([this,h]{serve(h);});}else CloseHandle(h);
        }LocalFree(sd);
    }
public:
    explicit PipeServer(FrameStore& s):store(s){acceptThread=std::thread([this]{accept();});}
    ~PipeServer(){SetEvent(halt);if(acceptThread.joinable())acceptThread.join();for(auto& t:clients)if(t.joinable())t.join();CloseHandle(halt);}
};

// Strict, bounded XML-plist reader. Only dictionaries/arrays/scalars used by usbmux.
struct Plist{
    std::string value;std::map<std::string,Plist> dict;std::vector<Plist> array;
    const Plist& at(const std::string& k)const{static Plist empty;auto i=dict.find(k);return i==dict.end()?empty:i->second;}
    uint32_t number()const{if(value.empty())throw std::runtime_error("usbmux: отсутствует числовое поле");size_t n;auto v=std::stoul(value,&n);if(n!=value.size()||v>UINT32_MAX)throw std::runtime_error("usbmux: неверное число");return (uint32_t)v;}
};
class PlistReader{
    const std::string& s;size_t p=0;
    void ws(){while(p<s.size()&&isspace((unsigned char)s[p]))++p;}
    bool take(const std::string& v){ws();if(s.compare(p,v.size(),v)!=0)return false;p+=v.size();return true;}
    std::string scalar(const std::string& tag){size_t e=s.find("</"+tag+">",p);if(e==std::string::npos)throw std::runtime_error("usbmux: некорректный XML");auto r=s.substr(p,e-p);p=e+tag.size()+3;return r;}
    Plist parse(unsigned depth){
        if(depth>24)throw std::runtime_error("usbmux: вложенность XML");Plist v;
        if(take("<dict>")){while(!take("</dict>")){if(!take("<key>"))throw std::runtime_error("usbmux: key");auto key=scalar("key");v.dict.emplace(key,parse(depth+1));}}
        else if(take("<array>")){while(!take("</array>")){if(v.array.size()>1024)throw std::runtime_error("usbmux: array");v.array.push_back(parse(depth+1));}}
        else if(take("<dict/>")){}else if(take("<array/>")){}else if(take("<true/>"))v.value="1";else if(take("<false/>"))v.value="0";
        else {bool found=false;for(auto tag:{"string","integer","data","date","real"}){if(take(std::string("<")+tag+">")){v.value=scalar(tag);found=true;break;}if(take(std::string("<")+tag+"/>")){found=true;break;}}if(!found)throw std::runtime_error("usbmux: неизвестный XML-тег");}
        return v;
    }
public:
    explicit PlistReader(const std::string& s):s(s){}
    Plist read(){if(s.size()>1024*1024)throw std::runtime_error("usbmux: слишком большой plist");auto a=s.find("<plist");if(a==std::string::npos)throw std::runtime_error("usbmux: plist");p=s.find('>',a);if(p==std::string::npos)throw std::runtime_error("usbmux: plist");++p;auto v=parse(0);if(!take("</plist>"))throw std::runtime_error("usbmux: конец plist");return v;}
};
inline bool socketIO(SOCKET s,void* data,size_t size,bool write){char* p=(char*)data;while(size){int n=write?send(s,p,(int)size,0):recv(s,p,(int)size,0);if(n<=0)return false;p+=n;size-=n;}return true;}
struct Socket{
    SOCKET s=INVALID_SOCKET;~Socket(){if(s!=INVALID_SOCKET)closesocket(s);}Socket()=default;Socket(const Socket&)=delete;
    SOCKET detach(){auto v=s;s=INVALID_SOCKET;return v;}
};
inline SOCKET openMux(uint16_t port=27015){
    Socket s;s.s=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);if(s.s==INVALID_SOCKET)throw std::runtime_error("Не удалось создать USB-сокет");
    DWORD timeout=2000;setsockopt(s.s,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,4);setsockopt(s.s,SOL_SOCKET,SO_SNDTIMEO,(char*)&timeout,4);
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(connect(s.s,(sockaddr*)&a,sizeof(a)))throw std::runtime_error("Служба Apple USB недоступна. Установите Apple Devices и разблокируйте iPhone.");return s.detach();
}
inline Plist muxRequest(SOCKET s,const std::string& message,const std::string& extra=""){
    std::string xml="<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict><key>MessageType</key><string>"+message+"</string><key>ClientVersionString</key><string>iPhoneCamera 1.0</string><key>ProgName</key><string>iPhoneCamera</string><key>kLibUSBMuxVersion</key><integer>3</integer>"+extra+"</dict></plist>";
    uint32_t h[4]={(uint32_t)xml.size()+16,1,8,1};if(!socketIO(s,h,16,true)||!socketIO(s,xml.data(),xml.size(),true)||!socketIO(s,h,16,false)||h[0]<16||h[0]>1024*1024||h[1]!=1||h[2]!=8||h[3]!=1)throw std::runtime_error("Некорректный ответ службы Apple USB");
    std::string body(h[0]-16,0);if(!socketIO(s,body.data(),body.size(),false))throw std::runtime_error("Служба Apple USB прервала ответ");return PlistReader(body).read();
}
inline std::vector<uint32_t> usbDevices(uint16_t port=27015){Socket s;s.s=openMux(port);auto result=muxRequest(s.s,"ListDevices");std::vector<uint32_t> ids;for(auto& device:result.at("DeviceList").array)if(device.at("Properties").at("ConnectionType").value=="USB")ids.push_back(device.at("DeviceID").number());return ids;}
inline SOCKET connectPhone(uint32_t id,uint16_t port=27015){Socket s;s.s=openMux(port);auto reply=muxRequest(s.s,"Connect","<key>DeviceID</key><integer>"+std::to_string(id)+"</integer><key>PortNumber</key><integer>"+std::to_string(htons(49152))+"</integer>");if(reply.at("Number").number()!=0)throw std::runtime_error("iPhone найден. Откройте iPhone Camera на телефоне и нажмите «Начать».");return s.detach();}
inline void sendPacket(SOCKET s,uint16_t type,const void* data,uint32_t size){WireHeader h;h.type=type;h.length=size;if(!socketIO(s,&h,sizeof(h),true)||(size&&!socketIO(s,const_cast<void*>(data),size,true)))throw std::runtime_error("USB: ошибка отправки");}
inline WireHeader receivePacket(SOCKET s,std::vector<BYTE>& data){WireHeader h;if(!socketIO(s,&h,sizeof(h),false))throw std::runtime_error("USB отключён или телефон остановил передачу");if(h.magic!=Magic||h.version!=1||h.length>16*1024*1024||h.type<2||h.type>5)throw std::runtime_error("USB: неверный заголовок потока");data.resize(h.length);if(h.length&&!socketIO(s,data.data(),h.length,false))throw std::runtime_error("USB: неполный видеокадр");return h;}
