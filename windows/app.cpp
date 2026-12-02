#include "win11.hpp"
#include "transport.hpp"
#include "decoder.hpp"
#include <commctrl.h>
#include <shellapi.h>

class Receiver{
    FrameStore& store;std::thread worker;std::atomic<bool> halt{false};std::mutex statusMutex,socketMutex;SOCKET activeSocket=INVALID_SOCKET;
    std::wstring text=L"Подключите iPhone кабелем USB-C с передачей данных";double fps=0,mbps=0;uint64_t totalFrames=0;
    void status(std::wstring s){std::lock_guard l(statusMutex);text=std::move(s);}
    void run(Mode mode){
        CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try{
            HMODULE dll=LoadLibraryW(L"mfsensorgroup.dll");if(!dll)throw std::runtime_error("Требуется Windows 11 (сборка 22000 или новее)");
            auto create=(CreateCameraFn)GetProcAddress(dll,"MFCreateVirtualCamera");if(!create)throw std::runtime_error("MF Virtual Camera недоступна в этой версии Windows");
            Ptr<IMFVirtualCamera> camera;HRESULT hr=create(MFVirtualCameraType_SoftwareCameraSource,MFVirtualCameraLifetime_Session,MFVirtualCameraAccess_CurrentUser,L"iPhone Camera",CameraCLSIDText,nullptr,0,camera.put());
            check(hr,"Создание виртуальной камеры. Выполните Install.cmd и разрешите доступ к камере в Windows");
            check(camera->Start(nullptr),"Запуск виртуальной камеры. Выполните Install.cmd, затем перезапустите программу");
            while(!halt){
                try{
                    status(L"Поиск iPhone по USB…");auto ids=usbDevices();if(ids.empty())throw std::runtime_error("iPhone по USB не найден. Разблокируйте телефон и подтвердите «Доверять».");
                    Socket phone;
                    for(auto id:ids){try{phone.s=connectPhone(id);break;}catch(const std::exception& e){if(id==ids.back())throw;}}
                    {std::lock_guard l(socketMutex);activeSocket=phone.s;if(halt)shutdown(phone.s,SD_BOTH);}
                    try{
                        status(L"USB подключён. Настройка камеры iPhone…");DWORD timeout=10000;setsockopt(phone.s,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,4);
                        WireConfig request{mode.width,mode.height,mode.fps,mode.bitrate};sendPacket(phone.s,1,&request,sizeof(request));
                        std::vector<BYTE> bytes;auto h=receivePacket(phone.s,bytes);
                        if(h.type==4)throw std::runtime_error(std::string(bytes.begin(),bytes.end()));
                        if(h.type!=2||bytes.size()!=sizeof(WireConfig))throw std::runtime_error("Телефон не подтвердил формат");
                        WireConfig actual;memcpy(&actual,bytes.data(),sizeof(actual));
                        if(actual.width!=mode.width||actual.height!=mode.height||actual.fps!=mode.fps||actual.codec!=0x34363248||actual.range!=0)throw std::runtime_error("Телефон вернул другой формат; автоматическое увеличение разрешения запрещено");
                        timeout=2000;setsockopt(phone.s,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,4);
                        Decoder decoder(mode);status(L"USB · основная камера 1× · H.264 SDR → NV12 (декодирование CPU)");
                        auto begin=std::chrono::steady_clock::now();uint64_t count=0,received=0,last=0;bool first=true;
                        while(!halt){
                            h=receivePacket(phone.s,bytes);if(h.type==4)throw std::runtime_error(std::string(bytes.begin(),bytes.end()));if(h.type==5)throw std::runtime_error("Передача на телефоне остановлена");
                            if(h.type!=3||bytes.empty()||(!first&&h.sequence!=last+1))throw std::runtime_error("USB: нарушена последовательность H.264");
                            if(first&&!(h.flags&1))throw std::runtime_error("Первый кадр не является ключевым");first=false;last=h.sequence;received+=bytes.size();
                            decoder.push(bytes,h,[&](std::vector<BYTE>&& pixels){store.publish(std::move(pixels));++count;++totalFrames;});
                            double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
                            if(seconds>=1){std::lock_guard l(statusMutex);fps=count/seconds;mbps=received*8/seconds/1000000;count=received=0;begin=std::chrono::steady_clock::now();}
                        }
                    }catch(...){std::lock_guard l(socketMutex);activeSocket=INVALID_SOCKET;throw;}
                    {std::lock_guard l(socketMutex);activeSocket=INVALID_SOCKET;}
                }catch(const std::exception& e){store.clear();{std::lock_guard l(statusMutex);fps=mbps=0;}if(!halt)status(wide(e.what())+L" Автоподключение…");}
                for(int i=0;i<10&&!halt;i++)std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            camera->Stop();camera->Shutdown();camera.reset();FreeLibrary(dll);
        }catch(const std::exception& e){status(wide(e.what()));halt=true;}
        store.clear();CoUninitialize();
    }
public:
    std::atomic<bool> active{false};
    explicit Receiver(FrameStore& s):store(s){}~Receiver(){stop();}
    void start(Mode m){stop();halt=false;active=true;store.configure(m);worker=std::thread([this,m]{run(m);active=false;});}
    void stop(){halt=true;{std::lock_guard l(socketMutex);if(activeSocket!=INVALID_SOCKET)shutdown(activeSocket,SD_BOTH);}if(worker.joinable())worker.join();active=false;store.clear();status(L"Передача остановлена");}
    std::wstring getStatus(){std::lock_guard l(statusMutex);return text;}
    std::wstring getMetrics(){std::lock_guard l(statusMutex);Mode m;uint64_t seq;bool live;{std::lock_guard f(store.mu);m=store.mode;seq=store.sequence;live=store.connected&&GetTickCount64()-store.tick<1000;}wchar_t b[250];
        if(!live)swprintf(b,250,L"Выбранный режим: %u×%u / %u FPS\nИзображение не поступает · 0 FPS · 0 Мбит/с",m.width,m.height,m.fps);
        else swprintf(b,250,L"Кадры на ПК: %u×%u · %.1f FPS · H.264 %.1f Мбит/с\nВыход камеры: NV12 SDR · %u FPS по формату · уникальных кадров: %llu",m.width,m.height,fps,mbps,m.fps,(unsigned long long)seq);return b;}
};

struct App{
    FrameStore frames;PipeServer server{frames};Receiver receiver{frames};HWND window,status,metrics,quality,start,stop;HFONT font=nullptr;
    Mode selected(){int n=(int)SendMessageW(quality,CB_GETCURSEL,0,0);return n==1?Mode{1920,1080,30,24000000}:n==2?Mode{1920,1080,60,40000000}:Mode{};}
    void make(HWND w){
        window=w;font=CreateFontW(-18,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        auto control=[&](const wchar_t* cls,const wchar_t* title,DWORD style,int x,int y,int width,int height,int id){HWND h=CreateWindowW(cls,title,WS_CHILD|WS_VISIBLE|style,x,y,width,height,w,(HMENU)(intptr_t)id,GetModuleHandleW(nullptr),nullptr);SendMessageW(h,WM_SETFONT,(WPARAM)font,TRUE);return h;};
        control(L"STATIC",L"iPhone Camera",0,24,18,320,30,0);
        status=control(L"STATIC",receiver.getStatus().c_str(),0,24,55,900,60,0);
        quality=control(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_TABSTOP,24,122,430,170,10);
        for(auto label:{L"Качество · 3840×2160 / 30 FPS · 60 Мбит/с",L"1920×1080 / 30 FPS · 24 Мбит/с",L"1920×1080 / 60 FPS · 40 Мбит/с"})SendMessageW(quality,CB_ADDSTRING,0,(LPARAM)label);
        SendMessageW(quality,CB_SETCURSEL,0,0);start=control(L"BUTTON",L"Начать",WS_TABSTOP,478,121,145,36,11);stop=control(L"BUTTON",L"Остановить",WS_TABSTOP,640,121,160,36,12);EnableWindow(stop,FALSE);
        metrics=control(L"STATIC",L"Поток не запущен",0,24,170,900,60,0);
        control(L"STATIC",L"Откройте приложение на iPhone и держите его на экране. Телефон — горизонтально.",0,24,758,900,30,0);
        SetTimer(w,1,200,nullptr);
    }
    void paint(HDC dc){
        RECT client;GetClientRect(window,&client);RECT area{24,240,client.right-24,742};FillRect(dc,&area,(HBRUSH)GetStockObject(BLACK_BRUSH));
        std::vector<BYTE> nv12;Mode m;bool live;
        {std::lock_guard l(frames.mu);live=frames.connected&&GetTickCount64()-frames.tick<1000;m=frames.mode;if(live)nv12=frames.pixels;}
        if(!live||nv12.size()!=size_t(m.width)*m.height*3/2){SetTextColor(dc,RGB(190,190,190));SetBkMode(dc,TRANSPARENT);DrawTextW(dc,L"Ожидание изображения с iPhone",-1,&area,DT_CENTER|DT_VCENTER|DT_SINGLELINE);return;}
        // Preview only: resize and convert a small display copy; camera frames stay NV12.
        int width=std::min(960L,area.right-area.left),height=width*9/16;if(height>area.bottom-area.top){height=area.bottom-area.top;width=height*16/9;}
        width&=~1;height&=~1;std::vector<BYTE> rgb(size_t(width)*height*4);
        auto clamp=[](int v){return (BYTE)std::clamp(v,0,255);};
        for(int y=0;y<height;y++)for(int x=0;x<width;x++){
            uint32_t sx=uint64_t(x)*m.width/width,sy=uint64_t(y)*m.height/height;int Y=nv12[size_t(sy)*m.width+sx]-16;
            size_t uv=size_t(m.width)*m.height+size_t(sy/2)*m.width+(sx&~1u);int U=nv12[uv]-128,V=nv12[uv+1]-128;size_t i=(size_t(y)*width+x)*4;
            rgb[i]=clamp((298*Y+541*U+128)>>8);rgb[i+1]=clamp((298*Y-55*U-136*V+128)>>8);rgb[i+2]=clamp((298*Y+459*V+128)>>8);rgb[i+3]=255;
        }
        BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=width;info.bmiHeader.biHeight=-height;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
        SetDIBitsToDevice(dc,area.left+(area.right-area.left-width)/2,area.top+(area.bottom-area.top-height)/2,width,height,0,0,0,height,rgb.data(),&info,DIB_RGB_COLORS);
    }
    ~App(){receiver.stop();if(font)DeleteObject(font);}
};
LRESULT CALLBACK windowProc(HWND w,UINT message,WPARAM wp,LPARAM lp){
    App* app=(App*)GetWindowLongPtrW(w,GWLP_USERDATA);
    if(message==WM_NCCREATE){app=(App*)((CREATESTRUCTW*)lp)->lpCreateParams;SetWindowLongPtrW(w,GWLP_USERDATA,(LONG_PTR)app);}
    if(!app)return DefWindowProcW(w,message,wp,lp);
    switch(message){
        case WM_CREATE:app->make(w);return 0;
        case WM_COMMAND:if(LOWORD(wp)==11){app->receiver.start(app->selected());EnableWindow(app->quality,FALSE);EnableWindow(app->start,FALSE);EnableWindow(app->stop,TRUE);}else if(LOWORD(wp)==12){app->receiver.stop();SetWindowTextW(app->status,L"Передача остановлена");}return 0;
        case WM_TIMER:{bool active=app->receiver.active;EnableWindow(app->quality,!active);EnableWindow(app->start,!active);EnableWindow(app->stop,active);SetWindowTextW(app->status,app->receiver.getStatus().c_str());SetWindowTextW(app->metrics,app->receiver.getMetrics().c_str());RECT r{24,240,2000,742};InvalidateRect(w,&r,FALSE);return 0;}
        case WM_PAINT:{PAINTSTRUCT p;HDC dc=BeginPaint(w,&p);app->paint(dc);EndPaint(w,&p);return 0;}
        case WM_PRINTCLIENT:{RECT r;GetClientRect(w,&r);FillRect((HDC)wp,&r,(HBRUSH)(COLOR_WINDOW+1));app->paint((HDC)wp);return 0;}
        case WM_DESTROY:KillTimer(w,1);app->receiver.stop();PostQuitMessage(0);return 0;
    }return DefWindowProcW(w,message,wp,lp);
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    SetProcessDPIAware();HANDLE singleton=CreateMutexW(nullptr,TRUE,L"Local\\iPhoneCamera.194A4301");if(GetLastError()==ERROR_ALREADY_EXISTS){MessageBoxW(nullptr,L"iPhone Camera уже запущена",L"iPhone Camera",MB_OK);return 0;}
    WSADATA wsa;WSAStartup(MAKEWORD(2,2),&wsa);CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try{check(MFStartup(MF_VERSION),"Media Foundation");HMODULE mf=LoadLibraryW(L"mfsensorgroup.dll");if(!mf||!GetProcAddress(mf,"MFCreateVirtualCamera"))throw std::runtime_error("Для этой версии программы нужна Windows 11");if(mf)FreeLibrary(mf);
        {App app;WNDCLASSW cls{};cls.lpfnWndProc=windowProc;cls.hInstance=instance;cls.lpszClassName=L"iPhoneCameraWindow";cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);RegisterClassW(&cls);
         HWND window=CreateWindowW(cls.lpszClassName,L"iPhone Camera",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,1000,850,nullptr,nullptr,instance,&app);if(!window)throw std::runtime_error("Не удалось создать окно");ShowWindow(window,show);MSG message;while(GetMessageW(&message,nullptr,0,0)>0){TranslateMessage(&message);DispatchMessageW(&message);}}
        MFShutdown();
    }catch(const std::exception& e){MessageBoxW(nullptr,wide(e.what()).c_str(),L"iPhone Camera",MB_ICONERROR);}
    CoUninitialize();WSACleanup();if(singleton)CloseHandle(singleton);return 0;
}
