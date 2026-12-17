#include "protocol.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

void Check(bool ok,const char* label){if(!ok){std::cerr<<"FAIL "<<label<<"\n";std::exit(1);}}
int main(int argc,char** argv) {
    using namespace ac8;
    Packet local{};local.active=1;local.generation=9;local.app=2288340;local.aircraft=21;
    constexpr char world[]="/Game/Maps/Ingame/Mission030.PL_Mission030";
    std::memcpy(local.world,world,sizeof(world));local.build[0]=42;
    local.game_time=123.5;local.x=2000000.125;local.y=-3000000.25;local.z=120000;local.pitch=-4.25;local.yaw=179;local.roll=23;
    local.zone=Zone::Inside;
    strcpy_s(local.callsign,"BlueAngel");
    Seal(local);Check(Valid(local),"valid packet");
    Check(Crc("123456789",9)==0xcbf43926,"CRC32 reference vector");
    if(argc==3 && std::string(argv[1])=="--emit") {
        std::ofstream file(argv[2],std::ios::binary);file.write(reinterpret_cast<char*>(&local),sizeof(local));return file?0:1;
    }
    if(argc==3 && std::string(argv[1])=="--validate") {
        std::ifstream file(argv[2],std::ios::binary);Packet packet{};
        file.read(reinterpret_cast<char*>(&packet),sizeof(packet));Check(file.gcount()==sizeof(packet),"packet length");
        Check(Valid(packet)&&packet.zone==Zone::Inside,"Lua wire packet and zone");return 0;
    }
    Packet remote=local;remote.nonce=100;remote.sequence=1;remote.generation=2;remote.ack_generation=9;Seal(remote);
    Peer peer;Check(peer.Accept(remote,1000,local.app,local.build),"first peer packet");
    Check(peer.State(local,1100)==Status::Connected,"handshake");
    auto ready=peer.View(local,1100);ready.role=Role::Host;ready.local_sequence=5;
    MarkerFrame marker{};marker.sequence=5;marker.nonce=remote.nonce;marker.generation=remote.generation;
    marker.crc=Crc(&marker,offsetof(MarkerFrame,crc));
    Check(Matches(marker,ready),"marker for current peer");
    ++ready.packet.generation;Check(!Matches(marker,ready),"marker from old generation");
    --ready.packet.generation;++ready.local_sequence;Check(!Matches(marker,ready),"marker from old local frame");
    --ready.local_sequence;++marker.points[0].x;Check(!Matches(marker,ready),"torn marker");
    const auto inside=Zone::Inside;
    Check(SupplyCheck(Role::Host,inside,inside,true,0,0)==Supply::HostReady,"host sees both players");
    Check(SupplyCheck(Role::Guest,inside,inside,true,0,0)==Supply::Together,"guest cannot authorize");
    Check(SupplyCheck(Role::Host,inside,Zone::Outside,true,0,0)==Supply::Waiting,"one player waiting");
    Check(SupplyCheck(Role::Host,Zone::Outside,inside,true,0,0)==Supply::Outside,"leaving cancels wait");
    Check(SupplyCheck(Role::Host,inside,Zone::Unknown,true,0,0)==Supply::Unknown,"no zone data");
    Check(SupplyCheck(Role::Host,inside,inside,true,351,0)==Supply::Unknown,"stale local report");
    Check(SupplyCheck(Role::Host,inside,inside,true,0,351)==Supply::Unknown,"stale peer report");
    Check(SupplyCheck(Role::Host,inside,inside,false,0,0)==Supply::Unknown,"disconnected");
    Check(SupplyCheck(Role::Solo,inside,inside,true,0,0)==Supply::Unknown,"solo");
    auto malformed=remote;
    for(const auto* value:{"a","AbcDefGhiJkl",""})Check(ValidCallsign(value),"valid callsign");
    for(const auto* value:{"pilot1","pilot A","ABcDefGhiJklM","a-","飞行"})Check(!ValidCallsign(value),"invalid callsign");
    malformed.callsign[12]='A';Seal(malformed);Check(!Valid(malformed),"embedded NUL in callsign");
    malformed=remote;malformed.callsign[0]='%';Seal(malformed);Check(!Valid(malformed),"invalid peer callsign");
    malformed=remote;malformed.zone=static_cast<Zone>(3);Seal(malformed);
    Check(!Valid(malformed),"unknown zone value rejected");
    malformed=remote;malformed.active=0;Seal(malformed);Check(!Valid(malformed),"no zone outside flight");
    malformed=remote;malformed.version=1;malformed.crc=Crc(&malformed,offsetof(Packet,crc));
    Check(!Valid(malformed),"old protocol rejected");
    Check(!peer.Accept(remote,1100,local.app,local.build),"duplicate rejected");
    auto bad=remote;bad.x=std::numeric_limits<double>::quiet_NaN();Seal(bad);Check(!Valid(bad),"NaN rejected");
    bad=remote;bad.world[127]='X';Seal(bad);Check(!Valid(bad),"noncanonical world rejected");
    bad=remote;bad.build[0]=7;bad.sequence=2;Seal(bad);Check(!peer.Accept(bad,1100,local.app,local.build),"wrong build");
    bad=remote;bad.generation=1;bad.sequence=2;Seal(bad);Check(!peer.Accept(bad,1100,local.app,local.build),"old generation");
    Check(peer.State(local,2501)==Status::Stale,"stale packet");
    Check(!peer.Fresh(2501) && !peer.View(local,2501).packet.world[0],"expired selection not presented");
    local.generation=10;Check(peer.State(local,1100)==Status::WaitingAck,"local restart fenced");
    local.generation=9;local.aircraft=22;Check(peer.State(local,1100)==Status::AircraftMismatch,"aircraft match");
    local.aircraft=21;local.world[27]='1';Check(peer.State(local,1100)==Status::MapMismatch,"mission match");
    local=remote;local.active=0;Check(peer.State(local,1100)==Status::Disabled,"off switch");
    remote.nonce=101;remote.sequence=1;Seal(remote);Check(peer.Accept(remote,1200,local.app,local.build),"new session");
    remote.nonce=100;remote.sequence=99;Seal(remote);Check(!peer.Accept(remote,1300,local.app,local.build),"retired session");
    auto view=peer.View(local,1200);Check(Valid(view)&&!view.packet.active,"disabled inbox");
    ++view.now_ms;Check(!Valid(view),"torn inbox rejected");
    std::cout<<"protocol tests passed\n";
}
