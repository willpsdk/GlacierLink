#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <string>
#include <array>
#include "MapSelectData.inc"

namespace GL::LocalGhost { std::string GetGlDest(); }
namespace GL {
class RoomBridge {
    std::wstring root;
    std::string token,local,offer,ack,done,used;
    bool owner{};
    ULONGLONG next{},offered{};
    static bool fresh(HANDLE h){
        FILETIME written,now;
        if(!GetFileTime(h,nullptr,nullptr,&written))return false;
        GetSystemTimeAsFileTime(&now);
        auto ticks=[](const FILETIME& t){return (ULONGLONG(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
        return ticks(now)<ticks(written)+5*10000000ull;
    }
    bool write(const wchar_t* name,const std::string& s){
        auto file=root+name,tmp=file+L".tmp";
        HANDLE h=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h==INVALID_HANDLE_VALUE)return false;
        DWORD size{};
        bool ok=WriteFile(h,s.data(),DWORD(s.size()),&size,nullptr)&&size==s.size();
        CloseHandle(h);
        return ok&&MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING);
    }
    static bool guid(const std::string& s){
        if(s.size()!=36)return false;
        for(unsigned i=0;i<36;i++){
            if(i==8||i==13||i==18||i==23){if(s[i]!='-')return false;}
            else if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return false;
        }
        return true;
    }
    static bool valid(const std::string& s){
        if(s.size()!=129||s[36]!=' '||s[73]!=' '||s[92]!=' '||
           !guid(s.substr(0,36))||!guid(s.substr(37,36))||!guid(s.substr(93)))return false;
        const auto number=s.substr(74,18);
        if(number.find_first_not_of("0123456789")!=std::string::npos)return false;
        auto lobby=strtoull(number.c_str(),nullptr,10);
        if((lobby>>20)!=(0x0184000047100000ull>>20)||!(lobby&15)||(lobby&15)>8)return false;
        for(auto& dest:MapSelectData::kDests)
            if(s.substr(93)==dest.Id&&(s.substr(37,36)==dest.PresetId||
                ((s.compare(37,9,"ca110001-")==0||s.compare(37,9,"fa110001-")==0)&&s.substr(45,28)==std::string(dest.PresetId).substr(8))||
                s.substr(37,36)=="834aee81-d25b-4732-98bb-68017dca78b3"||s.substr(37,36)==MapSelectData::kRandomPresetId))return true;
        return false;
    }
public:
    bool start(const std::wstring& dir,bool host){
        root=dir+L"gl-eos-";owner=host;
        unsigned char b[16];
        if(BCryptGenRandom(nullptr,b,16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)return false;
        constexpr char hex[]="0123456789abcdef";
        for(auto v:b){token+=hex[v>>4];token+=hex[v&15];}
        return write(L"active",token+(owner?" H":" J"));
    }
    void stop(){
        if(token.empty())return;
        DeleteFileW((root+L"active").c_str());
        DeleteFileW((root+L"result").c_str());
        DeleteFileW((root+L"ticket").c_str());
        DeleteFileW((root+L"peer").c_str());
        *this=RoomBridge{};
    }
    void name(const std::string& s){if(!token.empty())write(L"peer",s);}
    void receive(const uint8_t* p,size_t n){
        std::string s((const char*)p,n);
        if(!valid(s))return;
        if(owner){if(s==offer)ack=s;}
        else if(s!=used){offer=s;offered=0;}
    }
    template<class Send> void tick(ULONGLONG now,Send send){
        if(now<next)return;
        next=now+750;
        if(!offered)offered=now;
        if(!write(L"active",token+(owner?" H":" J")))return;
        auto h=CreateFileW((root+L"ticket").c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h==INVALID_HANDLE_VALUE)return;
        char buf[256];DWORD n{};bool ok=fresh(h)&&ReadFile(h,buf,sizeof buf,&n,nullptr)!=0;CloseHandle(h);
        if(!ok||n!=125)return;
        std::string s(buf,n);
        if(s.substr(0,33)!=token+" "||s[69]!=' '||s[106]!=' '||!guid(s.substr(33,36))||
            s.substr(107).find_first_not_of("0123456789")!=std::string::npos)return;
        local=s.substr(33,36);
        if(local==done)return;
        if(s.compare(70,9,"fa110001-")!=0&&(!owner||s.compare(70,9,"ca110001-")!=0)&&s.substr(70,36)!=(owner?"834aee81-d25b-4732-98bb-68017dca78b3":"6c207ed1-45f9-4279-a3dd-a1f058691e29"))return;
        if(owner){
            std::string proposed=s.substr(33)+" "+LocalGhost::GetGlDest();
            if(!valid(proposed))return;
            offer=proposed;
            if(ack!=offer){send(offer);return;}
        }else{
            if(!valid(offer)||now>offered+5000)return;
            if(s.compare(70,9,"fa110001-")==0 && offer.substr(37,36)!=s.substr(70,36))return;
            if(!send(offer))return;
        }
        std::string result=offer;
        if(!owner){
            auto own=strtoull(s.c_str()+107,nullptr,10);
            auto host=strtoull(offer.c_str()+74,nullptr,10);
            result.replace(74,18,std::to_string((host&~15ull)|((own&15)==1?2:1)));
        }
        if(write(L"result",token+" "+local+" "+result)){done=local;used=offer;offer.clear();ack.clear();}
    }
};
}
