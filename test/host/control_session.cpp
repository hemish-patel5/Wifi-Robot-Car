#include "ControlSession.h"

#include <cassert>
#include <initializer_list>

using namespace RobotControl;

namespace
{
constexpr Peer tablet{0x01020304, 4211};
constexpr Peer otherPort{tablet.address, 4212};
constexpr Peer otherAddress{0x01020305, tablet.port};
constexpr uint32_t nonce = 0xa1b2c3d4;

uint32_t nextId()
{
    static uint32_t id = 0;
    return ++id;
}

void testCodec()
{
    uint8_t drive[] = {1, 1, 0x12, 0x34, 0x56, 0x78, 0, 0, 0, 2, 100, 0x9c};
    Packet packet{};
    assert(decode(drive, sizeof(drive), packet));
    assert(packet.opcode == Opcode::Drive);
    assert(packet.sessionId == 0x12345678 && packet.counter == 2);
    assert(packet.throttle == 100 && packet.steering == -100);
    assert(!decode(drive, 11, packet));
    assert(!decode(drive, 13, packet));

    drive[0] = 2;
    assert(!decode(drive, sizeof(drive), packet));
    drive[0] = 1;
    drive[1] = 6;
    assert(!decode(drive, sizeof(drive), packet));
    drive[1] = 1;
    drive[10] = 101;
    assert(!decode(drive, sizeof(drive), packet));
    drive[10] = 0;
    drive[11] = 0x9b; // -101
    assert(!decode(drive, sizeof(drive), packet));

    for (const Opcode opcode : {Opcode::Stop, Opcode::Hello, Opcode::Challenge, Opcode::Arm, Opcode::Armed})
    {
        uint8_t bytes[packetSize];
        encodeReply(bytes, opcode, 0x12345678, nonce);
        assert(decode(bytes, sizeof(bytes), packet));
        assert(packet.opcode == opcode && packet.sessionId == 0x12345678 && packet.counter == nonce);
        bytes[11] = 1;
        assert(!decode(bytes, sizeof(bytes), packet));
    }
}

void testHandshake()
{
    ControlSession session(nextId);
    const Packet hello{Opcode::Hello, 0, nonce, 0, 0};
    const Result challenge = session.handle(hello, tablet, 10);
    assert(challenge.action == Action::Challenge && challenge.sessionId != 0);
    const Packet arm{Opcode::Arm, challenge.sessionId, nonce, 0, 0};
    assert(session.handle(hello, tablet, 100).sessionId == challenge.sessionId);
    assert(session.handle(hello, otherAddress, 100).action == Action::Ignore);
    assert(session.handle(arm, otherPort, 100).action == Action::Ignore);
    assert(!session.expire(2009));
    assert(!session.expire(2010));
    assert(session.handle(arm, tablet, 2010).action == Action::Ignore);

    const auto refreshed = session.handle(hello, tablet, 2011);
    assert(refreshed.action == Action::Challenge && refreshed.sessionId != challenge.sessionId);
    assert(session.handle({Opcode::Arm, refreshed.sessionId, nonce + 1, 0, 0},
                          tablet, 2012).action == Action::Ignore);
    const Packet freshArm{Opcode::Arm, refreshed.sessionId, nonce, 0, 0};
    assert(session.handle(freshArm, tablet, 2013).action == Action::Arm);
    assert(session.handle(hello, tablet, 2014).action == Action::Ignore);
    assert(session.handle(freshArm, tablet, 2200).action == Action::RepeatArmed);
    assert(!session.expire(2262));
    assert(session.expire(2263));
}

void testMovement()
{
    ControlSession session(nextId);
    const uint32_t start = 0xffffff00u;
    const auto id = session.handle({Opcode::Hello, 0, nonce, 0, 0}, tablet, start).sessionId;
    const Packet arm{Opcode::Arm, id, nonce, 0, 0};
    assert(session.handle(arm, tablet, start).action == Action::Arm);
    const auto move = [&](Opcode opcode, uint32_t seq, uint32_t offset, Peer peer = tablet) {
        return session.handle({opcode, id, seq, opcode == Opcode::Drive ? 50 : 0, 0},
                              peer, start + offset).action;
    };

    assert(move(Opcode::Drive, 1, 1) == Action::Ignore);
    assert(move(Opcode::Stop, 2, 2) == Action::Ignore);
    assert(move(Opcode::Stop, 1, 3, otherPort) == Action::Ignore);
    assert(move(Opcode::Stop, 1, 4, otherAddress) == Action::Ignore);
    assert(move(Opcode::Stop, 1, 5) == Action::Stop);
    assert(move(Opcode::Drive, 2, 6) == Action::Drive);
    assert(move(Opcode::Drive, 2, 7) == Action::Ignore);
    assert(move(Opcode::Stop, 1, 8) == Action::Ignore);

    assert(move(Opcode::Drive, 0x80000002u, 9) == Action::Ignore);
    assert(move(Opcode::Drive, 0x80000001u, 10) == Action::Drive);
    assert(move(Opcode::Drive, 0xffffffffu, 11) == Action::Drive);
    assert(move(Opcode::Stop, 0, 12) == Action::Stop);
    assert(move(Opcode::Drive, 0xffffffffu, 13) == Action::Ignore);
    assert(session.handle(arm, tablet, start + 30).action == Action::RepeatArmed);
    assert(move(Opcode::Drive, 0, 40) == Action::Ignore);
    assert(session.handle({Opcode::Drive, id + 1, 1, 50, 0}, tablet, start + 50).action == Action::Ignore);

    assert(!session.expire(start + 261));
    assert(session.expire(start + 262));
    assert(move(Opcode::Drive, 1, 262) == Action::Ignore);
    assert(session.handle(arm, tablet, start + 262).action == Action::Ignore);
}
}

int main()
{
    testCodec();
    testHandshake();
    testMovement();
}
