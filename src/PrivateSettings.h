#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <string>
#pragma comment(lib, "crypt32.lib")
namespace GL {
struct PrivateSettings {
    char fields[5][512]{};
    ~PrivateSettings(){ SecureZeroMemory(fields,sizeof fields); }
    bool read(){
        wchar_t base[32768];
        auto len=GetEnvironmentVariableW(L"LOCALAPPDATA",base,32768);
        if(!len||len>=32768)return false;
        auto path=std::wstring(base)+L"\\GlacierLink\\eos.dat";
        HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(f==INVALID_HANDLE_VALUE)return false;
        BYTE encrypted[8192]{};DWORD n{};
        auto ok=ReadFile(f,encrypted,sizeof encrypted,&n,nullptr);
        CloseHandle(f);
        if(!ok||!n||n>=sizeof encrypted)return false;
        DATA_BLOB in{n,encrypted},out{};
        if(!CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out))return false;
        int field=0,pos=0;
        bool valid=true;
        for(DWORD i=0;i<out.cbData;++i){
            auto c=out.pbData[i];
            if(c=='\n'){
                if(!pos||field==4){valid=false;break;}
                ++field;pos=0;
            }else if(c<33||c>126||pos>=511){valid=false;break;}
            else fields[field][pos++]=char(c);
        }
        SecureZeroMemory(out.pbData,out.cbData);
        LocalFree(out.pbData);
        return valid&&field==4&&pos>0;
    }
};
}
