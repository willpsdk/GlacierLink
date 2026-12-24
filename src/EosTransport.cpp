#include "TestWire.h"
#include "EosRuntime.h"
#include "Transport.h"
#include "Pumped.h"
#include "GameWire.h"
#include "PrivateSettings.h"
#include "RoomBridge.h"
#include "FileLog.h"
#include "Version.h"
#include "LocalSteamShim.h"
#include <windows.h>
#include <bcrypt.h>
#include <eos_sdk.h>
#include <eos_connect.h>
#include <eos_lobby.h>
#include <eos_p2p.h>
#include <array>
#include <cstring>
#include <mutex>

namespace GL {
namespace {
constexpr char alphabet[]="ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static_assert(sizeof(alphabet)==33);
constexpr char socketName[]="GlacierLink1";
constexpr UINT64 kNoRoomMs=30000,kRefuseMs=2000;
constexpr unsigned mtu=EOS_P2P_MAX_PACKET_SIZE;
static_assert(mtu==1170);

bool runtime(const std::wstring& dir,std::string& error) {
    static bool ready=false;
    static std::mutex lock;
    std::lock_guard guard(lock);
    if(ready) return true;
    const bool another=GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll")!=nullptr;
    if(!LoadOwnEos(dir,error)) return false;
    EOS_InitializeOptions init{};
    init.ApiVersion=EOS_INITIALIZE_API_LATEST;
    init.ProductName="GlacierLink"; init.ProductVersion="1.0";
    auto r=EOS_Initialize(&init);
    if(r!=EOS_EResult::EOS_Success){error="EOS initialization failed";return false;}
    ready=true;
    FileLog("[GL-EOS] SDK initialized%s",another?" (next to the game's own)":"");
    return true;
}

struct Eos final : ITransport {
    EOS_HPlatform platform{};
    EOS_HConnect auth{};
    EOS_HLobby lobby{};
    EOS_HP2P net{};
    EOS_ProductUserId me{},peer{};
    EOS_P2P_SocketId sock{};
    EOS_NotificationId notify{};
    LinkState state=LinkState::Idle;
    bool publicMap=false,host=false,joined=false,closing=false;
    std::string code,id,status,own=GL_LAUNCHER,sought;
    UINT64 nextCheck{},started{},lastRx{},refused{};
    unsigned drops{};
    GameWire::Receiver gameRx[2];
    uint32_t gameSeq[2]{};
    bool routed=false;
    RoomBridge bridge;
    UINT64 nextName{};
    std::string peerName;
    std::wstring folder;
    std::unique_ptr<TestWire> wire;
    std::function<void(const uint8_t*,size_t)> later=[](const uint8_t* p,size_t n){GameWire::Bytes b(p,p+n);LocalGhost::EosDeliver(b);};
    ~Eos() override {Close();}
    LinkState State()const override{return state;}
    bool IsHost()const override{return host;}
    const char* Name()const override{return "EOS";}
    void OnLobby(std::function<void(const uint8_t*,size_t)> f)override{later=std::move(f);}
    std::string Describe()const override{
        return !publicMap && joined && host && !refused && (state==LinkState::Listening||state==LinkState::Connected) ? status+"     /     CODE  "+code : status;
    }
    bool ok(EOS_EResult result,const char* step){
        if(closing || state==LinkState::Failed) return false;
        bool good=result==EOS_EResult::EOS_Success;
        if(!good || strcmp(step,"Lobby details"))FileLog("[GL-EOS] %s result=%d",step,int(result));
        if(!good){state=LinkState::Failed;status=std::string(step)+" failed ("+std::to_string(int(result))+")";}
        return good;
    }
    bool AutoHostOrJoin(uint16_t,std::string& e)override{e="Choose Create or Join";return false;}
    bool Host(uint16_t,std::string& e)override{
        unsigned char random[6];
        if(BCryptGenRandom(nullptr,random,6,BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0){e="Room code unavailable";return false;}
        code.clear();
        for(auto b:random) code+=alphabet[b&31];
        return begin(true,e);
    }
    bool Join(const std::string& s,std::string& e)override{
        if(s.rfind("map:",0)==0){
            if(s.size()!=40){e="Select a map first";return false;}
            code=s.substr(4);publicMap=true;return begin(false,e);
        }
        code=s;
        for(char& c:code) if(c>='a'&&c<='z') c-=32;
        if(code.size()!=6||code.find_first_not_of(alphabet)!=std::string::npos){e="Invalid room code";return false;}
        return begin(false,e);
    }
    bool begin(bool owner,std::string& e){
        if(platform||wire){e="Close the active room first";return false;}
        host=owner;closing=false;nextCheck=lastRx=refused=0;sought=code+" "+own;drops=0;
        id.clear();
        wchar_t path[32768];
        auto count=GetModuleFileNameW(nullptr,path,32768);
        if(!count||count>=32768){e="Game path unavailable";return false;}
        std::wstring dir(path);
        dir.resize(dir.find_last_of(L'\\')+1);
        dir+=L"mods\\GlacierLink\\";
        folder=SecondGame::Mine()?dir+L"second\\":dir;
        if(TestWire::Wanted()){
            wire=std::make_unique<TestWire>();
            if(!wire->Open(owner)){wire.reset();e="The other game on this PC already has a room";return false;}
            FileLog("[GL-EOS] room with the other game on this PC, not over Epic");
            started=GetTickCount64();joined=true;state=owner?LinkState::Listening:LinkState::Connecting;status=owner?"Waiting for player":"Waiting for host";
            return true;
        }
        PrivateSettings settings;
        if(!settings.read()){e="Open Epic settings in the GlacierLink launcher.";return false;}
        auto& fields=settings.fields;
        if(!runtime(dir,e)){SecureZeroMemory(fields,sizeof fields);return false;}
        EOS_Platform_Options opts{};
        opts.ApiVersion=EOS_PLATFORM_OPTIONS_API_LATEST;
        opts.ProductId=fields[0];opts.SandboxId=fields[1];opts.DeploymentId=fields[2];
        opts.ClientCredentials.ClientId=fields[3];opts.ClientCredentials.ClientSecret=fields[4];
        opts.Flags=EOS_PF_DISABLE_OVERLAY;
        opts.TickBudgetInMilliseconds=2;
        platform=EOS_Platform_Create(&opts);
        SecureZeroMemory(fields,sizeof fields);
        if(!platform){e="EOS platform creation failed";return false;}
        auth=EOS_Platform_GetConnectInterface(platform);
        lobby=EOS_Platform_GetLobbyInterface(platform);
        net=EOS_Platform_GetP2PInterface(platform);
        if(!auth||!lobby||!net){e="Missing EOS interfaces";return false;}
        EOS_P2P_SetRelayControlOptions relay{EOS_P2P_SETRELAYCONTROL_API_LATEST,EOS_ERelayControl::EOS_RC_ForceRelays};
        if(EOS_P2P_SetRelayControl(net,&relay)!=EOS_EResult::EOS_Success){e="EOS relay unavailable";return false;}
        sock.ApiVersion=EOS_P2P_SOCKETID_API_LATEST;
        strcpy_s(sock.SocketName,socketName);
        started=GetTickCount64();state=LinkState::Connecting;status="Signing in";
        EOS_Connect_CreateDeviceIdOptions d{};
        d.ApiVersion=EOS_CONNECT_CREATEDEVICEID_API_LATEST;d.DeviceModel="Windows PC";
        EOS_Connect_CreateDeviceId(auth,&d,this,device);
        return true;
    }
    bool elsewhere()const{return host&&state==LinkState::Listening&&!there()&&TestWire::Wanted()==!wire;}
    void move(){
        FileLog("[GL-EOS] %s: the room moves %s",wire?"the second game is closed":"a second game is open on this PC",wire?"to Epic":"to this PC");
        Close();std::string e;
        if(!begin(true,e)){state=LinkState::Failed;status=e;}
    }
    static void EOS_CALL device(const EOS_Connect_CreateDeviceIdCallbackInfo* i){
        auto& s=*static_cast<Eos*>(i->ClientData);
        if(!s.ok(i->ResultCode==EOS_EResult::EOS_DuplicateNotAllowed?EOS_EResult::EOS_Success:i->ResultCode,"Device ID"))return;
        EOS_Connect_Credentials creds{};
        creds.ApiVersion=EOS_CONNECT_CREDENTIALS_API_LATEST;
        creds.Type=EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN;
        EOS_Connect_UserLoginInfo user{};
        user.ApiVersion=EOS_CONNECT_USERLOGININFO_API_LATEST;user.DisplayName="GlacierLink";
        EOS_Connect_LoginOptions login{};
        login.ApiVersion=EOS_CONNECT_LOGIN_API_LATEST;login.Credentials=&creds;login.UserLoginInfo=&user;
        EOS_Connect_Login(s.auth,&login,&s,logged);
    }
    static void EOS_CALL logged(const EOS_Connect_LoginCallbackInfo* i){
        auto& s=*static_cast<Eos*>(i->ClientData);
        if(!s.ok(i->ResultCode,"Connect login"))return;
        s.me=i->LocalUserId;
        EOS_P2P_AddNotifyPeerConnectionRequestOptions n{};
        n.ApiVersion=EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST;
        n.LocalUserId=s.me;n.SocketId=&s.sock;
        s.notify=EOS_P2P_AddNotifyPeerConnectionRequest(s.net,&n,&s,request);
        if(!s.notify){s.ok(EOS_EResult::EOS_UnexpectedError,"Peer notification");return;}
        if(s.host)s.create();
        else {s.status=s.publicMap?"Finding a game":"Joining room";s.find();}
    }
    void create(){
            auto& s=*this;
            s.host=true;
            s.status="Creating room";
            EOS_Lobby_CreateLobbyOptions o{};
            o.ApiVersion=EOS_LOBBY_CREATELOBBY_API_LATEST;o.LocalUserId=s.me;
            o.MaxLobbyMembers=2;o.BucketId="GlacierLink1";o.bDisableHostMigration=EOS_TRUE;
            o.PermissionLevel=EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;

            EOS_Lobby_CreateLobby(s.lobby,&o,&s,created);
    }
    EOS_HLobbySearch search{};
    EOS_Lobby_AttributeData attr() const {
        EOS_Lobby_AttributeData a{};
        a.ApiVersion=EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
        a.Key=publicMap?"GL_MAP_V2":"GL_ROOM_V1";a.Value.AsUtf8=publicMap?sought.c_str():code.c_str();
        a.ValueType=EOS_ELobbyAttributeType::EOS_AT_STRING;
        return a;
    }
    static void EOS_CALL created(const EOS_Lobby_CreateLobbyCallbackInfo* i){
        auto& s=*static_cast<Eos*>(i->ClientData);
        if(!s.ok(i->ResultCode,"Create lobby"))return;
        s.id=i->LobbyId;
        s.joined=true;
        EOS_Lobby_UpdateLobbyModificationOptions opt{EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST,s.me,s.id.c_str()};
        EOS_HLobbyModification mod{};
        if(!s.ok(EOS_Lobby_UpdateLobbyModification(s.lobby,&opt,&mod),"Prepare room"))return;
        auto data=s.attr();
        EOS_LobbyModification_AddAttributeOptions add{EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST,&data,EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC};
        if(s.ok(EOS_LobbyModification_AddAttribute(mod,&add),"Set code")){
            EOS_Lobby_UpdateLobbyOptions update{EOS_LOBBY_UPDATELOBBY_API_LATEST,mod};
            EOS_Lobby_UpdateLobby(s.lobby,&update,&s,published);
        }
        EOS_LobbyModification_Release(mod);
    }
    static void EOS_CALL published(const EOS_Lobby_UpdateLobbyCallbackInfo* i){
        auto& s=*static_cast<Eos*>(i->ClientData);
        if(s.ok(i->ResultCode,"Publish lobby")){s.state=LinkState::Listening;s.status="Waiting for player";}
    }
    void find(){
        EOS_Lobby_CreateLobbySearchOptions opt{EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST,2};
        if(!ok(EOS_Lobby_CreateLobbySearch(lobby,&opt,&search),"Room search"))return;
        auto data=attr();
        EOS_LobbySearch_SetParameterOptions query{EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST,&data,EOS_EComparisonOp::EOS_CO_EQUAL};
        if(!ok(EOS_LobbySearch_SetParameter(search,&query),"Code filter"))return;
        EOS_LobbySearch_FindOptions f{EOS_LOBBYSEARCH_FIND_API_LATEST,me};
        EOS_LobbySearch_Find(search,&f,this,found);
    }
    static void EOS_CALL found(const EOS_LobbySearch_FindCallbackInfo* i){
        auto& s=*static_cast<Eos*>(i->ClientData);
        if(!s.ok(i->ResultCode,"Find lobby"))return;
        EOS_LobbySearch_GetSearchResultCountOptions c{EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST};
        auto count=EOS_LobbySearch_GetSearchResultCount(s.search,&c);
        if(!count&&s.publicMap){s.create();return;}
        if(!s.publicMap&&count!=1){s.state=LinkState::Failed;s.status=count?"Duplicate code - recreate room":"Room unavailable";return;}
        EOS_LobbySearch_CopySearchResultByIndexOptions copy{EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST,0};
        EOS_HLobbyDetails detail{};
        if(!s.ok(EOS_LobbySearch_CopySearchResultByIndex(s.search,&copy,&detail),"Read room"))return;
        EOS_Lobby_JoinLobbyOptions o{};
        o.ApiVersion=EOS_LOBBY_JOINLOBBY_API_LATEST;o.LocalUserId=s.me;o.LobbyDetailsHandle=detail;
        EOS_Lobby_JoinLobby(s.lobby,&o,&s,entered);
        EOS_LobbyDetails_Release(detail);
    }
    static void EOS_CALL entered(const EOS_Lobby_JoinLobbyCallbackInfo* i){
        auto& s=*static_cast<Eos*>(i->ClientData);
        if(s.ok(i->ResultCode,"Join lobby")){s.id=i->LobbyId;s.joined=true;s.status="Waiting for host";}
    }
    static void EOS_CALL request(const EOS_P2P_OnIncomingConnectionRequestInfo* i){
        auto& s=*static_cast<Eos*>(i->ClientData);
        if(s.joined&&!s.closing&&s.peer&&s.peer==i->RemoteUserId)s.accept();
    }
    void accept(){
        EOS_P2P_AcceptConnectionOptions a{};
        a.ApiVersion=EOS_P2P_ACCEPTCONNECTION_API_LATEST;a.LocalUserId=me;a.RemoteUserId=peer;a.SocketId=&sock;
        ok(EOS_P2P_AcceptConnection(net,&a),"Accept peer");
    }
    void members(){
        EOS_Lobby_CopyLobbyDetailsHandleOptions o{};
        o.ApiVersion=EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST;o.LocalUserId=me;o.LobbyId=id.c_str();
        EOS_HLobbyDetails h{};
        if(!ok(EOS_Lobby_CopyLobbyDetailsHandle(lobby,&o,&h),"Lobby details"))return;
        EOS_LobbyDetails_GetMemberCountOptions count{EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST};
        EOS_LobbyDetails_GetLobbyOwnerOptions own{EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST};
        auto owner=EOS_LobbyDetails_GetLobbyOwner(h,&own);
        EOS_ProductUserId other{};
        if(EOS_LobbyDetails_GetMemberCount(h,&count)==2){
            for(unsigned index=0;index<2;index++){
                EOS_LobbyDetails_GetMemberByIndexOptions m{EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST,index};
                auto u=EOS_LobbyDetails_GetMemberByIndex(h,&m);
                if(u&&u!=me)other=u;
            }
        }
        EOS_LobbyDetails_Release(h);
        if(owner!=(host?me:other)||(peer&&peer!=other)){state=LinkState::Failed;status="Room closed";return;}
        if(other&&!peer){peer=other;accept();lastRx=GetTickCount64();}
    }

    bool sendRaw(const void* data,size_t len,unsigned char channel,bool reliable){
        if(wire)return len&&len<=mtu&&state!=LinkState::Failed&&wire->Send(data,len,channel,reliable);
        if(!peer||!len||len>mtu||state==LinkState::Failed)return false;
        EOS_P2P_SendPacketOptions o{};
        o.ApiVersion=EOS_P2P_SENDPACKET_API_LATEST;o.LocalUserId=me;o.RemoteUserId=peer;o.SocketId=&sock;
        o.Channel=channel;o.Data=data;o.DataLengthBytes=uint32_t(len);
        o.Reliability=reliable?EOS_EPacketReliability::EOS_PR_ReliableOrdered:EOS_EPacketReliability::EOS_PR_UnreliableUnordered;
        o.bAllowDelayedDelivery=EOS_TRUE;
        auto r=EOS_P2P_SendPacket(net,&o);
        if(r!=EOS_EResult::EOS_Success&&((drops++%256)==0))FileLog("[GL-EOS] send result=%d drops=%u",int(r),drops);
        return r==EOS_EResult::EOS_Success;
    }
    void beacon(bool reliable){const std::string s="GL2 "+own;sendRaw(s.data(),s.size(),1,reliable);}
    void refuse(const std::string& why,const std::string& other,UINT64 now){
        FileLog("[GL-EOS] room refused: this launcher %s, the other player's %s",own.c_str(),other.empty()?"2.10 or older":other.c_str());
        refused=now;status=why;beacon(true);
    }
    bool there()const{return wire?wire->Connected():peer!=nullptr;}
    bool take(uint8_t* buf,uint32_t& n,uint8_t& ch){
        if(wire)return wire->Receive(buf,mtu,n,ch);
        EOS_P2P_ReceivePacketOptions o{};
        o.ApiVersion=EOS_P2P_RECEIVEPACKET_API_LATEST;o.LocalUserId=me;o.MaxDataSizeBytes=mtu;
        for(;;){
            EOS_ProductUserId from{};EOS_P2P_SocketId sid{};
            if(EOS_P2P_ReceivePacket(net,&o,&from,&sid,&ch,buf,&n)!=EOS_EResult::EOS_Success)return false;
            if(from==peer&&!strncmp(sid.SocketName,socketName,sizeof sid.SocketName))return true;
        }
    }
    void Send(const void* data,size_t len,bool reliable)override{
        if(state==LinkState::Connected)sendRaw(data,len,0,reliable);
    }
    void Poll(const std::function<void(const uint8_t*,size_t)>& deliver)override{
        if(!platform&&!wire)return;
        if(state==LinkState::Failed){
            if(routed){bridge.stop();LocalGhost::EosRoute(false,false);routed=false;}
            return;
        }
        if(wire)wire->Pump();else EOS_Platform_Tick(platform);
        auto now=GetTickCount64();
        if(refused){if(now-refused>kRefuseMs)state=LinkState::Failed;return;}
        if(((!joined||(host&&state==LinkState::Connecting))&&now-started>45000)||(lastRx&&now-lastRx>60000)){
            state=LinkState::Failed;status="Connection timed out";return;
        }
        if(!joined||state==LinkState::Failed||(host&&state==LinkState::Connecting))return;
        if(now>=nextCheck){
            nextCheck=now+1000;
            if(elsewhere()){move();return;}
            if(wire&&!host&&!there()&&now-started>kNoRoomMs){state=LinkState::Failed;status="No room in the other game on this PC";return;}
            if(!wire)members();else if(wire->Lost()){state=LinkState::Failed;status="Room closed";return;}
            if(there())beacon(false);
        }
        if(!there()||state==LinkState::Failed)return;
        for(unsigned j=0;j<512;j++){
            uint8_t buf[mtu],ch{};uint32_t n{};
            if(!take(buf,n,ch))break;
            std::string other;
            if(ch==1&&Version::Read((const char*)buf,n,other)){
                lastRx=now;
                if(state!=LinkState::Connected){
                    if(const auto why=Version::Problem(other,own);!why.empty()){refuse(why,other,now);return;}
                    if(!bridge.start(folder,host)){state=LinkState::Failed;status="Cannot create local match records";return;}
                    LocalGhost::EosRoute(true,host);routed=true;
                    state=LinkState::Connected;status="Connected";FileLog("[GL-EOS] handshake complete");}
            }else if(ch==4&&state==LinkState::Connected){
                bridge.receive(buf,n);
            }else if(ch==5&&state==LinkState::Connected){
                auto name=LocalGhost::CleanName(std::string((const char*)buf,n));
                if(!name.empty()&&name!=peerName){peerName=name;bridge.name(name);LocalGhost::SetPeerName(name);FileLog("[GL-EOS] the other player's name arrived");}
            }else if((ch==2||ch==3)&&state==LinkState::Connected){
                auto bytes=gameRx[ch-2].receive(buf,n,now);
                if(!bytes.empty()&&!LocalGhost::EosFast(bytes))later(bytes.data(),bytes.size());
            }else if(ch==0&&state==LinkState::Connected){lastRx=now;deliver(buf,n);}
        }
        if(state==LinkState::Connected){
            if(now>=nextName){
                nextName=now+3000;
                auto name=LocalGhost::CleanName(LocalGhost::OwnName());
                if(!name.empty())sendRaw(name.data(),name.size(),5,true);
            }
            bridge.tick(now,[this](const std::string& value){return sendRaw(value.data(),value.size(),4,true);});
            sendGame();
        }
    }
    void sendGame(){
            GameWire::Message msg;
            for(int j=0;j<128&&LocalGhost::EosTake(msg);++j){
                unsigned lane=msg.reliable?1:0;
                bool sent=GameWire::split(msg.bytes,++gameSeq[lane],[&](const uint8_t* p,size_t size){
                    return sendRaw(p,size,uint8_t(2+lane),msg.reliable);
                });
                if(!sent&&msg.reliable){status="Reliable game send failed";state=LinkState::Failed;break;}
            }
    }
    void Flush()override{
        if((!platform&&!wire)||state!=LinkState::Connected)return;
        sendGame();if(wire)wire->Pump();else EOS_Platform_Tick(platform);
    }
    void Close()override{
        if(routed){bridge.stop();LocalGhost::EosRoute(false,false);routed=false;}
        if(wire){wire.reset();joined=false;state=LinkState::Idle;status.clear();}
        if(!platform)return;
        closing=true;
        if(search){EOS_LobbySearch_Release(search);search=nullptr;}
        if(notify)EOS_P2P_RemoveNotifyPeerConnectionRequest(net,notify);
        if(peer){
            EOS_P2P_CloseConnectionOptions c{};
            c.ApiVersion=EOS_P2P_CLOSECONNECTION_API_LATEST;c.LocalUserId=me;c.RemoteUserId=peer;c.SocketId=&sock;
            EOS_P2P_CloseConnection(net,&c);
        }
        if(joined){
            EOS_Lobby_LeaveLobbyOptions l{};
            l.ApiVersion=EOS_LOBBY_LEAVELOBBY_API_LATEST;l.LocalUserId=me;l.LobbyId=id.c_str();
            EOS_Lobby_LeaveLobby(lobby,&l,nullptr,[](const EOS_Lobby_LeaveLobbyCallbackInfo*){});
            EOS_Platform_Tick(platform);
        }
        EOS_Platform_Release(platform);
        platform=nullptr;notify=0;joined=false;peer=me=nullptr;state=LinkState::Idle;status.clear();
    }
};
}
std::unique_ptr<ITransport> CreateEosTransport(){return std::make_unique<Pumped>(std::make_unique<Eos>());}
}
