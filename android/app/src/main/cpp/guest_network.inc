// Winsock 2 (ws2_32.dll, imported by ordinal) on Android BSD sockets, for EA
// Nation online play. Host sockets are always non-blocking; a guest blocking
// call waits in short poll slices with the machine released so other guest
// threads keep running and cancellation stays immediate.
//
// gethostbyname also carries the community-server redirect (what the PC
// "eanationhub.asi" mod does): any *.ea.com name resolves onlineServer instead.
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <thread>

std::string onlineServer="nfsu2.xyz";
namespace net {
constexpr uint32_t socketError=0xffffffffu,invalidSocket=0xffffffffu;
constexpr uint32_t wsaEinval=10022,wsaEwouldblock=10035,wsaEnotsock=10038,wsaEfault=10014,wsaEmsgsize=10040,
    wsaEtimedout=10060,wsaEafnosupport=10047,wsaNotinitialised=10093,wsaHostNotFound=11001,wsaNoData=11004;
constexpr char localHostName[]="nfsu2-android";
// icmp: a Windows raw ICMP socket (ping) on an unprivileged Linux ping socket; see icmpReceive.
struct Socket{int fd;bool guestNonBlocking=false,connecting=false,icmp=false;uint16_t icmpId=0;uint32_t recvTimeout=0,sendTimeout=0;std::set<std::string> peersLogged;
    struct Counter{uint32_t sentPackets=0,sentBytes=0,receivedPackets=0,receivedBytes=0;};
    std::map<std::string,Counter> traffic;std::chrono::steady_clock::time_point nextSummary{};
    int vnet=0;};  // nfsu2.xyz: the virtual socket (vnet::socks), 0 = a host socket
std::map<uint32_t,Socket> sockets;
uint32_t nextHandle=0x1000,startups=0,hostent=0;

uint32_t wsaError(int error){
    switch(error){
    case EAGAIN:case EINPROGRESS:return wsaEwouldblock;
    case EINTR:return 10004;case EBADF:case ENOTSOCK:return wsaEnotsock;case EACCES:return 10013;case EFAULT:return wsaEfault;
    case EINVAL:return wsaEinval;case EMFILE:case ENFILE:return 10024;case EALREADY:return 10037;case EDESTADDRREQ:return 10039;
    case EMSGSIZE:return wsaEmsgsize;case EPROTOTYPE:return 10041;case ENOPROTOOPT:return 10042;case EPROTONOSUPPORT:return 10043;
    case EOPNOTSUPP:return 10045;case EAFNOSUPPORT:return wsaEafnosupport;case EADDRINUSE:return 10048;case EADDRNOTAVAIL:return 10049;
    case ENETDOWN:return 10050;case ENETUNREACH:return 10051;case ENETRESET:return 10052;case ECONNABORTED:return 10053;
    case ECONNRESET:case EPIPE:return 10054;case ENOBUFS:case ENOMEM:return 10055;case EISCONN:return 10056;case ENOTCONN:return 10057;
    case ESHUTDOWN:return 10058;case ETIMEDOUT:return wsaEtimedout;case ECONNREFUSED:return 10061;case EHOSTDOWN:return 10064;
    case EHOSTUNREACH:return 10065;
    default:
        NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: host errno %d (%s) reported as WSAENETDOWN",error,std::strerror(error));
        return 10050;
    }
}
// Runs f with the guest machine released (blocking host calls: DNS, poll).
template<class F> auto released(F f){
    if(!machineLease||!machineLease->owns_lock())throw GuestStop("Guest scheduler ownership missing");
    State saved;saved.save();machineLease->unlock();
    auto result=f();int error=errno;
    machineLease->lock();saved.load();errno=error;
    return result;
}
Socket* find(uint32_t handle){auto found=sockets.find(handle);return found==sockets.end()?nullptr:&found->second;}
// Waits until fd reports one of events; timeout in ms, 0 = forever. False on timeout.
bool wait(int fd,short events,uint32_t timeout){
    WaitScope scope(events&POLLOUT?"socket send/connect":"socket recv/accept",uint32_t(fd));
    auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout);
    for(;;){
        checkGuestProgress();
        int slice=50;
        if(timeout){
            auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
            if(left<=0)return false;
            slice=int(std::min<long long>(left,50));
        }
        pollfd entry{fd,events,0};
        int ready=released([&]{return ::poll(&entry,1,slice);});
        if(ready!=0)return true;  // ready, or a poll error the retried call will report
    }
}
// One socket call with Windows blocking semantics over a non-blocking fd.
template<class Op> ssize_t blocking(Socket& socket,short events,uint32_t timeout,Op op){
    int fd=socket.fd;bool nonBlocking=socket.guestNonBlocking;
    for(;;){
        ssize_t result=op(fd);
        if(result>=0||(errno!=EAGAIN&&errno!=EWOULDBLOCK)||nonBlocking)return result;
        if(!wait(fd,events,timeout)){errno=ETIMEDOUT;return -1;}
    }
}
uint32_t fail(uint32_t error){lastError=error;return socketError;}
uint32_t failErrno(){return fail(wsaError(errno));}
socklen_t guestAddress(uint32_t address,uint32_t length,sockaddr_storage& out){
    if(!address||int32_t(length)<16||length>sizeof out)return 0;
    std::memset(&out,0,sizeof out);std::memcpy(&out,ptr(address,length),length);  // SOCKADDR_IN matches sockaddr_in
    return socklen_t(length);
}
bool storeAddress(uint32_t address,uint32_t lengthPointer,const sockaddr_storage& value,socklen_t length){
    if(!address)return true;
    if(!lengthPointer)return false;
    uint32_t capacity=read32(lengthPointer);
    if(int32_t(capacity)<int32_t(length))return false;
    std::memcpy(ptr(address,length),&value,length);write32(lengthPointer,length);return true;
}
uint32_t newHandle(int fd,bool nonBlocking){
    uint32_t handle=nextHandle;nextHandle+=4;
    sockets[handle]=Socket{fd,nonBlocking};return handle;
}
uint16_t checksum(const uint8_t* data,size_t length){
    uint32_t sum=0;
    for(size_t i=0;i+1<length;i+=2)sum+=uint32_t(data[i])<<8|data[i+1];
    if(length&1)sum+=uint32_t(data[length-1])<<8;
    while(sum>>16)sum=(sum&0xffff)+(sum>>16);
    return uint16_t(~sum);
}
// The kernel's ping socket swaps the echo identifier for its own and returns the
// ICMP message alone; Windows raw sockets return the IPv4 header too. Restore the
// guest's identifier and prepend a header so the guest parses the reply as on PC.
std::vector<uint8_t> icmpPacket(const Socket& socket,std::vector<uint8_t> message,const sockaddr_in& peer){
    if(message.size()>=8&&(message[0]==0||message[0]==8)){
        message[4]=uint8_t(socket.icmpId>>8);message[5]=uint8_t(socket.icmpId);
        message[2]=message[3]=0;uint16_t sum=checksum(message.data(),message.size());message[2]=uint8_t(sum>>8);message[3]=uint8_t(sum);
    }
    std::vector<uint8_t> packet(20+message.size());
    uint16_t total=uint16_t(packet.size());
    packet[0]=0x45;packet[2]=uint8_t(total>>8);packet[3]=uint8_t(total);packet[8]=64;packet[9]=1;
    std::memcpy(&packet[12],&peer.sin_addr,4);
    sockaddr_in local{};socklen_t length=sizeof local;
    if(::getsockname(socket.fd,reinterpret_cast<sockaddr*>(&local),&length)==0)std::memcpy(&packet[16],&local.sin_addr,4);
    uint16_t sum=checksum(packet.data(),20);packet[10]=uint8_t(sum>>8);packet[11]=uint8_t(sum);
    std::memcpy(&packet[20],message.data(),message.size());
    return packet;
}
void noteIcmpSend(Socket& socket,const void* data,uint32_t length){
    auto* bytes=static_cast<const uint8_t*>(data);
    if(socket.icmp&&length>=8)socket.icmpId=uint16_t(bytes[4]<<8|bytes[5]);
}
// EA Nation stream diagnostics: each TCP message is {char cmd[4]; uint32 sub;
// uint32 length (big-endian, header included); "KEY=value\n"...}. Logs the
// command and its text with password fields masked; an end of stream and a hard
// error are always logged. Diagnostic builds only (NFS_DIAGNOSTICS).
#ifndef NFS_DIAGNOSTICS
void noteStream(uint32_t,const char*,const void*,ssize_t){}
#else
unsigned streamLines=0;
void noteStream(uint32_t handle,const char* direction,const void* data,ssize_t bytes){
    if(bytes==0){NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: %08x %s: the server closed the connection",handle,direction);return;}
    if(bytes<0){int error=errno;if(error!=EAGAIN&&error!=EWOULDBLOCK)NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: %08x %s failed: %s",handle,direction,std::strerror(error));errno=error;return;}
    if(streamLines>=400)return;
    ++streamLines;
    auto* p=static_cast<const uint8_t*>(data);
    std::string text;
    for(ssize_t i=0;i<bytes&&text.size()<240;++i){
        uint8_t c=p[i];
        text+= c=='\n'?'|':c>=32&&c<127?char(c):'.';
    }
    for(const char* key:{"PASS=","PWD=","PASSWORD="}){
        for(size_t at=0;(at=text.find(key,at))!=std::string::npos;){
            size_t from=at+std::strlen(key),to=text.find('|',from);if(to==std::string::npos)to=text.size();
            text.replace(from,to-from,"***");at=from+3;
        }
    }
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: %08x %s %d B: %s",handle,direction,int(bytes),text.c_str());
}
#endif
// Peer-to-peer diagnostics: the first datagrams of each socket and every hard error.
std::string describe(const sockaddr_storage& address){
    if(address.ss_family!=AF_INET)return "?";
    auto* in=reinterpret_cast<const sockaddr_in*>(&address);char text[INET_ADDRSTRLEN]{};inet_ntop(AF_INET,&in->sin_addr,text,sizeof text);
    return std::string(text)+":"+std::to_string(ntohs(in->sin_port));
}
// Logs each peer address a socket talks to the first time it appears (up to 32 per socket).
void notePeer(Socket& socket,const char* direction,const std::string& peer,ssize_t bytes){
    if(socket.peersLogged.size()>=32||!socket.peersLogged.insert(std::string(direction)+peer).second)return;
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: %s %s (primer paquete, %d bytes)",direction,peer.c_str(),int(bytes));
}
// Per-peer datagram counters, summarized every 5 s while a socket is active.
void count(uint32_t handle,Socket& socket,const std::string& peer,bool sent,ssize_t bytes){
    if(bytes<0)return;
    auto& counter=socket.traffic[peer];
    if(sent){++counter.sentPackets;counter.sentBytes+=uint32_t(bytes);}else{++counter.receivedPackets;counter.receivedBytes+=uint32_t(bytes);}
    auto now=std::chrono::steady_clock::now();
    if(now<socket.nextSummary)return;
    socket.nextSummary=now+std::chrono::seconds(5);
    for(auto& [address,value]:socket.traffic)
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: trafico %08x %s envia %u paq/%u B, recibe %u paq/%u B",handle,address.c_str(),value.sentPackets,value.sentBytes,value.receivedPackets,value.receivedBytes);
    socket.traffic.clear();
}
bool hardError(ssize_t result){return result<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK;}
bool localName(const std::string& name){return name==localHostName||name=="localhost";}
std::vector<in_addr> interfaceAddresses(bool includeLoopback){
    std::vector<in_addr> found;ifaddrs* list=nullptr;
    if(getifaddrs(&list)==0){
        for(auto* entry=list;entry;entry=entry->ifa_next)
            if(entry->ifa_addr&&entry->ifa_addr->sa_family==AF_INET&&(entry->ifa_flags&IFF_UP)&&(includeLoopback||!(entry->ifa_flags&IFF_LOOPBACK)))
                found.push_back(reinterpret_cast<sockaddr_in*>(entry->ifa_addr)->sin_addr);
        freeifaddrs(list);
    }
    if(found.empty()){in_addr loopback{};loopback.s_addr=htonl(INADDR_LOOPBACK);found.push_back(loopback);}
    return found;
}
bool endsWith(const std::string& value,const std::string& suffix){
    return value.size()>=suffix.size()&&value.compare(value.size()-suffix.size(),suffix.size(),suffix)==0;
}
}  // namespace net

// ---- nfsu2.xyz: the game's online mode on the server's virtual LAN switch --------------------------------------
// nfsu2.xyz (the upstream web port's server) hosts its EA Nation stand-in at 10.77.0.1 on a virtual LAN that only its
// WebSocket switch reaches (wss://nfsu2.xyz/lan, RoamLink.java, shared with free roam). While the online server is
// nfsu2.xyz every guest socket is virtual, as in the web port (runtime/web/net_lan.c): a socketpair whose guest end is
// Socket::fd, so the blocking, select and recv code above works unchanged; its bridge end is the switch's side.
//   TCP: SYN -> SYNACK | RST, then DATA in order, FIN, RST; the WebSocket is reliable and ordered, so nothing is
//        retransmitted. The pump thread reads what the guest wrote (DATA frames, EOF -> FIN) and writes what came in.
//   UDP: sendto builds a frame at once; a datagram that came in sits in the bridge as [ip 4][port 2 BE][payload].
//   ICMP: a raw socket's echo goes out as is; replies come back with an IPv4 header, as on Windows; echo requests to
//        us are answered here.
// Frames: [kind, 0, 0, 0, src u32, dst u32, sport u16, dport u16] big-endian, then [op, ttl, 0, 0, conn id u32 LE].
extern "C" {
uint32_t nfs_xyz_vip(void);
uint32_t nfs_xyz_mask(void);
int nfs_xyz_send_frame(uint8_t* frame,int len);
void nfs_xyz_online_want(int on);
void nfs_vnet_frame(const uint8_t* frame,int len);
void nfs_vnet_link(uint32_t vip);
}
namespace vnet {
constexpr uint8_t kindUdp=3,kindTcp=4,kindIcmp=5;
constexpr uint8_t udpData=0,tcpSyn=1,tcpSynAck=2,tcpRst=3,tcpData=4,tcpFin=5;
constexpr int frameHeader=16,lanHeader=8,maxData=1472-lanHeader,dgramHeader=6;
constexpr uint32_t onlineHost=0x0A4D0001u;  // 10.77.0.1
enum State{Idle,SynSent,Established,Refused,TimedOut,Reset};
struct VSock{
    int kind=0;  // SOCK_STREAM, SOCK_DGRAM, or 3 for raw ICMP
    int bridge=-1;
    uint16_t port=0;bool bound=false;
    State state=Idle;uint32_t rip=0;uint16_t rport=0;uint32_t cid=0;uint64_t deadline=0;
    bool finOut=false,rxFin=false,shutOut=false,guestClosed=false;std::string in;
    bool hasPeer=false;uint32_t peerIp=0;uint16_t peerPort=0;  // UDP connect
};
std::mutex mu;
std::map<int,VSock> socks;
int nextId=1,wakeFd=-1;
bool active=false;  // the online server is nfsu2.xyz (fixed at the first WSAStartup)
std::thread pump;
struct Stats{uint64_t tcpOut=0,tcpIn=0,bytesOut=0,bytesIn=0,udpOut=0,udpIn=0,udpNoPort=0,refused=0,timedOut=0,resets=0,full=0,offline=0;}stats;

uint64_t nowUs(){return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
void put32(uint8_t* p,uint32_t v){p[0]=uint8_t(v>>24);p[1]=uint8_t(v>>16);p[2]=uint8_t(v>>8);p[3]=uint8_t(v);}
uint32_t get32(const uint8_t* p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
std::string ipText(uint32_t ip){char b[16];std::snprintf(b,sizeof b,"%u.%u.%u.%u",ip>>24,(ip>>16)&255u,(ip>>8)&255u,ip&255u);return b;}
void wake(){if(wakeFd>=0){uint64_t one=1;(void)!::write(wakeFd,&one,sizeof one);}}
bool broadcast(uint32_t ip){uint32_t mask=nfs_xyz_mask(),vip=nfs_xyz_vip();return ip==0xffffffffu||(mask&&vip&&ip==((vip&mask)|~mask));}
bool local(uint32_t ip){return (ip>>24)==127||(ip&&ip==nfs_xyz_vip());}
// One frame to the switch; waits up to waitMs while the writer's queue is full. False when it did not go.
bool send(uint8_t kind,uint32_t dst,uint16_t sport,uint16_t dport,uint8_t op,uint32_t cid,const void* data,size_t n,int waitMs){
    uint8_t f[frameHeader+lanHeader+maxData];
    if(n>size_t(maxData))return false;
    f[0]=kind;f[1]=f[2]=f[3]=0;put32(f+4,0);put32(f+8,dst);
    f[12]=uint8_t(sport>>8);f[13]=uint8_t(sport);f[14]=uint8_t(dport>>8);f[15]=uint8_t(dport);
    f[16]=op;f[17]=64;f[18]=f[19]=0;f[20]=uint8_t(cid);f[21]=uint8_t(cid>>8);f[22]=uint8_t(cid>>16);f[23]=uint8_t(cid>>24);
    if(n)std::memcpy(f+frameHeader+lanHeader,data,n);
    for(int waited=0;;waited+=2){
        int r=nfs_xyz_send_frame(f,int(frameHeader+lanHeader+n));
        if(r==1)return true;
        if(r<0){++stats.offline;return false;}
        if(waited>=waitMs){++stats.full;return false;}
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
// A datagram into a bridge: [ip][port][payload]; dropped when the guest has not read the last ones.
void deliver(VSock& v,uint32_t ip,uint16_t port,const uint8_t* p,size_t n){
    if(v.bridge<0)return;
    std::vector<uint8_t> d(dgramHeader+n);put32(d.data(),ip);d[4]=uint8_t(port>>8);d[5]=uint8_t(port);
    if(n)std::memcpy(d.data()+dgramHeader,p,n);
    ::send(v.bridge,d.data(),d.size(),MSG_DONTWAIT|MSG_NOSIGNAL);
}
// UDP to this host itself (its own address, loopback, or a broadcast it hears too); false when nobody took it.
bool deliverLocal(uint32_t src,uint16_t sport,uint16_t dport,const uint8_t* p,size_t n,bool all){
    bool any=false;
    for(auto& [id,v]:socks)if(v.kind==SOCK_DGRAM&&v.bound&&v.port==dport){deliver(v,src,sport,p,n);any=true;if(!all)break;}
    return any;
}
void closeBridge(VSock& v){if(v.bridge>=0){::shutdown(v.bridge,SHUT_RDWR);::close(v.bridge);v.bridge=-1;}}
void resetConn(VSock& v,const char* why){
    if(v.state==SynSent)v.state=TimedOut;else if(v.state==Established)v.state=Reset;else return;
    ++stats.resets;v.in.clear();closeBridge(v);
    NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock nfsu2.xyz: tcp %s:%u reset (%s)",ipText(v.rip).c_str(),v.rport,why);
}
uint16_t ephemeral(int kind){
    for(;;){
        uint32_t r;arc4random_buf(&r,sizeof r);uint16_t p=uint16_t(49152u+r%(65535u-49152u));
        bool used=false;for(auto& [id,v]:socks)if(v.kind==kind&&v.bound&&v.port==p)used=true;
        if(!used)return p;
    }
}
// The pump: stream bytes the guest wrote go out as DATA (EOF as FIN), bytes that came in go to the guest.
void pumpMain(){
    std::vector<pollfd> polls;std::vector<int> ids;
    for(;;){
        polls.assign(1,pollfd{wakeFd,POLLIN,0});ids.assign(1,0);
        {
            std::lock_guard<std::mutex> lock(mu);
            uint64_t now=nowUs();
            for(auto& [id,v]:socks){
                if(v.kind!=SOCK_STREAM||v.bridge<0)continue;
                if(v.state==SynSent&&now>v.deadline){++stats.timedOut;resetConn(v,"no answer to the connect");continue;}
                if(v.state!=SynSent&&v.state!=Established)continue;
                short events=short((v.finOut||v.state!=Established?0:POLLIN)|(v.in.empty()?0:POLLOUT));
                if(events){polls.push_back({v.bridge,events,0});ids.push_back(id);}
            }
        }
        ::poll(polls.data(),nfds_t(polls.size()),100);
        if(polls[0].revents&POLLIN){uint64_t v;(void)!::read(wakeFd,&v,sizeof v);}
        std::lock_guard<std::mutex> lock(mu);
        for(size_t i=1;i<polls.size();++i){
            auto found=socks.find(ids[i]);if(found==socks.end())continue;
            VSock& v=found->second;short got=polls[i].revents;
            if(v.bridge!=polls[i].fd||v.state!=Established)continue;
            if((got&(POLLOUT|POLLERR|POLLHUP))&&!v.in.empty()){
                ssize_t n=::send(v.bridge,v.in.data(),v.in.size(),MSG_DONTWAIT|MSG_NOSIGNAL);
                if(n>0)v.in.erase(0,size_t(n));
                else if(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK)v.in.clear();
            }
            if(v.rxFin&&v.in.empty()&&!v.shutOut){::shutdown(v.bridge,SHUT_WR);v.shutOut=true;}
            if((got&(POLLIN|POLLHUP|POLLERR))&&!v.finOut){
                uint8_t buffer[maxData];
                ssize_t n=::recv(v.bridge,buffer,sizeof buffer,MSG_DONTWAIT);
                if(n>0){
                    if(send(kindTcp,v.rip,v.port,v.rport,tcpData,v.cid,buffer,size_t(n),2000)){++stats.tcpOut;stats.bytesOut+=uint64_t(n);}
                    else resetConn(v,"the switch link is down or behind");
                }else if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK)){
                    send(kindTcp,v.rip,v.port,v.rport,n==0?tcpFin:tcpRst,v.cid,nullptr,0,2000);v.finOut=true;
                }
            }
        }
        for(auto it=socks.begin();it!=socks.end();){
            VSock& v=it->second;
            if(v.guestClosed&&(v.finOut||v.state!=Established)){closeBridge(v);it=socks.erase(it);}else ++it;
        }
    }
}
int create(int kind,int& guestFd){
    int pair[2];
    if(::socketpair(AF_UNIX,(kind==SOCK_STREAM?SOCK_STREAM:SOCK_DGRAM)|SOCK_NONBLOCK|SOCK_CLOEXEC,0,pair))return 0;
    int size=256*1024;::setsockopt(pair[1],SOL_SOCKET,SO_SNDBUF,&size,sizeof size);::setsockopt(pair[0],SOL_SOCKET,SO_RCVBUF,&size,sizeof size);
    std::lock_guard<std::mutex> lock(mu);
    if(wakeFd<0){wakeFd=::eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC);pump=std::thread(pumpMain);pump.detach();}
    int id=nextId++;VSock& v=socks[id];v.kind=kind;v.bridge=pair[1];guestFd=pair[0];
    return id;
}
void closed(int id){
    std::lock_guard<std::mutex> lock(mu);
    auto found=socks.find(id);if(found==socks.end())return;
    VSock& v=found->second;
    if(v.kind==SOCK_STREAM&&v.state==Established&&v.bridge>=0&&!v.finOut){v.guestClosed=true;wake();return;}  // the pump sends what is left, then FIN
    closeBridge(v);socks.erase(found);
}
bool isDatagram(int id){std::lock_guard<std::mutex> lock(mu);auto f=socks.find(id);return f!=socks.end()&&f->second.kind!=SOCK_STREAM;}
bool isStream(int id){std::lock_guard<std::mutex> lock(mu);auto f=socks.find(id);return f!=socks.end()&&f->second.kind==SOCK_STREAM;}
uint32_t bind(int id,uint16_t port){
    std::lock_guard<std::mutex> lock(mu);
    auto found=socks.find(id);if(found==socks.end())return net::wsaEnotsock;
    VSock& v=found->second;
    if(v.bound)return net::wsaEinval;
    v.port=port?port:ephemeral(v.kind);v.bound=true;return 0;
}
uint16_t localPort(int id){std::lock_guard<std::mutex> lock(mu);auto f=socks.find(id);return f==socks.end()?0:f->second.port;}
// The guest's view of a connect in progress: 0 connected, a WSA error, or -1 still waiting.
int64_t connectResult(int id){
    std::lock_guard<std::mutex> lock(mu);
    auto f=socks.find(id);if(f==socks.end())return 10038;
    switch(f->second.state){
    case SynSent:return -1;case Established:return 0;case Refused:return 10061;case TimedOut:return net::wsaEtimedout;
    default:return 10054;
    }
}
// connect: TCP sends a SYN (the result comes later: connectResult); UDP just sets the default destination.
uint32_t connect(int id,uint32_t ip,uint16_t port){
    std::lock_guard<std::mutex> lock(mu);
    auto found=socks.find(id);if(found==socks.end())return net::wsaEnotsock;
    VSock& v=found->second;
    if(v.kind!=SOCK_STREAM){v.hasPeer=ip!=0;v.peerIp=ip;v.peerPort=port;if(!v.bound){v.port=ephemeral(v.kind);v.bound=true;}return 0;}
    if(v.state!=Idle)return v.state==SynSent?10037u:10056u;  // WSAEALREADY, WSAEISCONN
    if(local(ip)){++stats.refused;v.state=Refused;return 10061;}  // nothing listens on this host
    if(!nfs_xyz_vip()){v.state=TimedOut;return 10051;}  // WSAENETUNREACH: not on the switch
    if(!v.bound){v.port=ephemeral(SOCK_STREAM);v.bound=true;}
    arc4random_buf(&v.cid,sizeof v.cid);
    v.rip=ip;v.rport=port;v.state=SynSent;v.deadline=nowUs()+8000000;
    if(!send(kindTcp,ip,v.port,port,tcpSyn,v.cid,nullptr,0,200)){v.state=TimedOut;return 10051;}
    wake();
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock nfsu2.xyz: tcp :%u -> %s:%u",v.port,ipText(ip).c_str(),port);
    return 0;
}
// UDP or ICMP out; ip 0 = the connected peer. The payload's size, or a negative WSA error.
int64_t sendTo(int id,uint32_t ip,uint16_t port,bool haveAddress,const uint8_t* p,size_t n){
    std::lock_guard<std::mutex> lock(mu);
    auto found=socks.find(id);if(found==socks.end())return -int64_t(net::wsaEnotsock);
    VSock& v=found->second;
    if(!haveAddress){if(!v.hasPeer)return -10057;ip=v.peerIp;port=v.peerPort;}  // WSAENOTCONN
    if(n>size_t(maxData))return -int64_t(net::wsaEmsgsize);
    if(v.kind==3){  // raw ICMP: the guest wrote the ICMP message itself
        if(n<8)return -int64_t(net::wsaEinval);
        if(!send(kindIcmp,ip,0,0,0,0,p,n,50))return -10065;  // WSAEHOSTUNREACH
        return int64_t(n);
    }
    if(!v.bound){v.port=ephemeral(SOCK_DGRAM);v.bound=true;}
    uint32_t vip=nfs_xyz_vip();
    if(broadcast(ip)){
        deliverLocal(vip,v.port,port,p,n,true);  // Windows hears its own broadcasts
        if(vip&&send(kindUdp,0xffffffffu,v.port,port,udpData,0,p,n,20))++stats.udpOut;
        return int64_t(n);
    }
    if(local(ip)){deliverLocal(vip?vip:ip,v.port,port,p,n,false);return int64_t(n);}
    if(!vip)return -10051;
    if(send(kindUdp,ip,v.port,port,udpData,0,p,n,20))++stats.udpOut;  // a full queue loses the datagram, as a network would
    return int64_t(n);
}
bool peer(int id,uint32_t& ip,uint16_t& port){
    std::lock_guard<std::mutex> lock(mu);
    auto f=socks.find(id);if(f==socks.end())return false;
    if(f->second.kind==SOCK_STREAM){if(f->second.state!=Established)return false;ip=f->second.rip;port=f->second.rport;return true;}
    if(!f->second.hasPeer)return false;ip=f->second.peerIp;port=f->second.peerPort;return true;
}
// Waits (machine released) until the switch gave us an address; false after timeoutMs.
bool waitLink(uint32_t timeoutMs){
    auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeoutMs);
    WaitScope scope("nfsu2.xyz link",timeoutMs);
    while(!nfs_xyz_vip()){
        if(std::chrono::steady_clock::now()>=deadline)return false;
        checkGuestProgress();
        net::released([]{std::this_thread::sleep_for(std::chrono::milliseconds(50));return 0;});
    }
    return true;
}
void report(){
    std::lock_guard<std::mutex> lock(mu);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock nfsu2.xyz: tcp frames out %llu in %llu, bytes out %llu in %llu, refused %llu, timed out %llu, resets %llu; udp out %llu in %llu, no port %llu; queue full %llu, offline %llu",
        (unsigned long long)stats.tcpOut,(unsigned long long)stats.tcpIn,(unsigned long long)stats.bytesOut,(unsigned long long)stats.bytesIn,
        (unsigned long long)stats.refused,(unsigned long long)stats.timedOut,(unsigned long long)stats.resets,(unsigned long long)stats.udpOut,
        (unsigned long long)stats.udpIn,(unsigned long long)stats.udpNoPort,(unsigned long long)stats.full,(unsigned long long)stats.offline);
}
}  // namespace vnet

