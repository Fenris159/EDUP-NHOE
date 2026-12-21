#include <winsock2.h>
#include "edtrace/feedback_mix.hpp"
#include "edtrace/vr_output.hpp"
#include "edtrace/vr_backend.hpp"
#include "edtrace/vr_haptics.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
void Check(bool ok,const char* text) {
  if(!ok) { std::fprintf(stderr,"FAIL: %s\n",text); std::exit(1); }
}
bool Exchange(SOCKET peer,std::uint64_t nonce,std::uint64_t seq,bool active,edtrace::vrbridge::Message& reply) {
  sockaddr_in dst{}; dst.sin_family=AF_INET; dst.sin_addr.s_addr=htonl(INADDR_LOOPBACK); dst.sin_port=htons(edtrace::vrbridge::kPort);
  const auto req=edtrace::vrbridge::Encode({edtrace::vrbridge::Kind::Poll,active,nonce,seq,{}});
  if(sendto(peer,reinterpret_cast<const char*>(req.data()),static_cast<int>(req.size()),0,reinterpret_cast<const sockaddr*>(&dst),sizeof(dst))!=static_cast<int>(req.size()))
    return false;
  edtrace::VrOutputPoll(true,true);
  unsigned char buf[edtrace::vrbridge::kPacketSize+1]{};
  const int n=recv(peer,reinterpret_cast<char*>(buf),sizeof(buf),0);
  return n>0&&edtrace::vrbridge::Decode(buf,static_cast<std::size_t>(n),reply)&&reply.nonce==nonce&&reply.sequence==seq;
}
}
int main() {
  // Occupy only an owned loopback socket. A relay conflict must not disable
  // native in-session adapters, and never causes a second socket takeover.
  WSADATA data{}; Check(WSAStartup(MAKEWORD(2,2),&data)==0,"fixture winsock");
  const auto blocked=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP); Check(blocked!=INVALID_SOCKET,"fixture socket");
  sockaddr_in address{}; address.sin_family=AF_INET; address.sin_addr.s_addr=htonl(INADDR_LOOPBACK); address.sin_port=htons(26761);
  Check(bind(blocked,reinterpret_cast<sockaddr*>(&address),sizeof(address))==0,"fixture owns relay port");
  Check(edtrace::VrOutputStart(true)!=ERROR_SUCCESS,"port conflict is reported");
  Check(edtrace::VrOutputGetStats().enabled&&!edtrace::VrOutputGetStats().listening,"native adapters survive relay conflict");
  edtrace::VrOutputPoll(true,true);
  edtrace::VrOutputPublish({.25f,.5f,.75f,1});
  edtrace::VrBridgeFrame frame{}; SetLastError(0x12345);
  Check(edtrace::VrOutputReadFrame(2,TRUE,&frame)&&GetLastError()==0x12345,"native session automatically acquires output without input hooks");
  Check(frame.frame.low==.25f&&frame.frame.high==.5f&&frame.frame.left==.75f&&frame.frame.right==1,"all four source channels reach native adapter");
  // VR per-activity scaling (unknown context uses minimum; Ship=0%, SRV=50%, OnFoot=100%)
  edtrace::routing::SetVrActivity(0,50,100);
  edtrace::routing::context.store(-1);
  frame={}; Check(edtrace::VrOutputReadFrame(2,TRUE,&frame)&&!edtrace::HapticNonzero(frame.frame),"unknown context applies lowest VR activity level (0%)");
  edtrace::routing::context.store(0);
  frame={}; Check(edtrace::VrOutputReadFrame(2,TRUE,&frame)&&!edtrace::HapticNonzero(frame.frame),"Ship VR activity 0% mutes VR controllers");
  edtrace::routing::context.store(1);
  frame={}; Check(edtrace::VrOutputReadFrame(2,TRUE,&frame)&&std::fabs(frame.frame.high-.25f)<.002f&&std::fabs(frame.frame.right-.5f)<.002f,"SRV VR activity 50% scales VR controllers to half");
  edtrace::routing::context.store(2);
  frame={}; Check(edtrace::VrOutputReadFrame(2,TRUE,&frame)&&frame.frame.high==.5f&&frame.frame.right==1,"OnFoot VR activity 100% preserves full VR controller strength");
  edtrace::routing::vr_enabled=false;
  Check(edtrace::VrOutputPoll(true,false),"muting haptics preserves VR focus");
  frame={};
  Check(edtrace::VrOutputReadFrame(2,TRUE,&frame) && !edtrace::HapticNonzero(frame.frame),"VR mute sends silence");
  edtrace::VrOutputPublish({1,1});
  edtrace::routing::vr_enabled=true;
  edtrace::VrOutputPoll(true,false);
  frame={};
  Check(edtrace::VrOutputReadFrame(2,TRUE,&frame) && !edtrace::HapticNonzero(frame.frame),"unmute discards stale pulses");
  edtrace::VrOutputPublish({.25f,.5f,.75f,1});
  edtrace::routing::SetVrActivity(100,100,100);
  edtrace::routing::context.store(-1);
  frame={};
  Check(!edtrace::VrOutputReadFrame(1,TRUE,&frame)&&!edtrace::HapticNonzero(frame.frame),"standby gets no output even with live source");
  Check(edtrace::VrOutputGetStats().backend==2,"standby cannot steal native route");
  frame={};
  Check(!edtrace::VrOutputReadFrame(3,TRUE,&frame)&&!edtrace::HapticNonzero(frame.frame),"higher priority waits for old finite pulses");
  frame={}; frame.version=2;
  Check(!edtrace::VrOutputReadFrame(3,TRUE,&frame)&&!edtrace::HapticNonzero(frame.frame),"unknown bridge ABI stays inactive");
  edtrace::VrOutputPoll(false,true);
  frame={}; Check(!edtrace::VrOutputReadFrame(3,TRUE,&frame)&&!edtrace::HapticNonzero(frame.frame),"disabled source gain cannot emit through VR");
  edtrace::VrOutputStop();
  frame={}; Check(!edtrace::VrOutputReadFrame(3,TRUE,&frame)&&!edtrace::HapticNonzero(frame.frame),"stopped bridge remains silent");
  closesocket(blocked);

  // UDP peer binding & replay rejection on loopback relay
  Check(edtrace::VrOutputStart(true)==ERROR_SUCCESS&&edtrace::VrOutputGetStats().listening,"UDP relay starts cleanly once port is free");
  const auto peer_a=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP), peer_b=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
  Check(peer_a!=INVALID_SOCKET&&peer_b!=INVALID_SOCKET,"UDP test peers created");
  DWORD timeout=80;
  setsockopt(peer_a,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
  setsockopt(peer_b,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));
  edtrace::vrbridge::Message reply{};
  Check(Exchange(peer_a,0x1111,1,true,reply),"first companion peer binds cleanly");
  Check(!Exchange(peer_a,0x1111,1,true,reply),"replayed sequence from bound peer is ignored");
  Check(!Exchange(peer_b,0x2222,1,true,reply),"second companion peer cannot hijack active lease");
  Check(Exchange(peer_a,0x1111,2,true,reply),"bound peer continues advancing monotonically");
  Check(Exchange(peer_a,0x1111,3,false,reply),"unarmed poll releases peer binding cleanly");
  Check(Exchange(peer_b,0x2222,1,true,reply),"new companion binds cleanly after prior peer releases");
  closesocket(peer_a); closesocket(peer_b);
  edtrace::VrOutputStop();
  WSACleanup();
  std::puts("PASS native route ownership, relay conflict, UDP peer lease/replay guard, four channels, ABI and source guards");
}
