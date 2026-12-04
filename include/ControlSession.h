#pragma once

#include <stddef.h>
#include <stdint.h>

namespace RobotControl
{
constexpr size_t packetSize = 12;
constexpr uint8_t protocolVersion = 1;
constexpr uint32_t commandTimeoutMs = 250;
constexpr uint32_t challengeTimeoutMs = 2000;

enum class Opcode : uint8_t { Stop, Drive, Hello, Challenge, Arm, Armed };

struct Packet
{
    Opcode opcode;
    uint32_t sessionId;
    uint32_t counter;
    int throttle;
    int steering;
};

inline uint32_t readUint32(const uint8_t *bytes)
{
    return (uint32_t(bytes[0]) << 24) | (uint32_t(bytes[1]) << 16) |
           (uint32_t(bytes[2]) << 8) | uint32_t(bytes[3]);
}

inline void writeUint32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = value >> 24;
    bytes[1] = value >> 16;
    bytes[2] = value >> 8;
    bytes[3] = value;
}

inline int readAxis(uint8_t value)
{
    return value < 128 ? int(value) : int(value) - 256;
}

inline bool decode(const uint8_t *bytes, size_t size, Packet &packet)
{
    if (size != packetSize || bytes[0] != protocolVersion ||
        bytes[1] > uint8_t(Opcode::Armed))
    {
        return false;
    }

    const Packet decoded{Opcode(bytes[1]), readUint32(bytes + 2),
                         readUint32(bytes + 6), readAxis(bytes[10]), readAxis(bytes[11])};
    if (decoded.throttle < -100 || decoded.throttle > 100 ||
        decoded.steering < -100 || decoded.steering > 100 ||
        (decoded.opcode != Opcode::Drive && (decoded.throttle || decoded.steering)))
    {
        return false;
    }

    packet = decoded;
    return true;
}

inline void encodeReply(uint8_t (&bytes)[packetSize], Opcode opcode,
                        uint32_t sessionId, uint32_t nonce)
{
    bytes[0] = protocolVersion;
    bytes[1] = uint8_t(opcode);
    writeUint32(bytes + 2, sessionId);
    writeUint32(bytes + 6, nonce);
    bytes[10] = 0;
    bytes[11] = 0;
}

struct Peer
{
    uint32_t address;
    uint16_t port;

    bool operator==(const Peer &other) const
    {
        return address == other.address && port == other.port;
    }
};

enum class Action { Ignore, Challenge, Arm, RepeatArmed, Stop, Drive };

struct Result
{
    Action action;
    uint32_t sessionId;
};

class ControlSession
{
public:
    explicit ControlSession(uint32_t (*randomId)()) : randomId(randomId) {}

    // Call before handling each datagram. Returns true when the motors must stop.
    bool expire(uint32_t now)
    {
        if (pending.id && now - pending.since >= challengeTimeoutMs)
        {
            pending.id = 0;
        }
        if (active.id && now - active.since >= commandTimeoutMs)
        {
            active.id = 0;
            return true;
        }
        return false;
    }

    Result handle(const Packet &packet, Peer peer, uint32_t now)
    {
        if (active.id)
        {
            return handleActive(packet, peer, now);
        }

        if (packet.opcode == Opcode::Hello && packet.sessionId == 0)
        {
            if (pending.id && !(pending.peer == peer))
            {
                return {Action::Ignore, 0};
            }
            if (!pending.id || pending.nonce != packet.counter)
            {
                uint32_t id;
                do
                {
                    id = randomId();
                } while (id == 0 || id == lastIssuedId);
                lastIssuedId = id;
                pending = {peer, id, packet.counter, now};
            }
            return {Action::Challenge, pending.id};
        }

        if (packet.opcode == Opcode::Arm && matchesArm(pending, packet, peer))
        {
            active = pending;
            active.since = now;
            pending.id = 0;
            seenMovement = false;
            return {Action::Arm, active.id};
        }

        return {Action::Ignore, 0};
    }

private:
    struct Session
    {
        Peer peer;
        uint32_t id;
        uint32_t nonce;
        uint32_t since;
    };

    static bool matchesArm(const Session &session, const Packet &packet, Peer peer)
    {
        return session.id && session.id == packet.sessionId &&
               session.peer == peer && session.nonce == packet.counter;
    }

    Result handleActive(const Packet &packet, Peer peer, uint32_t now)
    {
        if (!(active.peer == peer) || active.id != packet.sessionId)
        {
            return {Action::Ignore, 0};
        }
        if (packet.opcode == Opcode::Arm && matchesArm(active, packet, peer))
        {
            return {Action::RepeatArmed, active.id};
        }
        if (packet.opcode != Opcode::Stop && packet.opcode != Opcode::Drive)
        {
            return {Action::Ignore, 0};
        }

        // The forward half of the sequence space is newer, including across wrap.
        const uint32_t delta = packet.counter - lastSequence;
        const bool firstStop = packet.opcode == Opcode::Stop && packet.counter == 1;
        const bool newer = delta != 0 && delta < 0x80000000u;
        if (!(seenMovement ? newer : firstStop))
        {
            return {Action::Ignore, 0};
        }

        seenMovement = true;
        lastSequence = packet.counter;
        active.since = now;
        return {packet.opcode == Opcode::Stop ? Action::Stop : Action::Drive, active.id};
    }

    uint32_t (*randomId)();
    Session pending{};
    Session active{};
    uint32_t lastIssuedId = 0;
    uint32_t lastSequence = 0;
    bool seenMovement = false;
};
}