// A frame from the switch (RoamLink's reader thread).
extern "C" void nfs_vnet_frame(const uint8_t* f,int len){
    using namespace vnet;
    if(len<frameHeader+lanHeader)return;
    uint8_t kind=f[0];uint32_t src=get32(f+4),dst=get32(f+8),vip=nfs_xyz_vip();
    uint16_t sport=uint16_t(f[12]<<8|f[13]),dport=uint16_t(f[14]<<8|f[15]);
    uint8_t op=f[16];uint32_t cid=uint32_t(f[20])|uint32_t(f[21])<<8|uint32_t(f[22])<<16|uint32_t(f[23])<<24;
    const uint8_t* p=f+frameHeader+lanHeader;size_t n=size_t(len-frameHeader-lanHeader);
    bool all=broadcast(dst);
    if(!vip||(!all&&dst!=vip)||src==vip)return;
    std::lock_guard<std::mutex> lock(mu);
    if(kind==kindUdp){
        if(op!=udpData)return;  // "port unreachable": the guest's next datagram finds out the same way
        ++stats.udpIn;
        if(!deliverLocal(src,sport,dport,p,n,all))++stats.udpNoPort;
        return;
    }
    if(kind==kindIcmp){
        if(n<8)return;
        if(p[0]==8&&!all){  // echo request: answered by this host
            std::vector<uint8_t> reply(p,p+n);reply[0]=0;reply[2]=reply[3]=0;
            uint16_t sum=net::checksum(reply.data(),reply.size());reply[2]=uint8_t(sum>>8);reply[3]=uint8_t(sum);
            send(kindIcmp,src,0,0,0,0,reply.data(),reply.size(),0);
        }
        std::vector<uint8_t> packet(20+n);  // raw sockets see the IPv4 header too
        packet[0]=0x45;packet[2]=uint8_t(packet.size()>>8);packet[3]=uint8_t(packet.size());packet[8]=64;packet[9]=1;
        put32(&packet[12],src);put32(&packet[16],vip);
        uint16_t sum=net::checksum(packet.data(),20);packet[10]=uint8_t(sum>>8);packet[11]=uint8_t(sum);
        std::memcpy(&packet[20],p,n);
        for(auto& [id,v]:socks)if(v.kind==3)deliver(v,src,0,packet.data(),packet.size());
        return;
    }
    if(kind!=kindTcp||all)return;
    VSock* conn=nullptr;
    for(auto& [id,v]:socks)if(v.kind==SOCK_STREAM&&v.rip==src&&v.rport==sport&&v.port==dport&&v.cid==cid&&v.state!=Idle){conn=&v;break;}
    switch(op){
    case tcpSyn:
        if(!conn)send(kindTcp,src,dport,sport,tcpRst,cid,nullptr,0,0);  // nothing listens here
        break;
    case tcpSynAck:
        if(conn&&conn->state==SynSent){conn->state=Established;++stats.tcpIn;wake();
            NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock nfsu2.xyz: tcp :%u -> %s:%u connected",conn->port,ipText(src).c_str(),sport);}
        break;
    case tcpRst:
        if(conn){
            if(conn->state==SynSent){conn->state=Refused;++stats.refused;closeBridge(*conn);
                NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock nfsu2.xyz: tcp %s:%u refused",ipText(src).c_str(),sport);}
            else resetConn(*conn,"the other side reset it");
        }
        break;
    case tcpData:
        if(!conn||conn->state!=Established||conn->rxFin)break;
        ++stats.tcpIn;stats.bytesIn+=n;
        if(conn->in.empty()&&conn->bridge>=0){
            ssize_t sent=::send(conn->bridge,p,n,MSG_DONTWAIT|MSG_NOSIGNAL);
            if(sent>0){p+=sent;n-=size_t(sent);}
        }
        if(n){
            if(conn->in.size()+n>(16u<<20)){resetConn(*conn,"16 MB unread");send(kindTcp,src,dport,sport,tcpRst,cid,nullptr,0,0);break;}
            conn->in.append(reinterpret_cast<const char*>(p),n);wake();
        }
        break;
    case tcpFin:
        if(conn&&conn->state==Established){
            conn->rxFin=true;
            if(conn->in.empty()&&conn->bridge>=0&&!conn->shutOut){::shutdown(conn->bridge,SHUT_WR);conn->shutOut=true;}
        }
        break;
    }
}
// The switch link came up (our address) or went down (0): a stream whose frames were lost meanwhile is no use.
extern "C" void nfs_vnet_link(uint32_t vip){
    if(vip)return;
    std::lock_guard<std::mutex> lock(vnet::mu);
    for(auto& [id,v]:vnet::socks)if(v.kind==SOCK_STREAM)vnet::resetConn(v,"the nfsu2.xyz link dropped");
}

// WSAStartup(version, WSADATA*): returns the error directly.
void wsaStartup(){
    uint32_t requested=arg(0)&0xffff,data=arg(1);
    if(!data){ret(net::wsaEfault,2);return;}
    std::memset(ptr(data,400),0,400);
    uint16_t version=uint16_t((requested&0xff)>=2?0x0202:requested),high=0x0202;
    std::memcpy(ptr(data,2),&version,2);std::memcpy(ptr(data+2,2),&high,2);
    std::strcpy(static_cast<char*>(ptr(data+4,32)),"WinSock 2.0 (Android)");
    std::strcpy(static_cast<char*>(ptr(data+261,8)),"Running");
    uint16_t maxSockets=1024,maxDatagram=65467;std::memcpy(ptr(data+390,2),&maxSockets,2);std::memcpy(ptr(data+392,2),&maxDatagram,2);
    ++net::startups;
    vnet::active=lower(onlineServer)=="nfsu2.xyz";
    if(vnet::active){
        nfs_xyz_online_want(1);  // RoamLink opens the switch link
        // The lobby host "*pcnfs05.ea.com" (SPEED2.EXE 1.2, LobbyConnect 0x588630): the '*' asks DirtySock for SSL on
        // port 20921, which nfsu2.xyz does not speak; without it the link is plain TCP to its redirector on 20920
        // (upstream runtime/winsock.c online_patch). Guest data at run time, the file is never touched.
        static const char secure[16]="*pcnfs05.ea.com",plain[16]="pcnfs05.ea.com";
        auto* host=static_cast<char*>(ptr(0x7FBDBCu,16));
        if(!std::memcmp(host,secure,16)){std::memcpy(host,plain,16);NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: lobby host without SSL: plain TCP to pcnfs05.ea.com:20920 (nfsu2.xyz)");}
        else if(std::memcmp(host,plain,16))NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: the lobby host at 0x7FBDBC is not \"*pcnfs05.ea.com\": another game version?");
    }
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: WSAStartup %04x; EA Nation hosts resolve via %s%s",requested,onlineServer.c_str(),vnet::active?" (virtual LAN)":"");
    ret(0,2);
}
void wsaCleanup(){
    if(!net::startups){lastError=net::wsaNotinitialised;ret(net::socketError,0);return;}
    if(!--net::startups){
        for(auto& entry:net::sockets){::close(entry.second.fd);if(entry.second.vnet)vnet::closed(entry.second.vnet);}
        net::sockets.clear();
        if(vnet::active){vnet::report();nfs_xyz_online_want(0);}
    }
    ret(0,0);
}
void wsaGetLastError(){ret(lastError,0);}
void wsaSetLastError(){lastError=arg(0);ret(0,1);}
void socketCreate(){
    uint32_t family=arg(0),type=arg(1),protocol=arg(2);
    if(vnet::active&&family==AF_INET&&(type==SOCK_STREAM||type==SOCK_DGRAM||(type==3&&protocol==1))){
        int fd=-1,id=vnet::create(type==3?3:int(type),fd);
        if(!id){lastError=net::wsaError(errno);ret(net::invalidSocket,3);return;}
        uint32_t handle=net::newHandle(fd,false);net::sockets[handle].vnet=id;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: socket %08x %s on nfsu2.xyz from %08x",handle,type==SOCK_STREAM?"TCP":type==SOCK_DGRAM?"UDP":"ICMP",read32(g_esp));
        ret(handle,3);return;
    }
    if(family==AF_INET&&type==3&&protocol==1){  // SOCK_RAW + IPPROTO_ICMP: ping
        int fd=::socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,IPPROTO_ICMP);
        if(fd<0){
            NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: ping ICMP no permitido por Android: %s",std::strerror(errno));
            lastError=10013;ret(net::invalidSocket,3);return;  // WSAEACCES, as for a non-admin raw socket on Windows
        }
        uint32_t handle=net::newHandle(fd,false);net::sockets[handle].icmp=true;
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: socket %08x ICMP (ping)",handle);
        ret(handle,3);return;
    }
    if(family!=AF_INET||(type!=SOCK_STREAM&&type!=SOCK_DGRAM))
        NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: socket(af=%u,type=%u,protocol=%u) no soportado desde %08x",family,type,protocol,read32(g_esp));
    if(family!=AF_INET){lastError=net::wsaEafnosupport;ret(net::invalidSocket,3);return;}
    if(type!=SOCK_STREAM&&type!=SOCK_DGRAM){lastError=10044;ret(net::invalidSocket,3);return;}  // WSAESOCKTNOSUPPORT
    int fd=::socket(AF_INET,int(type)|SOCK_NONBLOCK|SOCK_CLOEXEC,int(protocol));
    if(fd<0){
        NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: socket(af=%u,type=%u,protocol=%u) fallo: %s",family,type,protocol,std::strerror(errno));
        lastError=net::wsaError(errno);ret(net::invalidSocket,3);return;
    }
    uint32_t handle=net::newHandle(fd,false);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: socket %08x %s from %08x",handle,type==SOCK_STREAM?"TCP":"UDP",read32(g_esp));
    ret(handle,3);
}
void socketClose(){
    auto found=net::sockets.find(arg(0));
    if(found==net::sockets.end()){ret(net::fail(net::wsaEnotsock),1);return;}
    ::close(found->second.fd);if(found->second.vnet)vnet::closed(found->second.vnet);net::sockets.erase(found);ret(0,1);
}
void socketBind(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),3);return;}
    sockaddr_storage address;socklen_t length=net::guestAddress(arg(1),arg(2),address);
    if(!length){ret(net::fail(net::wsaEfault),3);return;}
    if(socket->vnet){
        uint32_t error=vnet::bind(socket->vnet,ntohs(reinterpret_cast<sockaddr_in*>(&address)->sin_port));
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: bind %08x nfsu2.xyz :%u%s",arg(0),vnet::localPort(socket->vnet),error?" fallo":"");
        ret(error?net::fail(error):0,3);return;
    }
    // A raw ICMP socket ignores the port; on a ping socket it is the echo id and low ones need privileges.
    if(socket->icmp&&address.ss_family==AF_INET)reinterpret_cast<sockaddr_in*>(&address)->sin_port=0;
    int status=::bind(socket->fd,reinterpret_cast<sockaddr*>(&address),length);int error=errno;
    NFS_RUNTIME_LOG(status?ANDROID_LOG_WARN:ANDROID_LOG_INFO,"NFSU2","Winsock: bind %08x %s%s%s",arg(0),net::describe(address).c_str(),status?" fallo: ":"",status?std::strerror(error):"");
    errno=error;ret(status?net::failErrno():0,3);
}
void socketListen(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),2);return;}
    if(socket->vnet){  // nothing reaches a listener on nfsu2.xyz (its SYNs are refused): the online mode needs none
        NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: listen %08x on nfsu2.xyz (port %u) from %08x: incoming connections are refused",arg(0),vnet::localPort(socket->vnet),read32(g_esp));
        ret(0,2);return;
    }
    ret(::listen(socket->fd,int(arg(1)))?net::failErrno():0,2);
}
void socketAccept(){
    uint32_t handle=arg(0),address=arg(1),lengthPointer=arg(2);
    auto* socket=net::find(handle);if(!socket){lastError=net::wsaEnotsock;ret(net::invalidSocket,3);return;}
    if(socket->vnet){lastError=socket->guestNonBlocking?net::wsaEwouldblock:10045u;ret(net::invalidSocket,3);return;}
    sockaddr_storage peer{};socklen_t length=sizeof peer;
    int fd=int(net::blocking(*socket,POLLIN,0,[&](int listener){length=sizeof peer;return ssize_t(::accept4(listener,reinterpret_cast<sockaddr*>(&peer),&length,SOCK_NONBLOCK|SOCK_CLOEXEC));}));
    if(fd<0){lastError=net::wsaError(errno);ret(net::invalidSocket,3);return;}
    if(!net::storeAddress(address,lengthPointer,peer,std::min<socklen_t>(length,16))){::close(fd);lastError=net::wsaEfault;ret(net::invalidSocket,3);return;}
    bool inherit=net::find(handle)?net::find(handle)->guestNonBlocking:false;
    ret(net::newHandle(fd,inherit),3);
}
void socketConnect(){
    uint32_t handle=arg(0);
    auto* socket=net::find(handle);if(!socket){ret(net::fail(net::wsaEnotsock),3);return;}
    sockaddr_storage address;socklen_t length=net::guestAddress(arg(1),arg(2),address);
    if(!length){ret(net::fail(net::wsaEfault),3);return;}
    auto* in=reinterpret_cast<sockaddr_in*>(&address);char text[INET_ADDRSTRLEN]{};inet_ntop(AF_INET,&in->sin_addr,text,sizeof text);
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: connect %08x to %s:%u",handle,text,ntohs(in->sin_port));
    if(socket->vnet){
        int id=socket->vnet;bool stream=vnet::isStream(id),nonBlocking=socket->guestNonBlocking;
        uint32_t error=vnet::connect(id,ntohl(in->sin_addr.s_addr),ntohs(in->sin_port));
        if(error||!stream){ret(error?net::fail(error):0,3);return;}
        if(nonBlocking){socket->connecting=true;ret(net::fail(net::wsaEwouldblock),3);return;}
        int64_t result;
        {
            WaitScope scope("nfsu2.xyz connect",handle);
            while((result=vnet::connectResult(id))<0){
                checkGuestProgress();
                net::released([]{std::this_thread::sleep_for(std::chrono::milliseconds(10));return 0;});
            }
        }
        ret(result?net::fail(uint32_t(result)):0,3);return;
    }
    if(::connect(socket->fd,reinterpret_cast<sockaddr*>(&address),length)==0){ret(0,3);return;}
    if(errno!=EINPROGRESS){ret(net::failErrno(),3);return;}
    if(socket->guestNonBlocking){socket->connecting=true;ret(net::fail(net::wsaEwouldblock),3);return;}
    int fd=socket->fd;net::wait(fd,POLLOUT,0);
    int error=0;socklen_t size=sizeof error;
    if(::getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&size))error=errno;
    ret(error?net::fail(net::wsaError(error)):0,3);
}
void socketShutdown(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),2);return;}
#ifdef NFS_DIAGNOSTICS
    NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: shutdown %08x how=%u from %08x",arg(0),arg(1),read32(g_esp));
