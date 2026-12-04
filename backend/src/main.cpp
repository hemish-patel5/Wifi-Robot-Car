#include <Arduino.h>
#include <WiFi.h>
#include <esp_arduino_version.h>
#if ESP_ARDUINO_VERSION_MAJOR >= 3
#include <esp_random.h>
#else
#include <esp_system.h>
#endif
#include <lwip/sockets.h>

#include "ControlSession.h"

namespace
{
using namespace RobotControl;

const int PWMA = 12;
const int AIN2 = 14;
const int AIN1 = 27;
const int BIN1 = 26;
const int BIN2 = 25;
const int PWMB = 33;
constexpr int pwmFrequency = 5000;
constexpr int pwmResolution = 8;
constexpr int forwardReverseMax = 225;
constexpr int turningMax = 200;

const char *controlApSsid = "RobotCar";
constexpr char controlApPassword[] = "password";
static_assert(sizeof(controlApPassword) >= 9 && sizeof(controlApPassword) <= 64,
              "RobotCar AP password must be 8 to 63 characters");
const IPAddress controlApIp(192, 168, 4, 1);
const IPAddress controlApSubnet(255, 255, 255, 0);
constexpr uint16_t controlPort = 4210;
constexpr int packetsPerLoop = 16;

ControlSession controlSession(esp_random);
int controlSocket = -1;
Packet latestDrive{};
bool drivePending = false;

void writeMotorSpeed(int speed)
{
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcWriteChannel(0, speed);
    ledcWriteChannel(1, speed);
#else
    ledcWrite(0, speed);
    ledcWrite(1, speed);
#endif
}

void stopMotors()
{
    digitalWrite(AIN1, LOW);
    digitalWrite(AIN2, LOW);
    digitalWrite(BIN1, LOW);
    digitalWrite(BIN2, LOW);
    writeMotorSpeed(0);
}

void moveForward(int speed)
{
    digitalWrite(AIN1, HIGH);
    digitalWrite(AIN2, LOW);
    digitalWrite(BIN1, LOW);
    digitalWrite(BIN2, HIGH);
    writeMotorSpeed(speed);
}

void moveBackward(int speed)
{
    digitalWrite(AIN1, LOW);
    digitalWrite(AIN2, HIGH);
    digitalWrite(BIN1, HIGH);
    digitalWrite(BIN2, LOW);
    writeMotorSpeed(speed);
}

void left(int speed)
{
    digitalWrite(AIN1, HIGH);
    digitalWrite(AIN2, LOW);
    digitalWrite(BIN1, HIGH);
    digitalWrite(BIN2, LOW);
    writeMotorSpeed(speed);
}

void right(int speed)
{
    digitalWrite(AIN1, LOW);
    digitalWrite(AIN2, HIGH);
    digitalWrite(BIN1, LOW);
    digitalWrite(BIN2, HIGH);
    writeMotorSpeed(speed);
}

void applyDrive(const Packet &packet)
{
    // Preserve the existing pivot turns when steering is requested.
    if (packet.steering > 0)
        right(packet.steering * turningMax / 100);
    else if (packet.steering < 0)
        left(-packet.steering * turningMax / 100);
    else if (packet.throttle > 0)
        moveForward(packet.throttle * forwardReverseMax / 100);
    else if (packet.throttle < 0)
        moveBackward(-packet.throttle * forwardReverseMax / 100);
    else
        stopMotors();
}

void checkTimeout(uint32_t now)
{
    if (controlSession.expire(now))
    {
        drivePending = false;
        stopMotors();
        Serial.println("Motor command timed out. Session cleared.");
    }
}

void handleDatagram(const Packet &packet, const sockaddr_in &sender, uint32_t now)
{
    const Result result = controlSession.handle(packet, {sender.sin_addr.s_addr, sender.sin_port}, now);
    switch (result.action)
    {
    case Action::Ignore:
        return;
    case Action::Stop:
        drivePending = false;
        stopMotors();
        return;
    case Action::Drive:
        latestDrive = packet;
        drivePending = true;
        return;
    case Action::Arm:
        stopMotors();
        Serial.println("UDP controller session established.");
        break;
    case Action::Challenge:
    case Action::RepeatArmed:
        break;
    }

    const Opcode reply = result.action == Action::Challenge ? Opcode::Challenge : Opcode::Armed;
    uint8_t bytes[packetSize];
    encodeReply(bytes, reply, result.sessionId, packet.counter);
    sendto(controlSocket, bytes, sizeof(bytes), MSG_DONTWAIT,
           reinterpret_cast<const sockaddr *>(&sender), sizeof(sender));
}

bool startControlAccessPoint()
{
    if (!WiFi.mode(WIFI_AP) ||
        !WiFi.softAPConfig(controlApIp, controlApIp, controlApSubnet) ||
        !WiFi.softAP(controlApSsid, controlApPassword))
    {
        Serial.println("RobotCar access point setup failed.");
        return false;
    }

    controlSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (controlSocket >= 0)
    {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_port = htons(controlPort);
        local.sin_addr.s_addr = uint32_t(controlApIp);
        if (bind(controlSocket, reinterpret_cast<const sockaddr *>(&local), sizeof(local)) == 0)
        {
            Serial.printf("RobotCar UDP listening at %s:%u\n", WiFi.softAPIP().toString().c_str(),
                          unsigned(controlPort));
            return true;
        }
        close(controlSocket);
        controlSocket = -1;
    }

    Serial.println("RobotCar UDP bind failed.");
    return false;
}
}

void setup()
{
    Serial.begin(115200);
    pinMode(AIN1, OUTPUT);
    pinMode(AIN2, OUTPUT);
    pinMode(BIN1, OUTPUT);
    pinMode(BIN2, OUTPUT);
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    const bool pwmAReady = ledcAttachChannel(PWMA, pwmFrequency, pwmResolution, 0);
    const bool pwmBReady = ledcAttachChannel(PWMB, pwmFrequency, pwmResolution, 1);
#else
    const bool pwmAReady = ledcSetup(0, pwmFrequency, pwmResolution) > 0;
    const bool pwmBReady = ledcSetup(1, pwmFrequency, pwmResolution) > 0;
    ledcAttachPin(PWMA, 0);
    ledcAttachPin(PWMB, 1);
#endif
    stopMotors();

    if (!pwmAReady || !pwmBReady)
    {
        Serial.println("Motor PWM setup failed.");
        return;
    }
    if (!startControlAccessPoint())
    {
        WiFi.mode(WIFI_OFF);
    }
}

void loop()
{
    checkTimeout(millis());
    if (controlSocket < 0)
    {
        return;
    }

    for (int i = 0; i < packetsPerLoop; ++i)
    {
        // The extra byte makes a truncated oversized datagram fail the length check.
        uint8_t bytes[packetSize + 1];
        sockaddr_in sender{};
        socklen_t senderSize = sizeof(sender);
        const int size = recvfrom(controlSocket, bytes, sizeof(bytes), MSG_DONTWAIT,
                                  reinterpret_cast<sockaddr *>(&sender), &senderSize);
        const int receiveError = size < 0 ? errno : 0;
        const uint32_t now = millis();
        checkTimeout(now);

        if (size < 0)
        {
            // Apply only the latest DRIVE once the receive queue has been drained.
            if (drivePending && (receiveError == EAGAIN || receiveError == EWOULDBLOCK))
            {
                drivePending = false;
                applyDrive(latestDrive);
            }
            return;
        }

        Packet packet{};
        if (decode(bytes, size, packet))
        {
            handleDatagram(packet, sender, now);
        }
    }
}
