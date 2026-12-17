#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#include <string_view>

namespace ac8 {
constexpr uint32_t kVersion = 3;
constexpr char kLobbyVersion[] = "3.0";
inline bool ValidCallsign(std::string_view name) {
    if(name.size()>12)return false;
    for(char ch:name)if(!(ch>='A' && ch<='Z') && !(ch>='a' && ch<='z'))return false;
    return true; // an empty setting clears the override
}
enum class Role:uint32_t { Solo, Host, Guest };
enum class Zone:uint32_t { Unknown, Outside, Inside };
enum class Supply:uint32_t { Unknown, Outside, Waiting, Together, HostReady };
constexpr uint64_t kReportLifetime = 350;
inline Supply SupplyCheck(Role role, Zone local, Zone remote, bool connected,
                          uint64_t localAge, uint64_t remoteAge) {
    if (!connected || role==Role::Solo || localAge>kReportLifetime || remoteAge>kReportLifetime
        || local==Zone::Unknown || remote==Zone::Unknown) return Supply::Unknown;
    if (local!=Zone::Inside) return Supply::Outside;
    if (remote!=Zone::Inside) return Supply::Waiting;
    return role==Role::Host ? Supply::HostReady : Supply::Together;
}
constexpr int kChannel = 47527;
constexpr uint64_t kTimeoutMs = 1500;
constexpr char kMagic[8] = {'A','C','8','F','L','Y','1',0};
#pragma pack(push, 1)
struct Packet {
    char magic[8];
    uint32_t version, size, app, active;
    uint64_t nonce, sequence, sent_ms;
    uint32_t generation, ack_generation, aircraft;
    double game_time, x, y, z, pitch, yaw, roll;
    char world[128];
    uint8_t build[32];
    Zone zone;
    char callsign[16];
    uint32_t crc;
};
struct Inbox {
    uint64_t now_ms;
    uint32_t status;
    uint64_t local_sequence;
    Role role;
    Supply supply;
    Packet packet;
    uint32_t crc;
};
struct MarkerFrame {
    uint64_t sequence,nonce;
    uint32_t generation;
    struct Point {int32_t x,y;} points[17]; // peer; remaining slots reserved (v0.3.2 IPC)
    uint32_t crc;
};
#pragma pack(pop)
static_assert(sizeof(MarkerFrame)==160);
static_assert(sizeof(Packet) == 300 && offsetof(Packet, crc) == 296);
static_assert(sizeof(Inbox) == 332 && offsetof(Inbox, crc) == 328);

inline uint32_t Crc(const void* bytes, size_t size) {
    uint32_t crc = 0xffffffff;
    const auto* data = static_cast<const uint8_t*>(bytes);
    for (size_t i=0; i<size; ++i) {
        crc ^= data[i];
        for (int bit=0; bit<8; ++bit) crc = (crc>>1) ^ (0xedb88320u & (0u-(crc&1u)));
    }
    return ~crc;
}
inline void Seal(Packet& packet) {
    std::memcpy(packet.magic, kMagic, 8);
    packet.version = kVersion;
    packet.size = sizeof(Packet);
    packet.crc = Crc(&packet, offsetof(Packet, crc));
}
inline void Seal(Inbox& inbox) {
    Seal(inbox.packet);
    inbox.crc = Crc(&inbox, offsetof(Inbox, crc));
}
inline bool Valid(const Packet& packet) {
    if (std::memcmp(packet.magic,kMagic,8) || packet.version!=kVersion || packet.size!=sizeof(Packet)
        || packet.crc!=Crc(&packet,offsetof(Packet,crc)) || packet.active>1
        || packet.zone>Zone::Inside || (!packet.active && packet.zone!=Zone::Unknown)
        || packet.nonce>0x7fffffffffffffffull || packet.sequence>0x7fffffffffffffffull) return false;
    const double values[] = {packet.game_time, packet.x, packet.y, packet.z, packet.pitch, packet.yaw, packet.roll};
    for (double value: values) if (!std::isfinite(value) || std::abs(value)>1e12) return false;
    bool ended=false;
    for (unsigned char character: packet.world) {
        if (!character) ended=true;
        else if (ended || character<32 || character>126) return false;
    }
    if (!ended) return false;
    const std::string_view call(packet.callsign,sizeof(packet.callsign));
    const auto end=call.find('\0');
    if(end==call.npos || !ValidCallsign(call.substr(0,end)) || call.find_first_not_of('\0',end)!=call.npos)return false;
    constexpr char prefix[]="/Game/Maps/Ingame/Mission";
    if (packet.active && (!packet.generation || std::strncmp(packet.world,prefix,sizeof(prefix)-1))) return false;
    return true;
}
inline bool Valid(const Inbox& inbox) {
    return inbox.role<=Role::Guest && inbox.supply<=Supply::HostReady
        && inbox.crc==Crc(&inbox,offsetof(Inbox,crc)) && Valid(inbox.packet);
}
enum class Status:uint32_t {
    Disabled=0, NeedPeer=1, Waiting=2, BuildMismatch=3, MapMismatch=4,
    AircraftMismatch=5, PeerInactive=6, WaitingAck=7, Connected=8,
    SteamUnavailable=9, Stale=10, InvalidPeer=11, SendError=12
};
inline bool Matches(const MarkerFrame& frame,const Inbox& inbox) {
    return inbox.status==static_cast<uint32_t>(Status::Connected) && inbox.packet.active
        && inbox.role!=Role::Solo && frame.sequence && frame.sequence==inbox.local_sequence
        && frame.nonce==inbox.packet.nonce && frame.generation==inbox.packet.generation
        && frame.crc==Crc(&frame,offsetof(MarkerFrame,crc));
}
inline const char* Name(Status status) {
    constexpr const char* names[]={"disabled","waiting_for_room_peer","waiting_for_peer","build_mismatch",
        "mission_mismatch","aircraft_mismatch","peer_inactive","waiting_for_ack","connected",
        "steam_unavailable","peer_timed_out","invalid_peer_id","steam_send_error"};
    const auto index=static_cast<uint32_t>(status);
    return index<std::size(names)?names[index]:"unknown";
}

// Authenticated Steam identity is checked by the transport before this interface.
class Peer {
    Packet latest_{};
    uint64_t received_=0;
    bool have_=false;
    std::vector<uint64_t> retired_;
public:
    void Reset() { latest_={};received_=0;have_=false;retired_.clear(); }
    uint32_t Generation() const { return have_?latest_.generation:0; }
    const Packet* Fresh(uint64_t now) const {
        return have_ && now>=received_ && now-received_<=kTimeoutMs ? &latest_ : nullptr;
    }
    bool Accept(const Packet& packet, uint64_t now, uint32_t app, const uint8_t* build) {
        if (!Valid(packet) || !packet.nonce || !packet.sequence || packet.app!=app
            || std::memcmp(packet.build,build,32)) return false;
        if (have_ && packet.nonce==latest_.nonce) {
            if (packet.sequence<=latest_.sequence || packet.generation<latest_.generation) return false;
        } else {
            for (uint64_t old:retired_) if (old==packet.nonce) return false;
            if (have_) {
                retired_.push_back(latest_.nonce);
                if (retired_.size()>32) retired_.erase(retired_.begin());
            }
        }
        latest_=packet;received_=now;have_=true;
        return true;
    }
    Status State(const Packet& local, uint64_t now) const {
        if (!local.active) return Status::Disabled;
        if (!have_) return Status::Waiting;
        if (now<received_ || now-received_>kTimeoutMs) return Status::Stale;
        if (!latest_.active) return Status::PeerInactive;
        if (std::strcmp(latest_.world,local.world)) return Status::MapMismatch;
        if (latest_.aircraft!=local.aircraft) return Status::AircraftMismatch;
        if (latest_.ack_generation!=local.generation) return Status::WaitingAck;
        return Status::Connected;
    }
    Inbox View(const Packet& local, uint64_t now) const {
        Inbox inbox{};inbox.now_ms=now;inbox.status=static_cast<uint32_t>(State(local,now));
        if (Fresh(now)) inbox.packet=latest_;
        inbox.packet.active=State(local,now)==Status::Connected?1u:0u;
        if (!inbox.packet.active) inbox.packet.zone=Zone::Unknown;
        // IPC timestamps are the receiver's local arrival time, not the peer's clock.
        inbox.packet.sent_ms=received_;
        Seal(inbox);
        return inbox;
    }
};
}
