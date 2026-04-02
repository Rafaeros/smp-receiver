#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h> // Force channel 1
#include <ArduinoJson.h>

#define MSG_TYPE_CMD 0
#define MSG_TYPE_LOG 1

// Text command message (GET_ORDER, STATUS, PING, PONG, etc.)
typedef struct {
    uint8_t type;
    char text[100];
} CommandMessage;

// Production log message (must match the machine payload layout)
typedef struct {
    uint8_t type;
    long orderId;
    float cycleTime;
    float pausedTime;
    long qtyProd;
    long qtyPaused;
} LogMessage;

// Convert MAC string "AA:BB:CC:DD:EE:FF" to 6-byte array
void parseMacString(String macStr, uint8_t* macArray) {
    char macChar[18];
    macStr.toCharArray(macChar, 18);
    char* ptr = macChar;
    for (int i = 0; i < 6; i++) {
        macArray[i] = strtol(ptr, &ptr, 16);
        if (*ptr == ':') ptr++;
    }
}

// Callback when the gateway receives data via ESP-NOW
void OnDataRecv(const uint8_t *mac_addr, const uint8_t *incomingData, int len) {
    uint8_t msgType = incomingData[0];

    // Format sender MAC address into printable string
    char macStr[18];
    snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac_addr[0], mac_addr[1], mac_addr[2], mac_addr[3], mac_addr[4], mac_addr[5]);

    if (msgType == MSG_TYPE_CMD) {
        CommandMessage cmd;
        memcpy(&cmd, incomingData, sizeof(cmd));

        // Forward inbound command for serial consumer (Python bridge)
        Serial.print("["); Serial.print(macStr); Serial.print("] ");
        Serial.println(cmd.text);
    }
    else if (msgType == MSG_TYPE_LOG) {
        LogMessage logMsg;
        memcpy(&logMsg, incomingData, sizeof(logMsg));

        // Build JSON payload for serial consumer
        StaticJsonDocument<256> doc;
        doc["mac"] = macStr;
        doc["orderId"] = logMsg.orderId;
        doc["cycleTime"] = logMsg.cycleTime;
        doc["pausedTime"] = logMsg.pausedTime;
        doc["quantityProduced"] = logMsg.qtyProd;
        doc["quantityPaused"] = logMsg.qtyPaused;

        String jsonOut;
        serializeJson(doc, jsonOut);

        Serial.print("[LOG] ");
        Serial.println(jsonOut);
    }
}

void setup() {
    Serial.begin(115200);

    // Configure WiFi in station mode (not AP)
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();

    // Force ESP-NOW radio to a fixed channel
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous(false);

    if (esp_now_init() != ESP_OK) {
        Serial.println("Failed to initialize ESP-NOW");
        return;
    }

    esp_now_register_recv_cb(OnDataRecv);
    Serial.println("📡 Gateway started, listening for machines...");
}

void loop() {
    if (!Serial.available()) {
        return;
    }

    String input = Serial.readStringUntil('\n');
    input.trim();

    if (input.length() == 0) {
        return;
    }

    // Discovery handshake (external controller checks gateway readiness)
    if (input == "DISCOVER_GATEWAY") {
        Serial.println("GATEWAY_READY");
        return;
    }

    // Legacy command format: <MAC>|<TEXT>
    int pipeIndex = input.indexOf('|');
    if (pipeIndex <= 0) {
        return;
    }

    String targetMac = input.substring(0, pipeIndex);
    String command = input.substring(pipeIndex + 1);

    uint8_t macBytes[6];
    parseMacString(targetMac, macBytes);

    CommandMessage reply;
    reply.type = MSG_TYPE_CMD;
    command.toCharArray(reply.text, sizeof(reply.text));

    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, macBytes, 6);
    peerInfo.channel = 1;
    peerInfo.encrypt = false;
    esp_now_add_peer(&peerInfo);

    esp_err_t result = esp_now_send(macBytes, (uint8_t *)&reply, sizeof(reply));
    esp_now_del_peer(macBytes);

    if (result == ESP_OK) {
        Serial.print("-> Sent to ");
        Serial.print(targetMac);
        Serial.print(": ");
        Serial.println(command);
    } else {
        Serial.print("-> Air send failed for ");
        Serial.println(targetMac);
    }
}