#endif
    ret(::shutdown(socket->fd,int(arg(1)))?net::failErrno():0,2);
}
void socketSend(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),4);return;}
    uint32_t buffer=arg(1),length=arg(2),flags=arg(3);
    const void* data=length?ptr(buffer,length):nullptr;
    if(socket->vnet&&vnet::isDatagram(socket->vnet)){
        int64_t sent=vnet::sendTo(socket->vnet,0,0,false,static_cast<const uint8_t*>(data),length);
        ret(sent<0?net::fail(uint32_t(-sent)):uint32_t(sent),4);return;
    }
    net::noteIcmpSend(*socket,data,length);
    ssize_t sent=net::blocking(*socket,POLLOUT,socket->sendTimeout,[&](int fd){return ::send(fd,data,length,int(flags&7)|MSG_NOSIGNAL);});
    if(length)net::noteStream(arg(0),"send",data,sent);
    ret(sent<0?net::failErrno():uint32_t(sent),4);
}
void socketSendTo(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),6);return;}
    uint32_t buffer=arg(1),length=arg(2),flags=arg(3);
    sockaddr_storage address;socklen_t addressLength=0;
    if(arg(4)){addressLength=net::guestAddress(arg(4),arg(5),address);if(!addressLength){ret(net::fail(net::wsaEfault),6);return;}}
    const void* data=length?ptr(buffer,length):nullptr;
    if(socket->vnet){
        if(!vnet::isDatagram(socket->vnet)){addressLength=0;}  // a stream ignores the address, as on Windows
        else{
            auto* to=reinterpret_cast<sockaddr_in*>(&address);
            int64_t sent=vnet::sendTo(socket->vnet,addressLength?ntohl(to->sin_addr.s_addr):0,addressLength?ntohs(to->sin_port):0,addressLength!=0,static_cast<const uint8_t*>(data),length);
            if(sent>=0&&addressLength){net::notePeer(*socket,"envia a",net::describe(address),sent);net::count(arg(0),*socket,net::describe(address),true,sent);}
            ret(sent<0?net::fail(uint32_t(-sent)):uint32_t(sent),6);return;
        }
    }
    net::noteIcmpSend(*socket,data,length);
    ssize_t sent=net::blocking(*socket,POLLOUT,socket->sendTimeout,[&](int fd){
        return ::sendto(fd,data,length,int(flags&7)|MSG_NOSIGNAL,addressLength?reinterpret_cast<sockaddr*>(&address):nullptr,addressLength);});
    socket=net::find(arg(0));  // the call may have waited with the machine released
    if(socket){
        int error=errno;
        if(net::hardError(sent))NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: sendto %08x -> %s fallo: %s",arg(0),addressLength?net::describe(address).c_str():"(conectado)",std::strerror(error));
        else if(sent>=0&&addressLength){net::notePeer(*socket,"envia a",net::describe(address),sent);net::count(arg(0),*socket,net::describe(address),true,sent);}
        errno=error;
    }
    ret(sent<0?net::failErrno():uint32_t(sent),6);
}
void socketRecvFrom();
void socketRecv(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),4);return;}
    uint32_t buffer=arg(1),length=arg(2),flags=arg(3);
    if(socket->icmp||(socket->vnet&&vnet::isDatagram(socket->vnet))){  // recv == recvfrom without the source address
        uint32_t returnAddress=read32(g_esp),handle=arg(0);
        g_esp-=8;write32(g_esp,returnAddress);write32(g_esp+4,handle);write32(g_esp+8,buffer);write32(g_esp+12,length);write32(g_esp+16,flags);
        write32(g_esp+20,0);write32(g_esp+24,0);socketRecvFrom();return;
    }
    void* data=length?ptr(buffer,length):nullptr;
    ssize_t received=net::blocking(*socket,POLLIN,socket->recvTimeout,[&](int fd){return ::recv(fd,data,length,int(flags&3));});
    if(length)net::noteStream(arg(0),"recv",data,received);
    ret(received<0?net::failErrno():uint32_t(received),4);
}
void socketRecvFrom(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),6);return;}
    uint32_t buffer=arg(1),length=arg(2),flags=arg(3),address=arg(4),lengthPointer=arg(5);
    void* data=length?ptr(buffer,length):nullptr;
    sockaddr_storage peer{};socklen_t peerLength=sizeof peer;
    if(socket->vnet){  // a datagram in the bridge: [ip 4][port 2][payload]
        std::vector<uint8_t> datagram(size_t(length)+vnet::dgramHeader);
        ssize_t received=net::blocking(*socket,POLLIN,socket->recvTimeout,[&](int fd){return ::recv(fd,datagram.data(),datagram.size(),int(flags&2)|MSG_TRUNC);});
        if(received<0){ret(net::failErrno(),6);return;}
        if(received<vnet::dgramHeader){ret(net::fail(10054),6);return;}
        sockaddr_in from{};from.sin_family=AF_INET;from.sin_addr.s_addr=htonl(vnet::get32(datagram.data()));from.sin_port=htons(uint16_t(datagram[4]<<8|datagram[5]));
        size_t size=size_t(received)-vnet::dgramHeader;
        if(length)std::memcpy(data,datagram.data()+vnet::dgramHeader,std::min<size_t>(length,size));
        sockaddr_storage stored{};std::memcpy(&stored,&from,sizeof from);
        if(auto* current=net::find(arg(0))){net::notePeer(*current,"recibe de",net::describe(stored),ssize_t(size));net::count(arg(0),*current,net::describe(stored),false,ssize_t(size));}
        if(!net::storeAddress(address,lengthPointer,stored,16)){ret(net::fail(net::wsaEfault),6);return;}
        if(size>length){ret(net::fail(net::wsaEmsgsize),6);return;}
        ret(uint32_t(size),6);return;
    }
    if(socket->icmp){
        std::vector<uint8_t> message(65536);
        ssize_t received=net::blocking(*socket,POLLIN,socket->recvTimeout,[&](int fd){
            peerLength=sizeof peer;return ::recvfrom(fd,message.data(),message.size(),int(flags&2),reinterpret_cast<sockaddr*>(&peer),&peerLength);});
        if(received<0){ret(net::failErrno(),6);return;}
        message.resize(size_t(received));
        if(auto* current=net::find(arg(0))){net::notePeer(*current,"ping: respuesta de",net::describe(peer),received);net::count(arg(0),*current,net::describe(peer),false,received);}
        auto packet=net::icmpPacket(*net::find(arg(0)),std::move(message),*reinterpret_cast<sockaddr_in*>(&peer));
        if(peerLength&&!net::storeAddress(address,lengthPointer,peer,std::min<socklen_t>(peerLength,16))){ret(net::fail(net::wsaEfault),6);return;}
        if(length)std::memcpy(data,packet.data(),std::min<size_t>(length,packet.size()));
        if(packet.size()>length){ret(net::fail(net::wsaEmsgsize),6);return;}
        ret(uint32_t(packet.size()),6);return;
    }
    // MSG_TRUNC reports the full datagram size: Windows fails a short buffer with WSAEMSGSIZE.
    ssize_t received=net::blocking(*socket,POLLIN,socket->recvTimeout,[&](int fd){
        peerLength=sizeof peer;return ::recvfrom(fd,data,length,int(flags&3)|MSG_TRUNC,reinterpret_cast<sockaddr*>(&peer),&peerLength);});
    if(net::hardError(received)){int error=errno;NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: recvfrom %08x fallo: %s",arg(0),std::strerror(error));errno=error;}
    if(received<0){ret(net::failErrno(),6);return;}
    socket=net::find(arg(0));
    if(socket&&peerLength){net::notePeer(*socket,"recibe de",net::describe(peer),received);net::count(arg(0),*socket,net::describe(peer),false,received);}
    if(peerLength&&!net::storeAddress(address,lengthPointer,peer,std::min<socklen_t>(peerLength,16))){ret(net::fail(net::wsaEfault),6);return;}
    if(uint32_t(received)>length){ret(net::fail(net::wsaEmsgsize),6);return;}
    ret(uint32_t(received),6);
}
void socketName(bool peer){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),3);return;}
    sockaddr_storage address{};socklen_t length=sizeof address;
    if(socket->vnet){
        sockaddr_in in{};in.sin_family=AF_INET;uint32_t ip=0;uint16_t port=0;
        if(peer){if(!vnet::peer(socket->vnet,ip,port)){ret(net::fail(10057),3);return;}}
        else{ip=nfs_xyz_vip();port=vnet::localPort(socket->vnet);}
        in.sin_addr.s_addr=htonl(ip);in.sin_port=htons(port);std::memcpy(&address,&in,sizeof in);
        ret(net::storeAddress(arg(1),arg(2),address,16)?0:net::fail(net::wsaEfault),3);return;
    }
    int status=peer ? ::getpeername(socket->fd,reinterpret_cast<sockaddr*>(&address),&length) : ::getsockname(socket->fd,reinterpret_cast<sockaddr*>(&address),&length);
    if(status){ret(net::failErrno(),3);return;}
    ret(net::storeAddress(arg(1),arg(2),address,std::min<socklen_t>(length,16))?0:net::fail(net::wsaEfault),3);
}
void socketPeerName(){socketName(true);}
void socketLocalName(){socketName(false);}
void socketIoctl(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),3);return;}
    uint32_t command=arg(1),value=arg(2);
    if(!value){ret(net::fail(net::wsaEfault),3);return;}
    switch(command){
    case 0x8004667eu:socket->guestNonBlocking=read32(value)!=0;ret(0,3);return;  // FIONBIO
    case 0x4004667fu:{int pending=0;if(::ioctl(socket->fd,FIONREAD,&pending)){ret(net::failErrno(),3);return;}if(socket->vnet&&pending>0&&vnet::isDatagram(socket->vnet))pending=std::max(0,pending-vnet::dgramHeader);write32(value,uint32_t(pending));ret(0,3);return;}  // FIONREAD
    default:throw GuestStop("ioctlsocket comando pendiente: "+hex(command)+" desde "+hex(g_cur_func));
    }
}
void socketOption(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),5);return;}
    uint32_t level=arg(1),name=arg(2),value=arg(3),length=arg(4);
    if(!value||int32_t(length)<1){ret(net::fail(net::wsaEfault),5);return;}
    auto integer=[&]{return length>=4?int(read32(value)):int(*static_cast<uint8_t*>(ptr(value,1)));};
    auto set=[&](int hostLevel,int hostName,int option){return ::setsockopt(socket->fd,hostLevel,hostName,&option,sizeof option)?net::failErrno():0u;};
    uint32_t result;
    if(level==0xffffu){  // SOL_SOCKET
        switch(name){
        case 0x0004:result=set(SOL_SOCKET,SO_REUSEADDR,integer());break;
        case 0x0008:result=set(SOL_SOCKET,SO_KEEPALIVE,integer());break;
        case 0x0020:result=set(SOL_SOCKET,SO_BROADCAST,integer());break;
        case 0x0100:result=set(SOL_SOCKET,SO_OOBINLINE,integer());break;
        case 0x1001:result=set(SOL_SOCKET,SO_SNDBUF,integer());break;
        case 0x1002:result=set(SOL_SOCKET,SO_RCVBUF,integer());break;
        case 0x1005:socket->sendTimeout=uint32_t(integer());result=0;break;  // SO_SNDTIMEO (ms)
        case 0x1006:socket->recvTimeout=uint32_t(integer());result=0;break;  // SO_RCVTIMEO (ms)
        case 0x0080:case 0xff7fu:{  // SO_LINGER {u_short onoff, linger} / SO_DONTLINGER
            linger option{};
            if(name==0x0080){if(length<4){result=net::fail(net::wsaEfault);break;}uint16_t parts[2];std::memcpy(parts,ptr(value,4),4);option.l_onoff=parts[0];option.l_linger=parts[1];}
            else option.l_onoff=integer()?0:1;
            result=::setsockopt(socket->fd,SOL_SOCKET,SO_LINGER,&option,sizeof option)?net::failErrno():0;break;
        }
        default:throw GuestStop("setsockopt SOL_SOCKET opcion pendiente: "+hex(name)+" desde "+hex(g_cur_func));
        }
    }else if(socket->vnet&&(level==IPPROTO_TCP||level==IPPROTO_IP))result=0;  // nothing to tune on the switch
    else if(level==IPPROTO_TCP&&name==1)result=set(IPPROTO_TCP,TCP_NODELAY,integer());
    else if(level==IPPROTO_IP&&name==4)result=set(IPPROTO_IP,IP_TTL,integer());
    else throw GuestStop("setsockopt nivel "+hex(level)+" opcion "+hex(name)+" pendiente desde "+hex(g_cur_func));
    ret(result,5);
}
// getsockopt for the options a Winsock program reads back.
void socketGetOption(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),5);return;}
    uint32_t level=arg(1),name=arg(2),value=arg(3),lengthPointer=arg(4);
    if(!value||!lengthPointer||int32_t(read32(lengthPointer))<4){ret(net::fail(net::wsaEfault),5);return;}
    int option=0;socklen_t size=sizeof option;int status=0;
    if(level==0xffffu){
        switch(name){
        case 0x1007:
            if(socket->vnet&&vnet::isStream(socket->vnet)){int64_t r=vnet::connectResult(socket->vnet);option=r>0?int(r):0;break;}
            status=::getsockopt(socket->fd,SOL_SOCKET,SO_ERROR,&option,&size);if(!status)option=option?int(net::wsaError(option)):0;break;
        case 0x1008:status=::getsockopt(socket->fd,SOL_SOCKET,SO_TYPE,&option,&size);break;  // SOCK_STREAM/DGRAM match
        case 0x1001:status=::getsockopt(socket->fd,SOL_SOCKET,SO_SNDBUF,&option,&size);break;
        case 0x1002:status=::getsockopt(socket->fd,SOL_SOCKET,SO_RCVBUF,&option,&size);break;
        case 0x0004:status=::getsockopt(socket->fd,SOL_SOCKET,SO_REUSEADDR,&option,&size);break;
        case 0x0020:status=::getsockopt(socket->fd,SOL_SOCKET,SO_BROADCAST,&option,&size);break;
        case 0x1005:option=int(socket->sendTimeout);break;
        case 0x1006:option=int(socket->recvTimeout);break;
        default:throw GuestStop("getsockopt SOL_SOCKET opcion pendiente: "+hex(name)+" desde "+hex(g_cur_func));
        }
    }else if(level==IPPROTO_TCP&&name==1){if(socket->vnet)option=1;else status=::getsockopt(socket->fd,IPPROTO_TCP,TCP_NODELAY,&option,&size);}
    else throw GuestStop("getsockopt nivel "+hex(level)+" opcion "+hex(name)+" pendiente desde "+hex(g_cur_func));
    if(status){ret(net::failErrno(),5);return;}
    write32(value,uint32_t(option));write32(lengthPointer,4);ret(0,5);
}
// Byte order helpers (x86 hosts are little-endian, network order is big-endian).
void hostToNetLong(){ret(__builtin_bswap32(arg(0)),1);}
void hostToNetShort(){ret(__builtin_bswap16(uint16_t(arg(0))),1);}
// select over Windows fd_set {u_int count; SOCKET array[64]}.
void socketSelect(){
    uint32_t sets[3]={arg(1),arg(2),arg(3)},timeoutPointer=arg(4);
    static constexpr short wanted[3]={POLLIN,POLLOUT,POLLPRI};
    struct Entry{uint32_t handle;int fd;unsigned set;};
    std::vector<Entry> entries;std::vector<pollfd> polls;std::vector<int> vnetConnects;
    for(unsigned set=0;set<3;++set){
        if(!sets[set])continue;
        uint32_t count=read32(sets[set]);if(count>64){ret(net::fail(net::wsaEinval),5);return;}
        for(uint32_t i=0;i<count;++i){
            uint32_t handle=read32(sets[set]+4+i*4);auto* socket=net::find(handle);
            if(!socket){ret(net::fail(net::wsaEnotsock),5);return;}
            // a connect on nfsu2.xyz in progress: the socketpair is writable at once, so its answer is asked of vnet instead
            bool pending=set&&socket->connecting&&socket->vnet;
            if(pending)vnetConnects.push_back(socket->vnet);
            entries.push_back({handle,socket->fd,set});polls.push_back({socket->fd,short(pending?0:wanted[set]),0});
        }
    }
    if(entries.empty()){ret(net::fail(net::wsaEinval),5);return;}
    bool forever=!timeoutPointer;
    uint64_t timeout=forever?0:uint64_t(read32(timeoutPointer))*1000u+(read32(timeoutPointer+4)+999u)/1000u;
    int ready=::poll(polls.data(),nfds_t(polls.size()),0);
    auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout);
    WaitScope scope("select",uint32_t(timeout));
    auto connectAnswered=[&]{for(int id:vnetConnects)if(vnet::connectResult(id)>=0)return true;return false;};
    while(ready==0&&!connectAnswered()){
        auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
        if(!forever&&left<=0)break;
        checkGuestProgress();
        int most=vnetConnects.empty()?50:10;
        int slice=forever?most:int(std::min<long long>(left,most));
        ready=net::released([&]{return ::poll(polls.data(),nfds_t(polls.size()),slice);});
        if(ready<0&&errno==EINTR)ready=0;
    }
    if(ready<0){ret(net::failErrno(),5);return;}
    std::vector<uint32_t> hits[3];
    for(size_t i=0;i<entries.size();++i){
        auto& entry=entries[i];short events=polls[i].revents;auto* socket=net::find(entry.handle);
        bool hit=false;
        if(entry.set==0)hit=events&(POLLIN|POLLHUP|POLLERR);
        else if(socket&&socket->connecting&&socket->vnet){
            int64_t r=vnet::connectResult(socket->vnet);
            hit=r>=0&&(entry.set==1?r==0:r!=0);
            if(r>=0)socket->connecting=false;
        }
        else if(socket&&socket->connecting&&(events&(POLLOUT|POLLERR|POLLHUP))){
            // A pending non-blocking connect is writable on success, "except" on failure.
            int error=0;socklen_t size=sizeof error;::getsockopt(entry.fd,SOL_SOCKET,SO_ERROR,&error,&size);
            hit=entry.set==1?!error:error!=0;
            if(hit)socket->connecting=false;
        }
        else if(entry.set==1)hit=events&POLLOUT;
        else hit=events&POLLPRI;
        if(hit&&std::find(hits[entry.set].begin(),hits[entry.set].end(),entry.handle)==hits[entry.set].end())hits[entry.set].push_back(entry.handle);
    }
    uint32_t total=0;
    for(unsigned set=0;set<3;++set){
        if(!sets[set])continue;
        write32(sets[set],uint32_t(hits[set].size()));
        for(size_t i=0;i<hits[set].size();++i)write32(sets[set]+4+uint32_t(i)*4,hits[set][i]);
        total+=uint32_t(hits[set].size());
    }
    ret(total,5);
}
// gethostbyname: one guest HOSTENT {name, aliases, short type, short length, addr_list}.
void hostByName(){
    std::string requested=guestString(arg(0)),name=lower(requested);
    std::vector<in_addr> addresses;
    if(vnet::active&&(name=="ea.com"||net::endsWith(name,".ea.com")||name==net::localHostName)){
        if(!vnet::waitLink(15000)){
            NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: %s: no link to nfsu2.xyz",requested.c_str());
            lastError=11002;ret(0,1);return;  // WSATRY_AGAIN
        }
        in_addr value{};value.s_addr=htonl(name==net::localHostName?nfs_xyz_vip():vnet::onlineHost);addresses.push_back(value);
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: gethostbyname %s -> %s (nfsu2.xyz)",requested.c_str(),vnet::ipText(ntohl(value.s_addr)).c_str());
    }
    else if(net::localName(name))addresses=net::interfaceAddresses(name=="localhost");
    else{
        std::string lookup=name;
        if(name=="ea.com"||net::endsWith(name,".ea.com"))lookup=onlineServer;
        addrinfo hints{};hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;
        addrinfo* result=nullptr;
        int status=net::released([&]{return ::getaddrinfo(lookup.c_str(),nullptr,&hints,&result);});
        if(status){
            NFS_RUNTIME_LOG(ANDROID_LOG_WARN,"NFSU2","Winsock: %s -> %s no resuelve (%s)",requested.c_str(),lookup.c_str(),gai_strerror(status));
            lastError=status==EAI_AGAIN?11002:status==EAI_NONAME?net::wsaHostNotFound:net::wsaNoData;ret(0,1);return;
        }
        for(auto* entry=result;entry&&addresses.size()<8;entry=entry->ai_next){
            in_addr value=reinterpret_cast<sockaddr_in*>(entry->ai_addr)->sin_addr;
            if(std::none_of(addresses.begin(),addresses.end(),[&](in_addr a){return a.s_addr==value.s_addr;}))addresses.push_back(value);
        }
        freeaddrinfo(result);
        char text[INET_ADDRSTRLEN]{};if(!addresses.empty())inet_ntop(AF_INET,&addresses[0],text,sizeof text);
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: gethostbyname %s%s%s -> %s",requested.c_str(),lookup!=name?" via ":"",lookup!=name?lookup.c_str():"",text);
    }
    if(addresses.empty()){lastError=net::wsaNoData;ret(0,1);return;}
    if(addresses.size()>8)addresses.resize(8);
    // Layout: hostent(16) aliases[1](4) list[9](36) addrs[8](32) name(256).
    if(!net::hostent)net::hostent=allocate(344);
    uint32_t base=net::hostent,aliases=base+16,list=aliases+4,data=list+36,text=data+32;
    std::memset(ptr(base,344),0,344);
    std::snprintf(static_cast<char*>(ptr(text,256)),256,"%s",requested.c_str());
    write32(base,text);write32(base+4,aliases);
    uint16_t type=AF_INET,length=4;std::memcpy(ptr(base+8,2),&type,2);std::memcpy(ptr(base+10,2),&length,2);
    write32(base+12,list);
    for(size_t i=0;i<addresses.size();++i){std::memcpy(ptr(data+uint32_t(i)*4,4),&addresses[i],4);write32(list+uint32_t(i)*4,data+uint32_t(i)*4);}
    ret(base,1);
}
void hostName(){
    uint32_t buffer=arg(0),length=arg(1);
    if(!buffer||length<sizeof net::localHostName){ret(net::fail(net::wsaEfault),2);return;}
    std::memcpy(ptr(buffer,sizeof net::localHostName),net::localHostName,sizeof net::localHostName);ret(0,2);
}
// WSAIoctl: SIO_GET_INTERFACE_LIST fills INTERFACE_INFO {flags; addr, broadcast, mask as 24-byte sockaddr_gen}.
void wsaIoctl(){
    auto* socket=net::find(arg(0));if(!socket){ret(net::fail(net::wsaEnotsock),9);return;}
    uint32_t code=arg(1),output=arg(4),capacity=arg(5),returned=arg(6);
    if(arg(7)||arg(8))throw GuestStop("WSAIoctl solapado pendiente desde "+hex(g_cur_func));
    if(socket->vnet&&(code==0xc8000014u||code==0x4004747fu)){  // our address on the switch
        uint32_t vip=nfs_xyz_vip(),mask=nfs_xyz_mask()?nfs_xyz_mask():0xffff0000u;
        sockaddr_in in{};in.sin_family=AF_INET;in.sin_addr.s_addr=htonl(vip);
        uint32_t bytes=code==0xc8000014u?16:76;
        if(returned)write32(returned,bytes);
        if(!output||capacity<bytes){ret(net::fail(net::wsaEfault),9);return;}
        std::memset(ptr(output,bytes),0,bytes);
        if(code==0xc8000014u)std::memcpy(ptr(output,16),&in,16);
        else{
            uint32_t flags=1|2|16;std::memcpy(ptr(output,4),&flags,4);std::memcpy(ptr(output+4,16),&in,16);
            in.sin_addr.s_addr=htonl((vip&mask)|~mask);std::memcpy(ptr(output+28,16),&in,16);
            in.sin_addr.s_addr=htonl(mask);std::memcpy(ptr(output+52,16),&in,16);
        }
        ret(0,9);return;
    }
    if(code==0xc8000014u){
        // SIO_ROUTING_INTERFACE_QUERY: the local address the host routes toward the given destination.
        sockaddr_storage target;socklen_t length=net::guestAddress(arg(2),arg(3),target);
        if(!length||target.ss_family!=AF_INET){ret(net::fail(net::wsaEfault),9);return;}
        if(reinterpret_cast<sockaddr_in*>(&target)->sin_port==0)reinterpret_cast<sockaddr_in*>(&target)->sin_port=htons(9);
        int probe=::socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
        if(probe<0){ret(net::failErrno(),9);return;}
        sockaddr_in local{};socklen_t localLength=sizeof local;
        bool ok=::connect(probe,reinterpret_cast<sockaddr*>(&target),length)==0&&::getsockname(probe,reinterpret_cast<sockaddr*>(&local),&localLength)==0;
        int error=errno;::close(probe);
        if(!ok){ret(net::fail(net::wsaError(error)),9);return;}
        local.sin_port=0;
        if(returned)write32(returned,16);
        if(!output||capacity<16){ret(net::fail(net::wsaEfault),9);return;}
        std::memcpy(ptr(output,16),&local,16);
        char text[INET_ADDRSTRLEN]{},to[INET_ADDRSTRLEN]{};inet_ntop(AF_INET,&local.sin_addr,text,sizeof text);
        inet_ntop(AF_INET,&reinterpret_cast<sockaddr_in*>(&target)->sin_addr,to,sizeof to);
        NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","Winsock: route toward %s uses local %s",to,text);
        ret(0,9);return;
    }
    if(code!=0x4004747fu)throw GuestStop("WSAIoctl codigo pendiente: "+hex(code)+" desde "+hex(g_cur_func));
    std::vector<std::array<uint8_t,76>> rows;ifaddrs* list=nullptr;
    if(getifaddrs(&list)==0){
        for(auto* entry=list;entry;entry=entry->ifa_next){
            if(!entry->ifa_addr||entry->ifa_addr->sa_family!=AF_INET||!(entry->ifa_flags&IFF_UP))continue;
            std::array<uint8_t,76> row{};
            uint32_t flags=1|(entry->ifa_flags&IFF_BROADCAST?2:0)|(entry->ifa_flags&IFF_LOOPBACK?4:0)|(entry->ifa_flags&IFF_POINTOPOINT?8:0)|(entry->ifa_flags&IFF_MULTICAST?16:0);
            std::memcpy(row.data(),&flags,4);
            auto put=[&](size_t offset,const sockaddr* address){if(address&&address->sa_family==AF_INET)std::memcpy(row.data()+offset,address,16);};
            put(4,entry->ifa_addr);put(28,(entry->ifa_flags&IFF_BROADCAST)?entry->ifa_broadaddr:nullptr);put(52,entry->ifa_netmask);
            rows.push_back(row);
        }
        freeifaddrs(list);
    }
    uint32_t bytes=uint32_t(rows.size()*76);
    if(returned)write32(returned,bytes);
    if(!output||capacity<bytes){ret(net::fail(net::wsaEfault),9);return;}
    for(size_t i=0;i<rows.size();++i)std::memcpy(ptr(output+uint32_t(i)*76,76),rows[i].data(),76);
    ret(0,9);
}
// Netbios(NCB*): only adapter enumeration/status (games read the MAC as a machine id).
// Android hides the real MAC, so the status reports a stable locally-administered one.
void netbios(){
    uint32_t ncb=arg(0);auto* block=static_cast<uint8_t*>(ptr(ncb,64));
    uint8_t command=block[0]&0x7f,status=0;uint32_t buffer=read32(ncb+4);uint16_t length;std::memcpy(&length,block+8,2);
    switch(command){
    case 0x37:  // NCBENUM: LANA_ENUM {length, lana[255]}
        if(!buffer||length<2){status=1;break;}
        static_cast<uint8_t*>(ptr(buffer,2))[0]=1;static_cast<uint8_t*>(ptr(buffer,2))[1]=0;break;
    case 0x32:break;  // NCBRESET
    case 0x33:{  // NCBASTAT: ADAPTER_STATUS starts with the 6-byte address
        if(!buffer||length<6){status=1;break;}
        uint32_t seed=0x811c9dc5u;for(char c:hostGameRoot)seed=(seed^uint8_t(c))*0x01000193u;
        uint8_t mac[6]={0x02,0x4e,uint8_t(seed),uint8_t(seed>>8),uint8_t(seed>>16),uint8_t(seed>>24)};
        std::memset(ptr(buffer,length),0,length);std::memcpy(ptr(buffer,6),mac,6);
        uint16_t written=std::min<uint16_t>(length,60);std::memcpy(block+8,&written,2);break;
    }
    default:throw GuestStop("Netbios comando pendiente: "+hex(command)+" desde "+hex(g_cur_func));
    }
    block[1]=status;block[49]=status;ret(status,1);
}
// TAPI: no modems on Android. lineInitialize fails, so modem play is never offered.
void lineInitialize(){NFS_RUNTIME_LOG(ANDROID_LOG_INFO,"NFSU2","TAPI: lineInitialize -> LINEERR_NODRIVER");ret(0x80000043u,5);}
void lineShutdown(){ret(0x80000034u,1);}  // LINEERR_INVALAPPHANDLE: nothing was initialized
const std::map<std::string,recomp_func_t> networkFunctions={
    {"#1",socketAccept},{"#2",socketBind},{"#3",socketClose},{"#4",socketConnect},{"#5",socketPeerName},{"#6",socketLocalName},
    {"#7",socketGetOption},{"#8",hostToNetLong},{"#9",hostToNetShort},{"#14",hostToNetLong},{"#15",hostToNetShort},
    {"getsockopt",socketGetOption},{"htonl",hostToNetLong},{"htons",hostToNetShort},{"ntohl",hostToNetLong},{"ntohs",hostToNetShort},
    {"#10",socketIoctl},{"#13",socketListen},{"#16",socketRecv},{"#17",socketRecvFrom},{"#18",socketSelect},{"#19",socketSend},
    {"#20",socketSendTo},{"#21",socketOption},{"#22",socketShutdown},{"#23",socketCreate},{"#52",hostByName},{"#57",hostName},
    {"#111",wsaGetLastError},{"#112",wsaSetLastError},{"#115",wsaStartup},{"#116",wsaCleanup},{"WSAIoctl",wsaIoctl},
    {"accept",socketAccept},{"bind",socketBind},{"closesocket",socketClose},{"connect",socketConnect},{"getpeername",socketPeerName},
    {"getsockname",socketLocalName},{"ioctlsocket",socketIoctl},{"listen",socketListen},{"recv",socketRecv},{"recvfrom",socketRecvFrom},
    {"select",socketSelect},{"send",socketSend},{"sendto",socketSendTo},{"setsockopt",socketOption},{"shutdown",socketShutdown},
    {"socket",socketCreate},{"gethostbyname",hostByName},{"gethostname",hostName},{"WSAGetLastError",wsaGetLastError},
    {"WSASetLastError",wsaSetLastError},{"WSAStartup",wsaStartup},{"WSACleanup",wsaCleanup},
};
